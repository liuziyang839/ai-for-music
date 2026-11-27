#include "AnalysisWorker.h"
#include "StemWorker.h"
#include "SmartTempoDSP.h"
#include "SongAnalysisDSP.h"
#include <chrono>
#define NOMINMAX
#include <windows.h>
namespace afm::analysis {
var runWorker(const File& configFile,const File& applicationFolder) {
    juce::Process::setPriority(juce::Process::LowPriority);
    const auto config=juce::JSON::parse(configFile);
    const File cancelled(config["cancelFile"].toString()),progressFile(config["progressFile"].toString());
    const auto started=std::chrono::steady_clock::now();double lastProgress=-1;String lastMessage;
    const Progress progress=[&](double value,const String& message){
        need(!cancelled.existsAsFile(),"Analysis cancelled");
        value=std::max(lastProgress,value);
        if(value>=lastProgress+.005||value>=1||message!=lastMessage){
            juce::TemporaryFile temporary(progressFile);
            need(temporary.getFile().replaceWithText(juce::JSON::toString(record({{"progress",value},{"message",message},{"workerPid",(juce::int64)GetCurrentProcessId()}})))
                &&temporary.overwriteTargetFileWithTemporary(),"Cannot publish analysis progress");
            lastProgress=value;lastMessage=message;
        }
    };
    try {
        need(config.isObject(),"Invalid analysis configuration");
        if(config["method"].toString()=="stems.separate")return stems::separateFile(config,applicationFolder,progress);
        if(config["method"].toString()=="stems.model_download")return stems::downloadModel(config,applicationFolder,progress);
        if (config["method"].toString() == "tempo.detect_curve" && config["onsets"].isArray()) {
            std::vector<BeatOnset> onsets;
            for (const auto& row : *config["onsets"].getArray())
                onsets.push_back({(double)row["seconds"], (double)row["strength"], (double)row["bass"]});
            auto result = tempoCurve(onsets, (double)config["duration"], (int)config["beatsPerBar"],
                (double)config["beatUnit"], progress);
            auto* fields = result.getDynamicObject();
            const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
            fields->setProperty("ok", true);
            fields->setProperty("algorithm", "onset-envelope-interval-dp-1");
            fields->setProperty("elapsedSeconds", elapsed);
            fields->setProperty("secondsPerMinute", elapsed * 60 / (double)config["duration"]);
            progress(1, "Analysis complete");
            return result;
        }
        const File source(config["path"].toString());
        const auto size=source.getSize(),modified=source.getLastModificationTime().toMilliseconds();
        const double first=config.hasProperty("firstSeconds")?(double)config["firstSeconds"]:0;
        const double end=config.hasProperty("endSeconds")?(double)config["endSeconds"]:-1;
        if (config["method"].toString() == "analysis.song") {
            const auto beatModel = config["beatModel"].toString();
            const auto chordModel = config.hasProperty("chordModel") ? config["chordModel"].toString() : String(defaultSongChordModel);
            need(chordModel == "chordino" || chordModel == "spectral-chroma", "Unknown song chord model");
            if (beatModel == "beat-this-small0" && !applicationFolder.getChildFile("models/beat-this-small0.onnx").existsAsFile())
                return record({{"ok", false}, {"error", "Beat This! model is missing"},
                    {"errorCode", "model_missing"}, {"modelId", beatModel}});
            Audio rhythm, nativeChord;
            const bool useChordino = chordModel == "chordino";
            if (beatModel == "smart-tempo")
                rhythm = readAudio(source, first, end,
                    [&](double p, const String& message) { progress(.07 * p, message); }, 0, true);
            const auto pitched = readAudio(source, first, end,
                [&](double p, const String& message) { progress(.07 + (useChordino ? .03 : .07) * p, message); });
            if (useChordino)
                nativeChord = readAudio(source, first, end,
                    [&](double p, const String& message) { progress(.10 + .04 * p, message); }, 0);
            auto result = song(rhythm, pitched, nativeChord, first, (int)config["numerator"], (int)config["denominator"],
                applicationFolder, beatModel, chordModel, progress);
            need(source.getSize()==size&&source.getLastModificationTime().toMilliseconds()==modified,"Audio source changed during analysis");
            result.getDynamicObject()->setProperty("ok", true);
            result.getDynamicObject()->setProperty("audioSeconds", pitched.seconds());
            result.getDynamicObject()->setProperty("elapsedSeconds",
                std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
            progress(1, "Analysis complete");
            return result;
        }
        auto audio=readAudio(source,first,end,progress,
            config["method"].toString() == "tempo.detect_curve" ? 0 : 22050,
            config["method"].toString() == "tempo.detect_curve");
        const auto method=config["method"].toString();var result;String algorithm;
        const bool harmony=method=="analysis.audio_to_midi"&&config["mode"].toString()=="harmony";
        if (method == "tempo.detect_curve") {
            result = tempoCurve(audio, (int)config["beatsPerBar"], (double)config["beatUnit"], progress);
            algorithm = "onset-envelope-interval-dp-1";
        }
        else if(method=="analysis.inference_probe"||harmony) {
            const Progress inferenceProgress=[&](double value,const String&message){progress(harmony?.15+.68*value:value,message);};
            const auto model=runBasicPitch(audio,applicationFolder,inferenceProgress,harmony||(bool)config["captureTensors"]);
            auto options=polyphonyOptions(config.hasProperty("sensitivity")?(double)config["sensitivity"]:.5);
            options.captureRawNotes=(bool)config["captureTensors"];
            result=harmony?polyphony(model,progress,options):record({});
            if(harmony)result.getDynamicObject()->setProperty("sensitivity",config.hasProperty("sensitivity")?(double)config["sensitivity"]:.5);
            auto* fields=result.getDynamicObject();
            fields->setProperty("provider","CPUExecutionProvider");fields->setProperty("inferenceWindows",model.windows);
            fields->setProperty("inferenceSeconds",model.inferenceSeconds);fields->setProperty("inferenceSecondsPerMinute",model.inferenceSeconds*60/audio.seconds());
            fields->setProperty("modelSessionSeconds",model.sessionSeconds);
            if((bool)config["captureTensors"]) {
                const auto file=configFile.getSiblingFile("model-tensors.bin");juce::FileOutputStream stream(file);
                need(!stream.failedToOpen()&&stream.setPosition(0)&&stream.truncate().wasOk(),"Cannot write tensor diagnostic");
                need(stream.write("AFMBP001",8),"Cannot write tensor header");stream.writeInt(model.frames);
                for(const auto* data:{&model.notes,&model.onsets,&model.contours})
                    need(stream.write(data->data(),data->size()*sizeof(float)),"Cannot write tensor data");
                stream.flush();fields->setProperty("tensorFile",file.getFullPathName());fields->setProperty("tensorFrames",model.frames);
            }
            algorithm="basic-pitch-0.4.0/ORT-1.23.2";
        }
        else {
            juce::AudioFormatManager formats;formats.registerBasicFormats();std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(source));
            auto attacks=transients(source,first,std::min(first+audio.seconds(),reader->lengthInSamples/reader->sampleRate),reader->sampleRate,progress);
            if(method=="analysis.tempo"){result=tempo(audio,attacks,progress);algorithm="onset-tempogram-dp-1";}
            else if(method=="analysis.key"){result=key(audio,progress);algorithm="HPCP-Krumhansl-Schmuckler-1";}
            else if(method=="analysis.inspect"){result=inspect(audio,attacks,progress);algorithm="transient-spectral-recommendation-1";}
            else if(method=="analysis.audio_to_midi"&&config["mode"].toString()=="melody"){result=melody(audio,attacks,(bool)config["pitchBends"],progress);algorithm="pYIN-beta-viterbi-1";}
            else if(method=="analysis.audio_to_midi"&&config["mode"].toString()=="drums"){result=drums(audio,attacks,configFile.getSiblingFile("templates"),progress);algorithm="multiband-flux-NNLS-2";}
            else need(false,"Unsupported analysis mode");
        }
        need(source.getSize()==size&&source.getLastModificationTime().toMilliseconds()==modified,"Audio source changed during analysis");
        const double elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
        auto*o=result.getDynamicObject();o->setProperty("ok",true);o->setProperty("algorithm",algorithm);o->setProperty("audioSeconds",audio.seconds());o->setProperty("elapsedSeconds",elapsed);o->setProperty("secondsPerMinute",elapsed*60/audio.seconds());
        progress(1,"Analysis complete");return result;
    }catch(const std::exception&e){return record({{"ok",false},{"cancelled",cancelled.existsAsFile()},{"error",String::fromUTF8(e.what())}});}
}
}
