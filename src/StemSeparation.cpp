#include "Commands.h"
#include "ClipFades.h"
#include "TrackFolders.h"
#include "ProjectRecovery.h"
#include "SCNetInference.h"

namespace afm {
using namespace juce;

namespace {
struct StemTier {
    const char* tier;
    const char* id;
    const char* legacyQuality;
    double secondsPerSegment;
    int segmentSamples, overlap;
};

constexpr StemTier stemTiers[] {
    {"fast", "scnet", "fast", 1.2, 485100, 4},
    {"quality", "scnet-large", "high", 3.0, 485100, 4},
    {"vocals", "kim-mel-roformer", "vocals", 8.0, 352800, 2}
};

const StemTier& stemTier(const var& params, const String& legacyQuality) {
    if (params.hasProperty("tier")) {
        const auto requested = params["tier"].toString();
        for (const auto& entry : stemTiers) if (requested == entry.tier) return entry;
        analysis::need(false, String::fromUTF8("请选择有效的音轨分离档位"));
    }
    return stemTiers[legacyQuality == "high" ? 1 : 0];
}

File applicationFolder() {
    return File::getSpecialLocation(File::currentExecutableFile).getParentDirectory();
}
}

void Session::updateSeparationPolicy() {
    if (!edit) return;
    const int realtime = edit->getTransport().isPlaying() || edit->getTransport().isRecording() ? 1 : 0;
    for (auto& job : jobs) if (job->separation && !job->collected && job->separation->realtime != realtime) {
        auto& data = *job->separation;
        const auto revision = data.policyRevision + 1;
        const auto published = Time::getHighResolutionTicks();
        TemporaryFile file(data.directory.getChildFile("control.json"));
        if (file.getFile().replaceWithText(JSON::toString(object({{"realtime", realtime != 0},
                {"revision", revision}, {"publishedTicks", published}})))
            && file.overwriteTargetFileWithTemporary()) {
            data.realtime = realtime;
            data.policyRevision = revision;
            data.policyPublishedTicks = published;
        }
    }
}

void Session::cleanSeparation(Job& job) {
    auto& data=*job.separation;
    data.snapshot.deleteFile();
    if(data.directory.isAChildOf(root.getChildFile(".runtime")) && data.directory.getFileName()=="stems-"+job.id)
        data.directory.deleteRecursively();
}
void Session::stopSeparation(Job& job) {
    if(job.collected)return;
    auto& data=*job.separation;data.cancelled=true;
    data.directory.getChildFile("cancel").replaceWithText("cancel");
    if(data.worker && !data.worker->waitForProcessToFinish(200)){data.worker->kill();data.worker->waitForProcessToFinish(1000);}
    updateSeparation(job);
}
void Session::updateSeparation(Job& job) {
    if(job.collected)return;
    updateSeparationPolicy();
    auto& data=*job.separation;
    if(data.worker && data.worker->isRunning()) {
        if(Time::getMillisecondCounterHiRes()-job.started<7200000)return;
        data.cancelled=true;data.worker->kill();data.worker->waitForProcessToFinish(1000);
    }
    data.worker.reset();
    var result=JSON::parse(job.resultFile);
    bool transaction=false, published=false;
    try {
        require(!data.cancelled,String::fromUTF8("音轨分离已取消"));
        require(result.isObject() && (bool)result["ok"],String::fromUTF8("音轨分离失败：")+result["error"].toString());
        if(data.preparing) {
            data.preparing=false;
            job.resultFile=data.directory.getChildFile("result.json");
            require(data.directory.getChildFile("config.json").replaceWithText(JSON::toString(data.config)),String::fromUTF8("无法保存分离任务"));
            data.worker=std::make_unique<ChildProcess>();
            require(data.worker->start(StringArray{File::getSpecialLocation(File::currentExecutableFile).getFullPathName(),
                "--analysis-worker",data.directory.getChildFile("config.json").getFullPathName(),job.resultFile.getFullPathName()},0),String::fromUTF8("无法启动分离进程"));
            return;
        }
        require(edit && data.projectState==edit->state && data.project==projectFolder,String::fromUTF8("工程已经切换，请重新分离"));
        auto* source=dynamic_cast<te::WaveAudioClip*>(clip(data.clipId));
        require(source && source->state==data.clipState && source->state.toXmlString()==data.stateXml,
                String::fromUTF8("原片段在分离期间已改变，请重新分离"));
        require(data.source.existsAsFile() && data.source.getSize()==data.size && data.source.getLastModificationTime().toMilliseconds()==data.modified,
                String::fromUTF8("原音频在分离期间已改变，请重新分离"));
        require(!edit->getTransport().isRecording(),String::fromUTF8("请停止录音后重试音轨分离"));
        const auto* files=result["files"].getArray();
        require(files && files->size()>=1 && files->size()<=4,String::fromUTF8("分离结果不完整"));
        const auto outputs=data.directory.getChildFile("output");
        for(const auto& entry:*files) {
            const String name=entry["fileName"].toString();
            require(name==File::createLegalFileName(name) && !name.containsAnyOf("/\\") && outputs.getChildFile(name).existsAsFile(),String::fromUTF8("分离文件不完整"));
        }
        require(!data.destination.exists() && outputs.moveFileTo(data.destination),String::fromUTF8("无法将分离音频保存到工程 Assets"));
        auto& undo=edit->getUndoManager();undo.beginNewTransaction("stems.separate");transaction=true;
        Array<var> ids,descriptions;
        auto* sourceTrack=dynamic_cast<te::AudioTrack*>(source->getTrack());
        require(sourceTrack && te::getAudioTracks(*edit).size()+files->size()+1<=512,String::fromUTF8("工程轨道数量已达上限"));
        const auto pos=source->getPosition();
        const auto incoming=sourceClipFade(*source,true),outgoing=sourceClipFade(*source,false);
        for(const auto& entry:*files) {
            const String stem=entry["stem"].toString();
            const String label=stem=="vocals"?String::fromUTF8("人声"):stem=="drums"?String::fromUTF8("鼓")
                :stem=="bass"?String::fromUTF8("贝斯"):stem=="other"?String::fromUTF8("其他"):String::fromUTF8("伴奏");
            const String name=source->getName()+String::fromUTF8(" · ")+label;
            auto created=execute("track.add",object({{"kind","audio"},{"name",name}}));
            auto* target=track(created["trackId"].toString());ids.add(created["trackId"]);
            execute("track.gain",object({{"trackId",created["trackId"]},{"db",0}}));
            const File file=data.destination.getChildFile(entry["fileName"].toString());
            auto imported=target->insertWaveClip(name,file,{{pos.getStart(),pos.getEnd()},{}},false);
            require(imported!=nullptr,String::fromUTF8("无法创建分离片段"));
            imported->setAutoTempo(false);imported->setAutoPitch(false);
            imported->setGainDB(source->getGainDB());imported->setPan(source->getPan());
            imported->setFadeInType(source->getFadeInType());imported->setFadeOutType(source->getFadeOutType());
            setClipFadeSpans(*imported,incoming,outgoing,-pos.offset.inSeconds());
            auto description=entry;description.getDynamicObject()->setProperty("path",file.getFullPathName());
            description.getDynamicObject()->setProperty("trackId",created["trackId"]);
            description.getDynamicObject()->setProperty("clipId",imported->itemID.toString());descriptions.add(description);
        }
        var folderParams=object({{"name",source->getName()+String::fromUTF8(" · 分离音轨")},{"type","organizational"},{"trackIds",ids}});
        const auto parent=folderParent(*sourceTrack);if(parent.isNotEmpty())folderParams.getDynamicObject()->setProperty("parentId",parent);
        const auto folder=execute("folder.create",folderParams);
        const int index=te::getAudioTracks(*edit).indexOf(sourceTrack)+1;
        execute("folder.move",object({{"folderId",folder["folderId"]},{"index",index}}));
        source->setMuted(true);
        settleClipOrder(*edit);syncFolderControls(*edit);endParameterEdit(*edit);
        undo.beginNewTransaction();transaction=false;published=true;++revision;syncHeaderDirty=true;
        if(recovery)recovery->edited=true;
        result.getDynamicObject()->setProperty("folderId",folder["folderId"]);
        result.getDynamicObject()->setProperty("files",descriptions);
        result.getDynamicObject()->setProperty("elapsedSeconds",(Time::getMillisecondCounterHiRes()-job.started)/1000.);
        if(const auto* segments=result["executionSegments"].getArray();segments&&!segments->isEmpty()) {
            const bool realtime=(bool)segments->getReference(0)["realtime"];
            bool consistent=true;for(const auto& segment:*segments)consistent=consistent&&((bool)segment["realtime"]==realtime);
            if(consistent) {
                const auto file=root.getChildFile(".runtime/stem-speeds.json");auto calibration=JSON::parse(file);
                if(!calibration.isObject())calibration=object({});
                double sum=0;for(const auto& value:*result["segmentSeconds"].getArray())sum+=(double)value;
                calibration.getDynamicObject()->setProperty(data.config["quality"].toString()+(realtime?"-playing":"-stopped"),
                    object({{"cpu",SystemStats::getCpuModel()},{"provider",result["execution"]["provider"]},
                        {"segmentSeconds",sum/segments->size()},{"fixedSeconds",std::max(0.,(double)result["elapsedSeconds"]-sum)},
                        {"audioSeconds",(double)data.config["frames"]/(double)data.config["sampleRate"]}}));
                TemporaryFile temporary(file);
                if(temporary.getFile().replaceWithText(JSON::toString(calibration,true)))temporary.overwriteTargetFileWithTemporary();
            }
        }
    } catch(const std::exception& error) {
        if(transaction && edit){edit->getUndoManager().undoCurrentTransactionOnly();edit->getUndoManager().beginNewTransaction();}
        result=object({{"ok",false},{"cancelled",data.cancelled},{"error",String::fromUTF8(error.what())}});
    }
    if(!published && data.destination.isAChildOf(data.project.getChildFile("Assets")) && data.destination.getFileName()=="Separated-"+job.id)
        data.destination.deleteRecursively();
    job.result=result;job.collected=true;cleanSeparation(job);
}

void Session::cleanStemModelDownload(Job& job) {
    const auto folder = job.stemModelDownload->directory;
    if (folder.isAChildOf(root.getChildFile(".runtime")) && folder.getFileName() == "stem-model-" + job.id)
        folder.deleteRecursively();
}

void Session::updateStemModelDownload(Job& job) {
    auto& data = *job.stemModelDownload;
    const auto latest = JSON::parse(data.directory.getChildFile("transfer.json"));
    auto* fields = data.progress.getDynamicObject();
    bool changed = false;
    if (latest.isObject() && (latest["receivedBytes"] != data.progress["receivedBytes"]
                             || latest["state"] != data.progress["state"])) {
        fields->setProperty("receivedBytes", latest["receivedBytes"]);
        fields->setProperty("state", latest["state"]);
        changed = true;
    }
    if (!job.process.isRunning()) {
        job.result = JSON::parse(job.resultFile);
        if (!job.result.isObject())
            job.result = object({{"ok", false}, {"error", String::fromUTF8("模型下载进程已退出")}});
        if ((bool)job.result["ok"]) {
            fields->setProperty("state", "completed");
            fields->setProperty("receivedBytes", data.progress["totalBytes"]);
        } else {
            const bool cancelled = (bool)job.result["cancelled"] || data.directory.getChildFile("cancel").existsAsFile();
            fields->setProperty("state", cancelled ? "cancelled" : "failed");
            fields->setProperty("error", job.result["error"]);
            const auto partial = job.outputFile.getSiblingFile(job.outputFile.getFileName() + ".part");
            fields->setProperty("receivedBytes", partial.getSize());
        }
        job.collected = true;
        cleanStemModelDownload(job);
        changed = true;
    }
    if (changed && onStemModelProgress) onStemModelProgress(data.progress.clone());
}

var Session::executeSeparation(const String& method,const var& p) {
    if (method == "stems.models_status") {
        const auto application = applicationFolder(), storage = root.getChildFile("Models");
        const auto calibration = JSON::parse(root.getChildFile(".runtime/stem-speeds.json"));
        Array<var> tiers;
        for (const auto& tier : stemTiers) {
            const auto model = stems::modelInfo(application, tier.id);
            require(model.isObject(), String::fromUTF8("缺少音轨分离模型清单"));
            const auto file = stems::modelFile(application, storage, model);
            const auto point = calibration[Identifier(String(tier.legacyQuality) + "-stopped")];
            const bool measured = point.isObject() && point["cpu"].toString() == SystemStats::getCpuModel();
            const double perSegment = measured ? (double)point["segmentSeconds"] : tier.secondsPerSegment;
            const double stepSeconds = (double)tier.segmentSamples / tier.overlap / 44100;
            const auto starts = std::ceil(60.0 / stepSeconds) + tier.overlap - 1;
            tiers.add(object({{"tier", tier.tier}, {"id", tier.id}, {"name", model["name"]},
                {"bytes", model["bytes"]}, {"downloaded", stems::modelPresent(file, model)}, {"bundled", model["bundled"]},
                {"estimatedSecondsPerMinute", (measured ? (double)point["fixedSeconds"] : 6.0) + starts * perSegment},
                {"estimatedMeasured", measured}}));
        }
        return object({{"tiers", tiers}});
    }
    if (method == "stems.model_download") {
        const auto id = stringField(p, "id");
        const auto application = applicationFolder(), storage = root.getChildFile("Models");
        const auto model = stems::modelInfo(application, id);
        require(model.isObject() && !(bool)model["bundled"], String::fromUTF8("分离模型不可按需下载"));
        for (auto& existing : jobs) {
            updateJob(*existing);
            if (existing->stemModelDownload && !existing->collected) {
                require(existing->stemModelDownload->progress["id"].toString() == id, String::fromUTF8("请等待其他模型下载完成"));
                return object({{"jobId", existing->id}, {"id", id}});
            }
        }
        auto job = std::make_unique<Job>();
        job->id = Uuid().toString();
        job->kind = "stem_model_download";
        job->outputFile = stems::modelFile(application, storage, model);
        job->stemModelDownload = std::make_unique<StemModelDownload>();
        auto& data = *job->stemModelDownload;
        data.directory = root.getChildFile(".runtime/stem-model-" + job->id);
        data.progress = object({{"jobId", job->id}, {"id", id}, {"state", "downloading"},
                                {"receivedBytes", 0}, {"totalBytes", model["bytes"]}});
        job->resultFile = data.directory.getChildFile("result.json");
        const auto config = data.directory.getChildFile("config.json");
        try {
            require(data.directory.createDirectory().wasOk(), String::fromUTF8("无法创建模型下载任务目录"));
            require(config.replaceWithText(JSON::toString(object({{"method", method}, {"id", id},
                {"modelStorage", storage.getFullPathName()}, {"transferFile", data.directory.getChildFile("transfer.json").getFullPathName()},
                {"progressFile", data.directory.getChildFile("progress.json").getFullPathName()},
                {"cancelFile", data.directory.getChildFile("cancel").getFullPathName()}}))), String::fromUTF8("无法保存模型下载任务"));
            require(job->process.start(StringArray{File::getSpecialLocation(File::currentExecutableFile).getFullPathName(),
                "--analysis-worker", config.getFullPathName(), job->resultFile.getFullPathName()}, 0), String::fromUTF8("无法启动模型下载"));
        } catch (...) {
            cleanStemModelDownload(*job);
            throw;
        }
        if (jobs.size() >= 10) {
            const auto old = std::find_if(jobs.begin(), jobs.end(), [](const auto& previous) { return previous->collected; });
            if (old != jobs.end()) jobs.erase(old);
        }
        auto started = object({{"jobId", job->id}, {"id", id}});
        jobs.push_back(std::move(job));
        if (onStemModelProgress) onStemModelProgress(data.progress.clone());
        return started;
    }
    if(method=="stems.estimate") {
        auto* source=dynamic_cast<te::WaveAudioClip*>(clip(stringField(p,"clipId")));
        require(source,String::fromUTF8("请选择音频片段"));
        const auto& tier = stemTier(p, p["quality"].toString());
        const bool realtime=edit->getTransport().isPlaying()||edit->getTransport().isRecording();
        const double seconds=source->getPosition().getLength().inSeconds();
        const int n=std::max(1,(int)std::llround(seconds*44100)),segment=tier.segmentSamples,
            step=segment/tier.overlap,border=segment-step;
        const bool reflected = n > 2 * border;
        const int segments = String(tier.tier) == "vocals"
            ? (int)std::ceil((n + (reflected ? border : 0)) / (double)step)
            : std::max(1, (int)std::ceil((n + (reflected ? 2 * border : 0) - segment) / (double)step) + 1);
        const auto calibration=JSON::parse(root.getChildFile(".runtime/stem-speeds.json"));
        const auto point=calibration[Identifier(String(tier.legacyQuality)+(realtime?"-playing":"-stopped"))];
        const bool measured=point.isObject()&&point["cpu"].toString()==SystemStats::getCpuModel();
        const double perSegment=measured?(double)point["segmentSeconds"]:tier.secondsPerSegment;
        return object({{"estimatedSeconds",(measured?(double)point["fixedSeconds"]:6.)+segments*perSegment},
            {"measured",measured},{"provider",measured?point["provider"]:var("auto")},{"segments",segments}});
    }
    if(method=="stems.status")return jobStatus(stringField(p,"jobId"));
    if(method=="stems.cancel") {
        for (auto& job : jobs) if (job->id == stringField(p, "jobId")) {
            if (job->stemModelDownload) updateJob(*job);
            require(!job->collected, String::fromUTF8("该分离任务已结束"));
            if (job->stemModelDownload) {
                require(job->stemModelDownload->directory.getChildFile("cancel").replaceWithText("cancel"),
                        String::fromUTF8("无法取消模型下载"));
                return true;
            }
            require(job->separation != nullptr, String::fromUTF8("不是音轨分离任务"));
            stopSeparation(*job);
            return true;
        }
        throw std::runtime_error("音轨分离任务不存在");
    }
    require(method=="stems.separate",String::fromUTF8("未知音轨分离命令"));
    require(!edit->getTransport().isRecording(),String::fromUTF8("请停止录音后再分离音轨"));
    auto* source=dynamic_cast<te::WaveAudioClip*>(clip(stringField(p,"clipId")));require(source,String::fromUTF8("请选择音频片段"));
    const String quality=p.hasProperty("quality")?stringField(p,"quality"):"fast";
    const auto& tier = stemTier(p, quality);
    const bool vocalModel = String(tier.tier) == "vocals";
    const String mode=p.hasProperty("mode")?stringField(p,"mode"):(vocalModel ? "vocals" : "four");
    require(mode=="four"||mode=="vocals"||mode=="instrumental",String::fromUTF8("请选择四轨、只提取人声或去除人声"));
    require(quality=="fast"||quality=="high",String::fromUTF8("请选择快速或高质量"));
    require(!vocalModel || mode != "four", String::fromUTF8("人声专用档支持提取人声或伴奏"));
    const auto storage = root.getChildFile("Models");
    if (vocalModel) {
        const auto application = applicationFolder();
        const auto model = stems::modelInfo(application, tier.id);
        require(model.isObject() && stems::modelPresent(stems::modelFile(application, storage, model), model),
                String::fromUTF8("请先下载人声专用分离模型"));
    }
    const bool lossless=p.hasProperty("lossless")?boolField(p,"lossless"):true;
    for(auto& existing:jobs){updateJob(*existing);require(existing->collected,String::fromUTF8("请等待当前后台任务结束"));}
    AudioFormatManager formats;formats.registerBasicFormats();const File original=source->getCurrentSourceFile();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(original));
    require(reader && reader->numChannels>=1 && reader->numChannels<=64,String::fromUTF8("需要可读取的音频片段"));
    const int rate=(int)std::llround(reader->sampleRate),channels=reader->numChannels==1?1:2;
    const auto pos=source->getPosition();const auto frames=(int64)std::llround(pos.getLength().inSeconds()*rate);
    require(frames>0 && frames<=std::numeric_limits<int>::max(),String::fromUTF8("音频长度超出分离范围"));
    auto job=std::make_unique<Job>();job->id=Uuid().toString();job->kind="separation";job->separation=std::make_unique<SeparationJob>();
    auto& data=*job->separation;data.project=projectFolder;data.projectState=edit->state;
    data.source=original;data.size=original.getSize();data.modified=original.getLastModificationTime().toMilliseconds();
    data.clipId=source->itemID.toString();data.clipState=source->state;data.stateXml=source->state.toXmlString();
    data.directory=root.getChildFile(".runtime/stems-"+job->id);
    data.destination=projectFolder.getChildFile("Assets/Separated-"+job->id);
    data.snapshot=projectFolder.getChildFile("stems-source-"+job->id+".tracktionedit");
    try {
        require(data.directory.getChildFile("output").createDirectory().wasOk() && projectFolder.getChildFile("Assets").createDirectory().wasOk(),String::fromUTF8("无法准备分离工作目录"));
        ValueTree snapshot(te::IDs::EDIT);snapshot.copyPropertiesFrom(edit->state,nullptr);
        snapshot.appendChild(edit->tempoSequence.getState().createCopy(),nullptr);
        ValueTree trackState(te::IDs::TRACK);trackState.setProperty(te::IDs::id,source->getTrack()->itemID.toVar(),nullptr);
        auto audio=source->state.createCopy();audio.setProperty(te::IDs::source,original.getFullPathName(),nullptr);
        audio.setProperty(te::IDs::mute,false,nullptr);
        // Keep clip processing (speed, loops, Warp, pitch/take state) in the
        // isolated render; gains and fades remain editable on the result clips.
        for(const auto& key:{"fadeIn","fadeOut","gain","pan","AFM_FADE_IN_START","AFM_FADE_IN_END","AFM_FADE_OUT_START","AFM_FADE_OUT_END"})audio.removeProperty(key,nullptr);
        audio.setProperty("fadeIn",0.,nullptr);audio.setProperty("fadeOut",0.,nullptr);audio.setProperty("gain",0.,nullptr);audio.setProperty("pan",0.,nullptr);
        trackState.appendChild(audio,nullptr);snapshot.appendChild(trackState,nullptr);
        auto xml=snapshot.createXml();require(xml && xml->writeTo(data.snapshot),String::fromUTF8("无法保存片段快照"));
        const int64 startFrame=std::llround(pos.getStart().inSeconds()*rate),prelude=startFrame%512;
        const File rendered=data.directory.getChildFile("input.wav");
        job->resultFile=data.directory.getChildFile("render-result.json");
        data.config=object({{"method","stems.separate"},{"path",rendered.getFullPathName()},{"firstFrame",prelude},{"frames",frames},
            {"sampleRate",rate},{"channels",channels},{"mode",mode},{"quality",tier.legacyQuality},{"lossless",lossless},
            {"modelId",tier.id},{"tier",tier.tier},{"modelStorage",storage.getFullPathName()},
            {"realtime",edit->getTransport().isPlaying()||edit->getTransport().isRecording()},
            {"controlFile",data.directory.getChildFile("control.json").getFullPathName()},
            {"outputDirectory",data.directory.getChildFile("output").getFullPathName()},
            {"progressFile",data.directory.getChildFile("progress.json").getFullPathName()},{"cancelFile",data.directory.getChildFile("cancel").getFullPathName()}});
        data.worker=std::make_unique<ChildProcess>();
        require(data.worker->start(StringArray{File::getSpecialLocation(File::currentExecutableFile).getFullPathName(),"--render",data.snapshot.getFullPathName(),rendered.getFullPathName(),
            String((frames+prelude)/(double)rate,12),job->resultFile.getFullPathName(),root.getChildFile(".runtime/plugins.xml").getFullPathName(),
            String((startFrame-prelude)/(double)rate,12),"clip_separation","master",String(rate),"32"},0),String::fromUTF8("无法启动片段准备进程"));
    } catch(...) {cleanSeparation(*job);throw;}
    const String id=job->id;if(jobs.size()>=10)jobs.erase(jobs.begin());jobs.push_back(std::move(job));return object({{"jobId",id}});
}
}
