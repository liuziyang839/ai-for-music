#include "Commands.h"
#include "TrackMacros.h"
#include "TrackFolders.h"

// Mixer snapshots: named copies of the whole mix (faders, pans, mute/solo, polarity, sends, plugin
// on/off and plugin parameters) stored in the project. Recalling one replays the differences through
// the ordinary edit commands inside the request's single undo transaction, so a recall is one undo
// step and goes through the same checks as a hand edit. Automated values are left to their automation.

namespace afm {
using namespace juce;
namespace {
const Identifier snapshotsType("AFM_MIX_SNAPSHOTS");
const Identifier snapshotType("SNAPSHOT");
const Identifier activeProperty("active");
constexpr int maxSnapshots = 32;
constexpr double parameterTolerance = 1.0e-5;
const StringArray allScopes{"levels", "pans", "mutes", "polarity", "delay", "sends", "plugins"};

ValueTree snapshotsRoot(te::Edit& edit, juce::UndoManager* um) {
    auto root = edit.state.getChildWithName(snapshotsType);
    if (!root.isValid() && um != nullptr) {
        root = ValueTree(snapshotsType);
        edit.state.addChild(root, -1, um);
    }
    return root;
}

ValueTree findSnapshot(te::Edit& edit, const String& id) {
    auto root = snapshotsRoot(edit, nullptr);
    for (auto child : root) if (child.hasType(snapshotType) && child["id"].toString() == id) return child;
    throw std::runtime_error("Mixer snapshot not found");
}

String snapshotName(const var& p, const String& fallback) {
    const auto name = p.hasProperty("name") ? stringField(p, "name").trim() : fallback;
    require(name.isNotEmpty() && name.length() <= 80, "Snapshot name must be 1 to 80 characters");
    return name;
}

double normalisedExplicit(te::AutomatableParameter& ap) {
    return ap.valueRange.convertTo0to1(ap.getCurrentExplicitValue());
}

double rounded(double value, double scale = 1.0e6) { return std::round(value * scale) / scale; }

// Plugin entries from the session JSON, including devices inside parallel racks.
void collectPluginIds(const var& entries, Array<var>& out) {
    if (!entries.isArray()) return;
    for (const auto& entry : *entries.getArray()) {
        if (!entry.isObject()) continue;
        out.add(entry);
        if (const auto* branches = entry["branches"].getArray())
            for (const auto& branch : *branches) collectPluginIds(branch["devices"], out);
    }
}

bool scopeIncludes(const StringArray& scope, const char* name) { return scope.contains(name); }

const Array<var>& items(const var& value) {
    static const Array<var> none;
    const auto* array = value.getArray();
    return array != nullptr ? *array : none;
}
}

var Session::executeMixerSnapshots(const String& method, const var& p) {
    auto* um = &edit->getUndoManager();
    auto describeList = [this] {
        Array<var> list;
        const auto root = snapshotsRoot(*edit, nullptr);
        for (const auto& child : root) {
            if (!child.hasType(snapshotType)) continue;
            const auto data = JSON::parse(child["data"].toString());
            int plugins = 0;
            for (const auto& t : items(data["tracks"])) plugins += t["plugins"].size();
            plugins += data["master"]["plugins"].size();
            list.add(object({{"id", child["id"]}, {"name", child["name"]}, {"createdAt", child["createdAt"]},
                {"tracks", data["tracks"].size()}, {"plugins", plugins}}));
        }
        return object({{"snapshots", list}, {"activeId", root.isValid() && root[activeProperty].toString().isNotEmpty()
            ? root[activeProperty] : var()}});
    };
    if (method == "mixer.snapshots") return describeList();

    // The current mix in snapshot form, read from the same JSON the UI sees.
    auto capture = [this](const var& session) {
        auto pluginRows = [this](const var& entries) {
            Array<var> ids, rows;
            collectPluginIds(entries, ids);
            for (const auto& entry : ids) {
                const auto id = entry["id"].toString();
                te::Plugin* instance = nullptr;
                try { instance = plugin(id); } catch (const std::exception&) { continue; }
                if (instance == nullptr || dynamic_cast<te::AuxSendPlugin*>(instance)) continue;
                auto values = new DynamicObject();
                // A parallel rack's own parameters are its branch mixers (rack.branch_set); keep its on/off only.
                if (!entry.hasProperty("branches"))
                    for (auto* ap : instance->getAutomatableParameters())
                        values->setProperty(ap->paramID, rounded(normalisedExplicit(*ap)));
                rows.add(object({{"instanceId", id}, {"name", entry["name"]}, {"enabled", entry["enabled"]},
                    {"parameters", var(values)}}));
            }
            return rows;
        };
        Array<var> tracks;
        for (const auto& t : items(session["tracks"])) {
            Array<var> sends;
            for (const auto& s : items(t["sends"]))
                sends.add(object({{"returnId", s["returnId"]}, {"db", s["db"]}, {"enabled", s["enabled"]}, {"preFader", s["preFader"]}}));
            tracks.add(object({{"trackId", t["id"]}, {"name", t["name"]}, {"gainDb", t["gainDb"]}, {"pan", t["pan"]},
                {"muted", t["muted"]}, {"solo", t["solo"]}, {"polarityInverted", t["polarityInverted"]},
                {"delayMs", (double)t["delayMs"]}, {"sends", sends}, {"plugins", pluginRows(t["plugins"])}}));
        }
        const auto& m = session["master"];
        return object({{"tracks", tracks}, {"master", object({{"gainDb", m["gainDb"]}, {"pan", m["pan"]},
            {"polarityInverted", m["polarityInverted"]}, {"plugins", pluginRows(m["plugins"])}})}});
    };

    // Differences between the current mix and a stored one, as the edit commands that would apply them.
    struct Change { String trackId, trackName, field; var current, stored, method, params; };
    auto differences = [&](const var& stored, const StringArray& scope, const StringArray& onlyTracks,
                           Array<var>& skipped) {
        const auto session = snapshot();
        const auto now = capture(session);
        std::vector<Change> changes;
        std::map<String, var> currentTracks;
        for (const auto& t : items(now["tracks"])) currentTracks[t["trackId"].toString()] = t;
        std::map<String, var> sessionTracks;
        for (const auto& t : items(session["tracks"])) sessionTracks[t["id"].toString()] = t;
        auto skip = [&](const String& trackName, const String& what, const String& reason) {
            skipped.add(object({{"track", trackName}, {"item", what}, {"reason", reason}}));
        };
        auto compareStrip = [&](const String& trackId, const String& name, const var& cur, const var& old,
                                const var& sessionRow, bool master) {
            auto add = [&](const String& field, const var& method, const var& params) {
                changes.push_back({trackId, name, field, cur[Identifier(field)], old[Identifier(field)], method, params});
            };
            if (scopeIncludes(scope, "levels") && std::abs((double)cur["gainDb"] - (double)old["gainDb"]) > 0.005) {
                if ((bool)sessionRow["gainAutomated"]) skip(name, "gainDb", "automated");
                else add("gainDb", "track.gain", object({{"trackId", trackId}, {"db", jlimit(-100.0, 12.0, (double)old["gainDb"])}}));
            }
            if (scopeIncludes(scope, "pans") && std::abs((double)cur["pan"] - (double)old["pan"]) > 0.0005) {
                if ((bool)sessionRow["panAutomated"]) skip(name, "pan", "automated");
                else add("pan", "track.pan", object({{"trackId", trackId}, {"pan", jlimit(-1.0, 1.0, (double)old["pan"])}}));
            }
            if (scopeIncludes(scope, "polarity") && (bool)cur["polarityInverted"] != (bool)old["polarityInverted"])
                add("polarityInverted", "track.polarity", object({{"trackId", trackId}, {"inverted", (bool)old["polarityInverted"]}}));
            if (!master && scopeIncludes(scope, "delay") && std::abs((double)cur["delayMs"] - (double)old["delayMs"]) > 0.005)
                add("delayMs", "track.delay", object({{"trackId", trackId}, {"ms", jlimit(-250.0, 250.0, (double)old["delayMs"])}}));
            if (!master && scopeIncludes(scope, "mutes")) {
                if ((bool)cur["muted"] != (bool)old["muted"])
                    add("muted", "track.mute", object({{"trackId", trackId}, {"enabled", (bool)old["muted"]}}));
                if ((bool)cur["solo"] != (bool)old["solo"])
                    add("solo", "track.solo", object({{"trackId", trackId}, {"enabled", (bool)old["solo"]}}));
            }
            if (!master && scopeIncludes(scope, "sends")) {
                std::map<String, var> currentSends;
                for (const auto& s : items(cur["sends"])) currentSends[s["returnId"].toString()] = s;
                std::map<String, var> sessionSends;
                for (const auto& s : items(sessionRow["sends"])) sessionSends[s["returnId"].toString()] = s;
                for (const auto& s : items(old["sends"])) {
                    const auto returnId = s["returnId"].toString();
                    const auto found = currentSends.find(returnId);
                    if (found == currentSends.end()) { skip(name, "send " + returnId, "send removed"); continue; }
                    const auto& c = found->second;
                    const bool level = std::abs((double)c["db"] - (double)s["db"]) > 0.005;
                    if (!level && (bool)c["enabled"] == (bool)s["enabled"] && (bool)c["preFader"] == (bool)s["preFader"]) continue;
                    if (level && (bool)sessionSends[returnId]["automated"]) { skip(name, "send " + returnId, "automated"); continue; }
                    auto params = object({{"trackId", trackId}, {"returnId", returnId}, {"enabled", (bool)s["enabled"]},
                        {"preFader", (bool)s["preFader"]}});
                    if (level) params.getDynamicObject()->setProperty("db", jlimit(-100.0, 6.0, (double)s["db"]));
                    changes.push_back({trackId, name, "send:" + returnId, c, s, "routing.send_set", params});
                }
            }
            if (scopeIncludes(scope, "plugins")) {
                std::map<String, var> currentPlugins;
                for (const auto& pl : items(cur["plugins"])) currentPlugins[pl["instanceId"].toString()] = pl;
                for (const auto& pl : items(old["plugins"])) {
                    const auto id = pl["instanceId"].toString();
                    const auto found = currentPlugins.find(id);
                    if (found == currentPlugins.end()) { skip(name, pl["name"].toString(), "plugin removed"); continue; }
                    const auto& c = found->second;
                    if ((bool)c["enabled"] != (bool)pl["enabled"])
                        changes.push_back({trackId, name, "plugin:" + id + ":enabled", c["enabled"], pl["enabled"], "plugin.enable",
                            object({{"instanceId", id}, {"enabled", (bool)pl["enabled"]}})});
                    te::Plugin* instance = nullptr;
                    try { instance = plugin(id); } catch (const std::exception&) {}
                    if (instance == nullptr) continue;
                    const auto* storedValues = pl["parameters"].getDynamicObject();
                    if (storedValues == nullptr) continue;
                    int automated = 0;
                    for (const auto& property : storedValues->getProperties()) {
                        auto* ap = instance->getAutomatableParameterByID(property.name.toString()).get();
                        if (ap == nullptr) continue;
                        const double target = jlimit(0.0, 1.0, (double)property.value);
                        if (std::abs(normalisedExplicit(*ap) - target) <= parameterTolerance) continue;
                        if (controllingMacro(*instance, ap->paramID).isNotEmpty()) continue;   // the macro owns it
                        if (ap->hasAutomationPoints()) { ++automated; continue; }
                        changes.push_back({trackId, name, "plugin:" + id + ":" + property.name.toString(),
                            rounded(normalisedExplicit(*ap)), target, "plugin.parameter_set",
                            object({{"instanceId", id}, {"parameterId", property.name.toString()}, {"normalized", target}})});
                    }
                    if (automated > 0) skip(name, pl["name"].toString(), String(automated) + " automated parameters");
                }
            }
        };
        for (const auto& old : items(stored["tracks"])) {
            const auto id = old["trackId"].toString();
            if (!onlyTracks.isEmpty() && !onlyTracks.contains(id)) continue;
            const auto found = currentTracks.find(id);
            if (found == currentTracks.end()) { skip(old["name"].toString(), "track", "track deleted"); continue; }
            compareStrip(id, found->second["name"].toString(), found->second, old, sessionTracks[id], false);
        }
        if (onlyTracks.isEmpty() || onlyTracks.contains("master")) {
            compareStrip("master", "Master", now["master"], stored["master"], session["master"], true);
        }
        return changes;
    };

    auto readScope = [&p] {
        if (!p.hasProperty("include")) return allScopes;
        const auto* items = p["include"].getArray();
        require(items != nullptr && !items->isEmpty(), "include must list levels, pans, mutes, polarity, delay, sends or plugins");
        StringArray scope;
        for (const auto& item : *items) {
            require(allScopes.contains(item.toString()), "Unknown include item: " + item.toString());
            scope.addIfNotAlreadyThere(item.toString());
        }
        return scope;
    };
    auto readTracks = [&p, this] {
        StringArray ids;
        if (!p.hasProperty("trackIds")) return ids;
        const auto* items = p["trackIds"].getArray();
        require(items != nullptr && !items->isEmpty(), "trackIds must be a non-empty array");
        for (const auto& item : *items) {
            const auto id = item.toString();
            if (id != "master") track(id);
            ids.addIfNotAlreadyThere(id);
        }
        return ids;
    };
    auto changeRows = [](const std::vector<Change>& changes) {
        Array<var> rows;
        std::map<String, int> parameterCounts;
        for (const auto& c : changes) {
            if (c.method.toString() == "plugin.parameter_set") {
                parameterCounts[c.trackId + "\n" + c.params["instanceId"].toString()]++;
                continue;
            }
            rows.add(object({{"trackId", c.trackId}, {"trackName", c.trackName}, {"field", c.field},
                {"current", c.current}, {"stored", c.stored}}));
        }
        for (const auto& [key, count] : parameterCounts) {
            const auto trackId = key.upToFirstOccurrenceOf("\n", false, false);
            const auto instanceId = key.fromFirstOccurrenceOf("\n", false, false);
            String trackName;
            for (const auto& c : changes) if (c.trackId == trackId) { trackName = c.trackName; break; }
            rows.add(object({{"trackId", trackId}, {"trackName", trackName}, {"field", "plugin:" + instanceId + ":parameters"},
                {"parameters", count}}));
        }
        return rows;
    };

    if (method == "mixer.snapshot_diff") {
        const auto stored = JSON::parse(findSnapshot(*edit, stringField(p, "snapshotId"))["data"].toString());
        Array<var> skipped;
        const auto changes = differences(stored, readScope(), readTracks(), skipped);
        return object({{"snapshotId", p["snapshotId"]}, {"changes", changeRows(changes)}, {"steps", (int)changes.size()},
            {"skipped", skipped}, {"matches", changes.empty()}});
    }

    require(!edit->getTransport().isRecording(), "Stop recording before changing mixer snapshots");
    if (method == "mixer.snapshot_save") {
        const auto data = JSON::toString(capture(snapshot()), true);
        if (p.hasProperty("snapshotId")) {
            auto existing = findSnapshot(*edit, stringField(p, "snapshotId"));
            existing.setProperty("data", data, um);
            if (p.hasProperty("name")) existing.setProperty("name", snapshotName(p, {}), um);
            snapshotsRoot(*edit, um).setProperty(activeProperty, existing["id"], um);
            return object({{"snapshotId", existing["id"]}, {"name", existing["name"]}});
        }
        auto root = snapshotsRoot(*edit, um);
        int count = 0;
        for (const auto& child : root) count += child.hasType(snapshotType) ? 1 : 0;
        require(count < maxSnapshots, "A project holds at most 32 mixer snapshots");
        const auto id = "mix-" + Uuid().toString().substring(0, 8);
        const auto name = snapshotName(p, "快照 " + String(count + 1));
        ValueTree item(snapshotType);
        item.setProperty("id", id, nullptr);
        item.setProperty("name", name, nullptr);
        item.setProperty("createdAt", (int64)Time::currentTimeMillis(), nullptr);
        item.setProperty("data", data, nullptr);
        root.addChild(item, -1, um);
        root.setProperty(activeProperty, id, um);
        return object({{"snapshotId", id}, {"name", name}});
    }
    if (method == "mixer.snapshot_rename") {
        auto item = findSnapshot(*edit, stringField(p, "snapshotId"));
        item.setProperty("name", snapshotName(p, {}), um);
        return object({{"snapshotId", item["id"]}, {"name", item["name"]}});
    }
    if (method == "mixer.snapshot_delete") {
        auto item = findSnapshot(*edit, stringField(p, "snapshotId"));
        auto root = item.getParent();
        if (root[activeProperty].toString() == item["id"].toString()) root.removeProperty(activeProperty, um);
        root.removeChild(item, um);
        return true;
    }
    if (method == "mixer.snapshot_recall") {
        auto item = findSnapshot(*edit, stringField(p, "snapshotId"));
        const auto stored = JSON::parse(item["data"].toString());
        Array<var> skipped;
        const auto changes = differences(stored, readScope(), readTracks(), skipped);
        int applied = 0;
        for (const auto& c : changes) {
            try {
                const auto method = c.method.toString();
                auto* target = method == "track.mute" || method == "track.solo" ? track(c.trackId) : nullptr;
                if (target != nullptr && !target->state.hasProperty("AFM_OWN_MUTE") && !isFolderTrack(*target)
                    && folderParent(*target).isEmpty()) {
                    // Tracktion keeps plain mute/solo out of the undo history (folders keep their own undoable
                    // flags); a recall is still one undo step, so record these explicitly.
                    const bool solo = method == "track.solo", enabled = (bool)c.params["enabled"], before = (bool)c.current;
                    auto set = [this, id = c.trackId, solo](bool on) {
                        te::AudioTrack* t = nullptr;
                        try { t = track(id); } catch (const std::exception&) { return; }   // deleted since
                        if (solo) t->setSolo(on); else t->setMute(on);
                    };
                    um->perform(new CallbackAction([set, enabled] { set(enabled); }, [set, before] { set(before); }));
                } else execute(method, c.params);
                ++applied;
            } catch (const std::exception& error) {
                skipped.add(object({{"track", c.trackName}, {"item", c.field}, {"reason", String::fromUTF8(error.what())}}));
            }
        }
        snapshotsRoot(*edit, um).setProperty(activeProperty, item["id"], um);
        return object({{"snapshotId", item["id"]}, {"name", item["name"]}, {"applied", applied}, {"skipped", skipped}});
    }
    throw std::runtime_error("Unknown mixer snapshot command: " + method.toStdString());
}
}
