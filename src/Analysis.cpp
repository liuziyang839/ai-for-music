#include "Commands.h"
#include "AnalysisTypes.h"
#include "Warp.h"
#include "SongAnalysisDSP.h"

namespace afm {
using namespace juce;
namespace {
var sourceDescription(te::WaveAudioClip& clip) {
    const auto pos=clip.getPosition();return object({{"start",pos.getStart().inSeconds()},{"end",pos.getEnd().inSeconds()},
        {"offset",pos.offset.inSeconds()},{"source",clip.getCurrentSourceFile().getFullPathName()},{"state",clip.state.createCopy().toXmlString()}});
}
}
void Session::stopAnalysis(Job& job) {
    if(job.collected)return;
    auto& a=*job.analysis;
    a.cancelled=true;a.cancelFile.replaceWithText("cancel");
    if(a.worker&&a.worker->isRunning()&&!a.worker->waitForProcessToFinish(750)) {a.worker->kill();a.worker->waitForProcessToFinish(1000);}
    updateAnalysis(job);
}
bool Session::updateAnalysis(Job& job) {
    auto&a=*job.analysis;
    if(job.collected)return true;
    if(a.worker&&a.worker->isRunning()) {
        if(Time::getMillisecondCounterHiRes()-job.started>600000){a.worker->kill();a.worker->waitForProcessToFinish(1000);job.result=object({{"ok",false},{"error","Analysis timed out"}});}
        else return false;
    }
    if(!job.result.isObject())job.result=JSON::parse(job.resultFile);
    if(a.cancelled)job.result=object({{"ok",false},{"cancelled",true},{"error","Analysis cancelled"}});
    if(!job.result.isObject())job.result=object({{"ok",false},{"error","Analysis worker exited without a result"}});
    if (a.method == "tempo.detect_curve") job.result.getDynamicObject()->setProperty("clipId", a.clipId);
    if (a.method == "analysis.song" && (bool)job.result["ok"]) previewSong(job);
    a.worker.reset(); // Release the native process handle even while history retains this job.
    a.configFile.deleteFile();a.cancelFile.deleteFile();
    a.configFile.getSiblingFile("templates").deleteRecursively();
    job.collected=true;return true;
}
var Session::executeAnalysis(const String& method,const var&p) {
    const auto application=File::getSpecialLocation(File::currentExecutableFile).getParentDirectory();
    if(method=="analysis.models")return analysis::modelCatalog(application,p.hasProperty("licenses")?boolField(p,"licenses"):false);
    if(method=="analysis.cancel") {
        for(auto&j:jobs)if(j->id==stringField(p,"jobId")){require(j->analysis&&!j->collected,"No running analysis for this job");stopAnalysis(*j);return true;}
        throw std::runtime_error("Analysis job not found");
    }
    if (method == "analysis.song_apply" || method == "analysis.chord_pick") return executeSongEdit(method, p);
    if(method.startsWith("analysis.apply_")) {
        Job* job=nullptr;for(auto&j:jobs)if(j->id==stringField(p,"jobId"))job=j.get();
        require(job&&job->analysis,"Analysis job not found");updateJob(*job);auto&a=*job->analysis;
        require(job->collected&&(bool)job->result["ok"],"Analysis has no completed result");
        require(a.projectState==edit->state,"Analysis belongs to another project session; analyze again");
        require(a.source.existsAsFile()&&a.source.getSize()==a.size&&a.source.getLastModificationTime().toMilliseconds()==a.modified,"Analysis source changed; analyze again");
        te::WaveAudioClip* source=nullptr;
        if(a.clipId.isNotEmpty()){source=dynamic_cast<te::WaveAudioClip*>(clip(a.clipId));require(source&&JSON::toString(sourceDescription(*source))==JSON::toString(a.sourceInfo),"Analyzed clip changed; analyze again");}
        const auto applied=Identifier("AFM_ANALYSIS_"+job->id.removeCharacters("-"));
        require(!edit->state.hasProperty(applied),"This analysis result is already applied");
        require(!edit->getTransport().isRecording(),"Stop recording before applying analysis");var result;
        if(method=="analysis.apply_midi") {
            require(a.method=="analysis.audio_to_midi"&&job->result["notes"].isArray()&&job->result["notes"].size()>0,"No transcribed notes to apply");
            auto created=execute("track.add",object({{"kind","instrument"},{"name",a.mode=="drums"?String::fromUTF8("鼓音频转换"):a.mode=="harmony"?String::fromUTF8("和声音频转换"):String::fromUTF8("旋律音频转换")},{"instrument",a.mode!="drums"}}));
            const auto trackId=created["trackId"].toString();
            if(a.mode=="drums") {execute("plugin.builtin",object({{"trackId",trackId},{"type","afm_drum_machine"}}));execute("drum.kit_load",object({{"trackId",trackId},{"kit",808}}));}
            const double startBeat=timeBeat(*edit,te::TimePosition::fromSeconds(a.start));
            const double endBeat=timeBeat(*edit,te::TimePosition::fromSeconds(a.start+a.end-a.first));juce::Array<var>notes;
            for(const auto&n:*job->result["notes"].getArray()) {
                const double begin=timeBeat(*edit,te::TimePosition::fromSeconds(a.start+(double)n["startSeconds"]));
                const double end=timeBeat(*edit,te::TimePosition::fromSeconds(a.start+(double)n["endSeconds"]));
                notes.add(object({{"pitch",n["pitch"]},{"velocity",n["velocity"]},{"startBeat",std::max(0.,begin-startBeat)},{"lengthBeats",std::max(.001,end-begin)}}));
            }
            result=execute("midi.add",object({{"trackId",trackId},{"startBeat",startBeat},{"lengthBeats",std::max(.01,endBeat-startBeat)},{"notes",notes}}));
            result.getDynamicObject()->setProperty("trackId",trackId);
            if(a.mode=="harmony") clip(result["clipId"].toString())->state.setProperty("AFM_DETECTED_HARMONY",true,&edit->getUndoManager());
            if(job->result["pitchBends"].size()>0) {
                auto*midi=dynamic_cast<te::MidiClip*>(clip(result["clipId"].toString()));
                for(const auto&bend:*job->result["pitchBends"].getArray()) {
                    const double at=timeBeat(*edit,te::TimePosition::fromSeconds(a.start+(double)bend["seconds"]));
                    midi->getSequence().addControllerEvent(te::BeatPosition::fromBeats(at-startBeat),te::MidiControllerEvent::pitchWheelType,(int)bend["value"],&edit->getUndoManager());
                }
            }
        }else if(method=="analysis.apply_key") {
            require(a.method=="analysis.key","Key analysis required");const int c=p.hasProperty("candidate")?integerField(p,"candidate",0,2):0;
            const auto selected=job->result["candidates"][c];result=execute("project.key",object({{"root",selected["root"]},{"mode",selected["mode"]}}));
        }else if(method=="analysis.apply_tempo") {
            require(a.method=="analysis.tempo","Tempo analysis required");const int c=p.hasProperty("candidate")?integerField(p,"candidate",0,1):0;
            const auto selected=job->result["candidates"][c];const double bpm=selected["bpm"];
            const auto action=p.hasProperty("action")?stringField(p,"action"):"project";
            if(action=="project")result=execute("tempo.set",object({{"beat",0},{"bpm",bpm}}));
            else {
                require(action=="stretch"&&source,"Stretch requires an analyzed audio clip");
                execute("warp.enable",object({{"clipId",a.clipId},{"sourceBpm",bpm}}));
                const double firstBeat=(double)selected["firstBeatSeconds"]*bpm/60;
                const double current=source->getStartBeat().inBeats();
                const double target=std::ceil(current+firstBeat-1e-6)-firstBeat;
                source->setStart(beatTime(*edit,std::max(0.,target)),false,true);
                result=execute("warp.get",object({{"clipId",a.clipId}}));
            }
        }else throw std::runtime_error("Unknown analysis application command");
        edit->state.setProperty(applied,true,&edit->getUndoManager());return result;
    }
    const bool song = method == "analysis.song";
    require(song||method=="analysis.audio_to_midi"||method=="analysis.tempo"||method=="analysis.key"||method=="analysis.inspect"||method=="analysis.inference_probe","Unknown analysis command");
    const auto mode=method=="analysis.audio_to_midi"?stringField(p,"mode"):String();
    require(mode.isEmpty()||mode=="melody"||mode=="drums"||mode=="harmony","Choose melody, harmony or drums");
    if(p.hasProperty("pitchBends"))boolField(p,"pitchBends");
    const double sensitivity=p.hasProperty("sensitivity")?numberField(p,"sensitivity",0,1):.5;
    if(p.hasProperty("sensitivity"))require(mode=="harmony","Sensitivity requires harmony mode");
    if(p.hasProperty("captureTensors")){boolField(p,"captureTensors");require(method=="analysis.inference_probe"||mode=="harmony","Tensor diagnostics require model inference");}
    for(auto&j:jobs){updateJob(*j);require(j->collected,"Another scan, render or analysis is still running");}
    auto job=std::make_unique<Job>();job->id=Uuid().toString();job->kind="analysis";job->analysis=std::make_unique<AnalysisJob>();auto&a=*job->analysis;
    a.method=method;a.mode=mode;a.projectState=edit->state;
    require(song ? p.hasProperty("clipId") != p.hasProperty("trackId") && !p.hasProperty("path") :
        p.hasProperty("clipId") != p.hasProperty("path"), song ? "Choose an audio clip or track" : "Choose an audio clip or one file path");
    if (song && p.hasProperty("trackId")) {
        auto* owner = track(stringField(p,"trackId"));
        for (auto* candidate : owner->getClips()) if (dynamic_cast<te::WaveAudioClip*>(candidate)) {
            require(a.clipId.isEmpty(), "Track has multiple audio clips; choose a clip");
            a.clipId = candidate->itemID.toString();
        }
        require(a.clipId.isNotEmpty(), "Track has no audio clip");
    }
    if (p.hasProperty("clipId")) a.clipId = stringField(p, "clipId");
    if(a.clipId.isNotEmpty()) {
        auto*wave=dynamic_cast<te::WaveAudioClip*>(clip(a.clipId));require(wave,"Audio clip required");
        const auto reason=warpEligibility(*wave);require(reason.isEmpty()&&!warpState(*wave).isValid(),"Bounce existing time/pitch processing or take comps before analyzing: "+reason);
        a.source=wave->getCurrentSourceFile();a.sourceInfo=sourceDescription(*wave);a.first=wave->getPosition().offset.inSeconds();a.end=a.first+wave->getPosition().getLength().inSeconds();a.start=wave->getPosition().getStart().inSeconds();
        if (song && p.hasProperty("range")) {
            const auto range = p["range"];
            const auto first = numberField(range, "start", a.first, a.end);
            const auto end = numberField(range, "end", first, a.end);
            a.start += first - a.first;
            a.first = first;
            a.end = end;
        }
    } else {a.source=File(stringField(p,"path"));a.first=p.hasProperty("firstSeconds")?numberField(p,"firstSeconds",0,86400):0;a.end=p.hasProperty("endSeconds")?numberField(p,"endSeconds",0,86400):-1;a.start=p.hasProperty("startBeat")?beatTime(*edit,numberField(p,"startBeat",0,1000000)).inSeconds():0;}
    AudioFormatManager formats;formats.registerBasicFormats();std::unique_ptr<AudioFormatReader>reader(formats.createReaderFor(a.source));
    require(reader&&reader->numChannels>0&&reader->numChannels<=8,"Analysis source cannot be decoded");const double duration=reader->lengthInSamples/reader->sampleRate;
    if(a.end<0)a.end=duration;require(a.first>=0&&a.end>a.first&&a.end<=duration+.0001&&a.end-a.first<=600,"Analysis range must contain 0..600 seconds of available audio");
    a.size=a.source.getSize();a.modified=a.source.getLastModificationTime().toMilliseconds();
    const auto directory=root.getChildFile(".runtime/analysis").getChildFile(job->id);require(directory.createDirectory().wasOk(),"Cannot create analysis workspace");
    a.configFile=directory.getChildFile("config.json");a.progressFile=directory.getChildFile("progress.json");a.cancelFile=directory.getChildFile("cancel");job->resultFile=directory.getChildFile("result.json");
    auto config=object({{"path",a.source.getFullPathName()},{"firstSeconds",a.first},{"endSeconds",a.end},{"method",method},{"mode",mode},{"pitchBends",p["pitchBends"]},{"sensitivity",sensitivity},{"captureTensors",p["captureTensors"]},{"progressFile",a.progressFile.getFullPathName()},{"cancelFile",a.cancelFile.getFullPathName()}});
    if (song) {
        const auto& meter = edit->tempoSequence.getTimeSigAt(te::TimePosition::fromSeconds(a.start));
        const auto beatModel = p.hasProperty("beatModel") ? stringField(p, "beatModel") : String("beat-this-small0");
        require(beatModel == "smart-tempo" || beatModel == "beat-this-small0", "Unknown song beat model");
        const auto chordModel = p.hasProperty("chordModel") ? stringField(p, "chordModel") : String(analysis::defaultSongChordModel);
        require(chordModel == "chordino" || chordModel == "spectral-chroma", "Unknown song chord model");
        config.getDynamicObject()->setProperty("numerator", meter.numerator.get());
        config.getDynamicObject()->setProperty("denominator", meter.denominator.get());
        config.getDynamicObject()->setProperty("beatModel", beatModel);
        config.getDynamicObject()->setProperty("chordModel", chordModel);
    }
    require(a.configFile.replaceWithText(JSON::toString(config)),"Cannot write analysis request");
    a.worker=std::make_unique<ChildProcess>();
    require(a.worker->start(StringArray{File::getSpecialLocation(File::currentExecutableFile).getFullPathName(),"--analysis-worker",a.configFile.getFullPathName(),job->resultFile.getFullPathName()},0),"Cannot start analysis worker");
    const auto id=job->id;if(jobs.size()>=10)jobs.erase(jobs.begin());jobs.push_back(std::move(job));return object({{"jobId",id}});
}
}
