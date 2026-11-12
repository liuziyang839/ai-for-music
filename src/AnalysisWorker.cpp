#include "AnalysisWorker.h"
#include <chrono>
#define NOMINMAX
#include <windows.h>
namespace afm::analysis {
var runWorker(const File& configFile,const File& applicationFolder) {
    juce::Process::setPriority(juce::Process::LowPriority);
    const auto config=juce::JSON::parse(configFile);
    const File cancelled(config["cancelFile"].toString()),progressFile(config["progressFile"].toString());
    const auto started=std::chrono::steady_clock::now();double lastProgress=-1;
    const Progress progress=[&](double value,const String& message){
        need(!cancelled.existsAsFile(),"Analysis cancelled");
        value=std::max(lastProgress,value);
        if(value>=lastProgress+.005||value>=1){progressFile.replaceWithText(juce::JSON::toString(record({{"progress",value},{"message",message},{"workerPid",(juce::int64)GetCurrentProcessId()}})));lastProgress=value;}
    };
    try {
        need(config.isObject(),"Invalid analysis configuration");
        const File source(config["path"].toString());
        const auto size=source.getSize(),modified=source.getLastModificationTime().toMilliseconds();
        const double first=config.hasProperty("firstSeconds")?(double)config["firstSeconds"]:0;
        auto audio=readAudio(source,first,config.hasProperty("endSeconds")?(double)config["endSeconds"]:-1,progress);
        const auto method=config["method"].toString();var result;String algorithm;
        if(method=="analysis.inference_probe") {
            const auto model=runBasicPitch(audio,applicationFolder,progress,false);
            result=record({{"provider","CPUExecutionProvider"},{"inferenceWindows",model.windows},
                {"inferenceSeconds",model.inferenceSeconds},{"inferenceSecondsPerMinute",model.inferenceSeconds*60/audio.seconds()},
                {"modelSessionSeconds",model.sessionSeconds}});algorithm="basic-pitch-0.4.0/ORT-1.23.2";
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
