#include "../src/PitchTypes.h"
#include "../src/PitchEditModel.h"
#include "../src/AnalysisTypes.h"
#include <iostream>

int main(int argc,char** argv) {
    using namespace juce;
    try {
        if(argc!=2)throw std::runtime_error("Expected one JSON pitch request path");
        const auto request=JSON::parse(File(String::fromUTF8(argv[1])));
        AudioFormatManager formats;formats.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(File(request["input"].toString())));
        if(!reader||reader->numChannels<1||reader->numChannels>8||reader->lengthInSamples>192000*600)throw std::runtime_error("Cannot read pitch input");
        AudioBuffer<float> audio((int)reader->numChannels,(int)reader->lengthInSamples);
        if(!reader->read(&audio,0,audio.getNumSamples(),0,true,true))throw std::runtime_error("Cannot decode pitch input");
        if (request["operation"].toString() == "pyin_frames") {
            afm::analysis::Audio mono;
            const auto size = int(audio.getNumSamples() * mono.rate / reader->sampleRate);
            mono.samples.resize(size_t(size));
            LagrangeInterpolator resampler;
            resampler.process(reader->sampleRate / mono.rate, audio.getReadPointer(0), mono.samples.data(), size,
                              audio.getNumSamples(), 0);
            const auto frames = afm::analysis::trackPitch(mono, [](double, const String&) {});
            Array<var> rows;
            for (const auto& frame : frames)
                rows.add(Array<var>{frame.seconds, frame.note < 0 ? var{} : var(frame.midi), frame.probability});
            if (!File(request["report"].toString()).replaceWithText(JSON::toString(var(rows), true)))
                throw std::runtime_error("Cannot write pYIN frames");
            return 0;
        }
        afm::pitch::RenderOptions options;options.engine=request["engine"].toString();
        options.semitones=request["semitones"];options.timeRatio=request.hasProperty("timeRatio")?(double)request["timeRatio"]:1;
        options.formantSemitones=request["formantSemitones"];options.preserveFormants=!request.hasProperty("preserveFormants")||(bool)request["preserveFormants"];
        afm::pitch::RenderResult result;
        var model;
        if (request["operation"].toString() == "detect") {
            model = afm::pitch::serialize(afm::pitch::detect(audio, reader->sampleRate));
            result.audio.makeCopyOf(audio);
        } else if (request.hasProperty("model")) {
            model = request["model"];
            result = afm::pitch::renderEdits(audio, afm::pitch::deserialize(model));
        } else result = afm::pitch::render(audio,reader->sampleRate,options);
        const File file(request["output"].toString());
        if (file == File(request["input"].toString())) throw std::runtime_error("Output must have a separate path");
        TemporaryFile temporary(file);
        WavAudioFormat wave;std::unique_ptr<AudioFormatWriter> writer(wave.createWriterFor(temporary.getFile().createOutputStream().release(),reader->sampleRate,
            (unsigned)audio.getNumChannels(),32,{},0));
        if(!writer||!writer->writeFromAudioSampleBuffer(result.audio,0,result.audio.getNumSamples()))throw std::runtime_error("Cannot write pitch output");
        writer.reset();
        if (!temporary.overwriteTargetFileWithTemporary()) throw std::runtime_error("Cannot publish pitch output");
        auto* fields=new DynamicObject;
        fields->setProperty("engine",result.version);fields->setProperty("processingSeconds",result.processingSeconds);
        fields->setProperty("sampleRate",reader->sampleRate);fields->setProperty("inputFrames",audio.getNumSamples());
        fields->setProperty("outputFrames",result.audio.getNumSamples());fields->setProperty("trimmedFrames",result.trimmedFrames);
        fields->setProperty("generatedFrames",result.generatedFrames);
        fields->setProperty("diagnostics",result.diagnostics);
        fields->setProperty("model",model);
        if(!File(request["report"].toString()).replaceWithText(JSON::toString(var(fields))))throw std::runtime_error("Cannot write pitch metadata");
        return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
