#include "TrackFolders.h"
#include "Commands.h"
#include "MultiPattern.h"
#include "ParallelRacks.h"
#include "TrackVersions.h"
#include "VcaControls.h"
#include <algorithm>

namespace afm {
using namespace juce;
namespace {
const Identifier parentKey("AFM_FOLDER_PARENT"), typeKey("AFM_FOLDER_TYPE"), collapsedKey("AFM_FOLDER_COLLAPSED");
const Identifier baseRoute("AFM_FOLDER_BASE_OUTPUT"), ownMute("AFM_OWN_MUTE"), ownSolo("AFM_OWN_SOLO");
te::AudioTrack* find(te::Edit& edit, const String& id) {
    for (auto* t : te::getAudioTracks(edit)) if (t->itemID.toString() == id) return t;
    return nullptr;
}
te::AudioTrack* parent(te::AudioTrack& t) { return find(t.edit, folderParent(t)); }
bool below(te::AudioTrack& child, te::AudioTrack& ancestor) {
    std::set<te::AudioTrack*> visited;
    for (auto* p = parent(child); p && visited.insert(p).second; p = parent(*p)) if (p == &ancestor) return true;
    return false;
}
te::AudioTrack* summingParent(te::AudioTrack& t) {
    std::set<te::AudioTrack*> visited;
    for (auto* p = parent(t); p && visited.insert(p).second; p = parent(*p)) if (isSummingFolder(*p)) return p;
    return nullptr;
}
void seedFlags(te::Edit& edit) {
    auto* undo = &edit.getUndoManager();
    for (auto* t : te::getAudioTracks(edit)) {
        if (!t->state.hasProperty(ownMute)) t->state.setProperty(ownMute, t->isMuted(false), undo);
        if (!t->state.hasProperty(ownSolo)) t->state.setProperty(ownSolo, t->isSolo(false), undo);
    }
}
void routes(te::Edit& edit) {
    auto* undo = &edit.getUndoManager();
    for (auto* t : te::getAudioTracks(edit)) {
        auto* destination = summingParent(*t);
        if (isFolderTrack(*t) && !isSummingFolder(*t)) destination = nullptr;
        if (destination) {
            require(!isReturnTrack(*t), String::fromUTF8("返回轨不能放入汇总型文件夹"));
            if (!t->state.hasProperty(baseRoute)) t->state.setProperty(baseRoute, t->state[outputRouteProperty], undo);
            t->state.setProperty(outputRouteProperty, destination->itemID.toString(), undo);
        } else if (t->state.hasProperty(baseRoute)) {
            const auto id = t->state[baseRoute].toString();
            t->state.setProperty(outputRouteProperty, find(edit, id) ? id : String("master"), undo);
            t->state.removeProperty(baseRoute, undo);
        }
    }
    // Check the complete proposed graph before publishing any native edge.
    for (auto* t : te::getAudioTracks(edit)) {
        std::set<te::AudioTrack*> visited;
        for (auto* p = t; p; p = find(edit, p->state[outputRouteProperty].toString()))
            require(visited.insert(p).second, String::fromUTF8("文件夹路由会产生反馈环路"));
    }
    syncTrackOutputs(edit);
}
void order(te::Edit& edit) {
    auto tracks = te::getAudioTracks(edit);
    Array<te::AudioTrack*> ordered;
    const auto visit = [&](const auto& self, te::AudioTrack* p) -> void {
        ordered.add(p);
        for (auto* t : tracks) if (folderParent(*t) == p->itemID.toString()) self(self, t);
    };
    for (auto* t : tracks) if (!parent(*t)) visit(visit, t);
    require(ordered.size() == tracks.size(), "Invalid folder hierarchy");
    for (int i = 0; i < ordered.size(); ++i) {
        auto now = te::getAudioTracks(edit);
        if (now[i] == ordered[i]) continue;
        edit.moveTrack(ordered[i], i == 0 ? te::TrackInsertPoint(*now[0], true) : te::TrackInsertPoint(nullptr, ordered[i-1]));
    }
    syncTrackOutputs(edit);
}
}
String folderParent(const te::AudioTrack& t) { return t.state[parentKey].toString(); }
Array<te::AudioTrack*> folderMembers(te::AudioTrack& folder, bool recursive) {
    Array<te::AudioTrack*> out;
    for (auto* t : te::getAudioTracks(folder.edit))
        if (recursive ? below(*t, folder) : folderParent(*t) == folder.itemID.toString()) out.add(t);
    return out;
}
bool insideSummingFolder(te::AudioTrack& t) { return summingParent(t) != nullptr; }
void syncFolderControls(te::Edit& edit) {
    for (auto* t : te::getAudioTracks(edit)) {
        if (!t->state.hasProperty(ownMute)) continue;
        bool mute = t->state[ownMute], solo = t->state[ownSolo];
        std::set<te::AudioTrack*> visited;
        for (auto* p = parent(*t); p && visited.insert(p).second; p = parent(*p)) {
            mute |= (bool)p->state[ownMute]; solo |= (bool)p->state[ownSolo];
        }
        // Derived native flags never add undo actions or erase a redo branch.
        t->state.setProperty(te::IDs::mute,mute,nullptr); t->state.setProperty(te::IDs::solo,solo,nullptr);
    }
}
void setFolderMuteSolo(te::AudioTrack& t, bool enabled, bool solo) {
    if (!t.state.hasProperty(ownMute) && !isFolderTrack(t) && folderParent(t).isEmpty()) {
        if (solo) t.setSolo(enabled); else t.setMute(enabled);
        return;
    }
    seedFlags(t.edit);
    t.state.setProperty(solo ? ownSolo : ownMute, enabled, &t.edit.getUndoManager());
    syncFolderControls(t.edit);
}
void setFolderColour(te::AudioTrack& t, Colour color) {
    t.setColour(color);
    if (isFolderTrack(t)) for (auto* member : folderMembers(t)) member->setColour(color);
}
void describeFolder(te::AudioTrack& t, var& state) {
    auto* obj = state.getDynamicObject();
    const auto id = folderParent(t);
    obj->setProperty("folderId", id.isEmpty() ? var() : var(id));
    int depth = 0; std::set<te::AudioTrack*> visited;
    for (auto* p = parent(t); p && visited.insert(p).second; p = parent(*p)) ++depth;
    obj->setProperty("folderDepth", depth);
    if (!isFolderTrack(t)) return;
    obj->setProperty("folderType", t.state[typeKey]);
    obj->setProperty("folderCollapsed", (bool)t.state[collapsedKey]);
    Array<var> children, overview;
    for (auto* member : folderMembers(t, false)) children.add(member->itemID.toString());
    for (auto* member : folderMembers(t)) for (auto* clip : member->getClips())
        overview.add(object({{"trackId",member->itemID.toString()},{"name",clip->getName()},
            {"startBeat",timeBeat(t.edit,clip->getPosition().getStart())},
            {"lengthBeats",timeBeat(t.edit,clip->getPosition().getEnd())-timeBeat(t.edit,clip->getPosition().getStart())}}));
    obj->setProperty("folderChildren", children); obj->setProperty("folderOverview", overview);
}

var Session::executeFolders(const String& method, const var& p) {
    require(!edit->getTransport().isRecording(), String::fromUTF8("停止录音后再操作文件夹"));
    auto* undo = &edit->getUndoManager();
    auto getFolder = [&]() {
        auto* t = track(stringField(p,p.hasProperty("folderId") ? "folderId" : "trackId"));
        require(isFolderTrack(*t), String::fromUTF8("请选择文件夹轨")); return t;
    };
    auto selected = [&](te::AudioTrack* folder) {
        Array<te::AudioTrack*> result;
        auto* ids = p["trackIds"].getArray();
        require(ids && ids->size() <= 512, "trackIds must be an array of up to 512 tracks");
        for (auto id : *ids) {
            auto* t = track(id.toString());
            require(!isVcaTrack(*t), String::fromUTF8("请通过 VCA 成员菜单分配文件夹"));
            require(t != folder && (!folder || !below(*folder,*t)), String::fromUTF8("文件夹不能包含自身或祖先"));
            result.addIfNotAlreadyThere(t);
        }
        // Moving an ancestor moves its subtree only once.
        for (int i=result.size(); --i>=0;) for (auto* other : result)
            if (other != result[i] && below(*result[i],*other)) { result.remove(i); break; }
        return result;
    };
    if (method == "folder.create") {
        const auto name = stringField(p,"name").substring(0,128);
        const auto type = p.hasProperty("type") ? stringField(p,"type") : "organizational";
        require(type == "organizational" || type == "summing", "Unknown folder type");
        auto members = selected(nullptr);
        te::AudioTrack* destination = nullptr;
        if (p.hasProperty("parentId") && !p["parentId"].isVoid() && !p["parentId"].isUndefined()) {
            destination = track(stringField(p,"parentId")); require(isFolderTrack(*destination), "Parent must be a folder");
            for (auto* member : members) require(member != destination && !below(*destination,*member), "Folder cycle");
        }
        const auto result = execute("track.add",object({{"kind","audio"},{"name",name}}));
        auto* folder = track(result["trackId"].toString());
        folder->state.setProperty("AFM_KIND","folder",undo); folder->state.setProperty(typeKey,type,undo);
        folder->state.setProperty(collapsedKey,false,undo);
        folder->getVolumePlugin()->setVolumeDb(0);
        folder->getVolumePlugin()->state.setProperty("AFM_STATIC_VOLUME",folder->getVolumePlugin()->volParam->getCurrentExplicitValue(),undo);
        // Insert at the first member so adjacent members keep their DSP order.
        for (auto* candidate : te::getAudioTracks(*edit)) if (members.contains(candidate)) {
            edit->moveTrack(folder, te::TrackInsertPoint(*candidate, true));
            break;
        }
        if (destination) folder->state.setProperty(parentKey,destination->itemID.toString(),undo);
        for (auto* member : members) member->state.setProperty(parentKey,folder->itemID.toString(),undo);
        seedFlags(*edit); routes(*edit); order(*edit); syncFolderControls(*edit);
        return object({{"folderId",folder->itemID.toString()}});
    }
    auto* folder = getFolder();
    if (method == "folder.set_collapsed") {
        folder->state.setProperty(collapsedKey,boolField(p,"collapsed"),undo); return true;
    }
    if (method == "folder.add_tracks" || method == "folder.remove_tracks") {
        auto members = selected(folder);
        const auto parentId = method == "folder.add_tracks" ? folder->itemID.toString() : folderParent(*folder);
        if (method == "folder.remove_tracks") for (auto* member : members)
            require(folderParent(*member) == folder->itemID.toString(), "Track is not a direct folder member");
        for (auto* member : members) {
            if (parentId.isEmpty()) member->state.removeProperty(parentKey,undo);
            else member->state.setProperty(parentKey,parentId,undo);
        }
        seedFlags(*edit); routes(*edit); order(*edit); syncFolderControls(*edit); return true;
    }
    if (method == "folder.set_type") {
        const auto type=stringField(p,"type"); require(type=="organizational" || type=="summing","Unknown folder type");
        require(type=="summing" || userPlugins(folder->pluginList).isEmpty(), String::fromUTF8("请先移除文件夹插件，再转换为纯组织型"));
        folder->state.setProperty(typeKey,type,undo); routes(*edit); return true;
    }
    if (method == "folder.arm") {
        const bool enabled=boolField(p,"enabled");
        auto members=folderMembers(*folder);
        for (auto* member : members) if (!isMixerTrack(*member)) require(!enabled || !isFrozenTrack(*member), "Unfreeze member tracks before arming");
        for (auto* member : members) {
            if (isFolderTrack(*member)) member->state.setProperty("AFM_ARMED",enabled,undo);
            else if (!isMixerTrack(*member)) execute("track.arm",object({{"trackId",member->itemID.toString()},{"enabled",enabled}}));
        }
        folder->state.setProperty("AFM_ARMED",enabled,undo); return true;
    }
    if (method == "folder.move") {
        auto all=te::getAudioTracks(*edit); const int index=integerField(p,"index",0,all.size()-1);
        Array<te::AudioTrack*> block; block.add(folder); block.addArray(folderMembers(*folder));
        auto* anchor=all[index]; if (block.contains(anchor)) return true;
        edit->moveTrack(folder,te::TrackInsertPoint(*anchor,index<all.indexOf(folder)));
        for (int i=1;i<block.size();++i) edit->moveTrack(block[i],te::TrackInsertPoint(nullptr,block[i-1]));
        order(*edit); return true;
    }
    if (method == "folder.duplicate") {
        Array<te::AudioTrack*> sources; sources.add(folder); sources.addArray(folderMembers(*folder));
        require(te::getAudioTracks(*edit).size()+sources.size()<=512,"Track limit reached");
        captureNativeParameterState(true);
        std::map<String,String> ids; Array<te::AudioTrack*> copies;
        auto* anchor=sources.getLast();
        for (auto* source : sources) {
            auto copy=edit->copyTrack(source,te::TrackInsertPoint(*anchor,false));
            auto* duplicate=dynamic_cast<te::AudioTrack*>(copy.get()); require(duplicate,"Could not duplicate folder member");
            if (source==folder) duplicate->setName(source->getName()+" 2");
            if (isReturnTrack(*source)) {
                const int bus=nextReturnBus(*edit);
                if (auto* receiver=duplicate->pluginList.findFirstPluginOfType<te::AuxReturnPlugin>()) receiver->busNumber=bus;
            }
            unlinkDuplicatedTrackVersions(*duplicate); unlinkDuplicatedTrackPatterns(*duplicate); duplicateInstrumentRacks(*source,*duplicate); duplicateParallelRacks(*source,*duplicate);
            for (auto* device:soundDevices(*duplicate)) queueNativeParameterRestore(*device);
            const auto input=duplicate->state["AFM_INPUT"].toString();
            for (auto* device:availableInputs()) if (device->getDeviceID()==input) { assignInput(*duplicate,input); break; }
            ids[source->itemID.toString()]=duplicate->itemID.toString(); copies.add(duplicate); anchor=duplicate;
        }
        for (auto* copy:copies) for (const auto& key:{parentKey,baseRoute,Identifier(outputRouteProperty)})
            if (auto it=ids.find(copy->state[key].toString());it!=ids.end()) copy->state.setProperty(key,it->second,undo);
        routes(*edit); order(*edit); syncFolderControls(*edit);
        return object({{"trackId",copies[0]->itemID.toString()}});
    }
    require(method=="folder.delete","Unknown folder method");
    const auto mode=stringField(p,"mode"); require(mode=="keep_tracks" || mode=="delete_tracks","Choose keep_tracks or delete_tracks");
    auto members=folderMembers(*folder);
    if (mode=="keep_tracks") {
        const auto parentId=folderParent(*folder);
        for (auto* child:folderMembers(*folder,false)) {
            if (parentId.isEmpty()) child->state.removeProperty(parentKey,undo);
            else child->state.setProperty(parentKey,parentId,undo);
        }
    } else {
        for (int i=members.size();--i>=0;) {
            const auto id=members[i]->itemID.toString(); auto* member=find(*edit,id); if (!member) continue;
            if (!isFolderTrack(*member)) execute("track.delete",object({{"trackId",id}}));
            else { removeVcaReferences(*member); removeTrackParallelRacks(*member); removeTrackRoutes(*member); edit->deleteTrack(member); }
        }
    }
    removeVcaReferences(*folder);
    removeTrackParallelRacks(*folder); removeTrackRoutes(*folder); edit->deleteTrack(folder);
    routes(*edit); order(*edit); syncFolderControls(*edit); return true;
}
}
