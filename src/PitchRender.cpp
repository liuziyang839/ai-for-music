#include "PitchTypes.h"
#include "signalsmith-stretch.h"
#include <chrono>
#include <cmath>
#include <stdexcept>
#if AFM_PITCH_RUBBERBAND
#include <rubberband/RubberBandStretcher.h>
#endif

namespace afm::pitch {
double controlAt(const std::vector<ControlPoint>& curve, double seconds) {
    if (curve.empty()) return 0;
    const auto right = std::upper_bound(curve.begin(), curve.end(), seconds,
        [](double value, const ControlPoint& point) { return value < point.seconds; });
    if (right == curve.begin()) return right->semitones;
    if (right == curve.end()) return curve.back().semitones;
    const auto& left = *(right - 1);
    const double fraction = (seconds - left.seconds) / (right->seconds - left.seconds);
    return left.semitones + fraction * (right->semitones - left.semitones);
}
namespace {
void need(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
RenderResult signalsmith(const juce::AudioBuffer<float>& input, double rate, const RenderOptions& options, const Progress& progress) {
    ::signalsmith::stretch::SignalsmithStretch<float> processor(734105);
    processor.presetDefault(input.getNumChannels(), (float)rate);
    processor.setTransposeSemitones((float)options.semitones);
    processor.setFormantSemitones((float)options.formantSemitones, options.preserveFormants);
    const int delay = (int)std::llround(processor.inputLatency() * options.timeRatio) + processor.outputLatency();
    const int extra = processor.inputLatency() + (int)std::ceil(processor.outputLatency() / options.timeRatio) + processor.blockSamples();
    juce::AudioBuffer<float> padded(input.getNumChannels(), input.getNumSamples() + extra);
    padded.clear();
    for (int c=0; c<input.getNumChannels(); ++c) padded.copyFrom(c, 0, input, c, 0, input.getNumSamples());
    const int outputFrames = (int)std::llround(padded.getNumSamples() * options.timeRatio);
    juce::AudioBuffer<float> raw(input.getNumChannels(), outputFrames);
    std::vector<const float*> in((size_t)input.getNumChannels());
    std::vector<float*> out((size_t)input.getNumChannels());
    int outputAt=0;
    for (int at=0; at<padded.getNumSamples(); at+=256) {
        const int count=std::min(256, padded.getNumSamples()-at);
        processor.setTransposeSemitones((float)(options.semitones + controlAt(options.pitchCurve, at / rate)));
        processor.setFormantSemitones((float)(options.formantSemitones + controlAt(options.formantCurve, at / rate)), options.preserveFormants);
        const int end=(int)std::llround((at+count)*options.timeRatio);
        for (int c=0; c<input.getNumChannels(); ++c) { in[(size_t)c]=padded.getReadPointer(c,at); out[(size_t)c]=raw.getWritePointer(c,outputAt); }
        processor.process(in.data(), count, out.data(), end-outputAt);
        outputAt=end;
        if(progress) progress((double)(at+count)/padded.getNumSamples());
    }
    RenderResult result;
    const int frames=(int)std::llround(input.getNumSamples()*options.timeRatio);
    need(delay+frames<=raw.getNumSamples(), "Signalsmith did not flush enough output");
    result.audio.setSize(input.getNumChannels(),frames);
    for(int c=0;c<input.getNumChannels();++c)result.audio.copyFrom(c,0,raw,c,delay,frames);
    result.trimmedFrames=delay;result.generatedFrames=raw.getNumSamples();result.version="Signalsmith Stretch 1.3.2";
    return result;
}
#if AFM_PITCH_RUBBERBAND
RenderResult rubberband(const juce::AudioBuffer<float>& input, double rate, const RenderOptions& options, const Progress& progress) {
    using Processor = RubberBand::RubberBandStretcher;
    const auto varies = [](const std::vector<ControlPoint>& curve) {
        return !curve.empty() && std::any_of(curve.begin(), curve.end(), [&](const auto& point) {
            return std::abs(point.semitones - curve.front().semitones) > 1e-8;
        });
    };
    const bool dynamic = varies(options.pitchCurve) || varies(options.formantCurve);
    const int flags = (dynamic ? Processor::OptionProcessRealTime : Processor::OptionProcessOffline)
        | Processor::OptionEngineFiner | Processor::OptionChannelsTogether |
        Processor::OptionPitchHighQuality | Processor::OptionThreadingNever |
        (options.preserveFormants ? Processor::OptionFormantPreserved : Processor::OptionFormantShifted);
    const double pitch = std::pow(2., (options.semitones + controlAt(options.pitchCurve, 0)) / 12);
    const double formant = options.formantSemitones + controlAt(options.formantCurve, 0);
    Processor processor((size_t)std::llround(rate), (size_t)input.getNumChannels(), flags, options.timeRatio, pitch);
    processor.setMaxProcessSize(256);
    if (!dynamic) processor.setExpectedInputDuration((size_t)input.getNumSamples());
    if (formant != 0) processor.setFormantScale(std::pow(2., formant / 12) / (options.preserveFormants ? pitch : 1));
    const int padding = (int)processor.getPreferredStartPad(), delay = (int)processor.getStartDelay();
    std::vector<const float*> in((size_t)input.getNumChannels());
    if (!dynamic) {
        for (int at = 0; at < input.getNumSamples(); at += 4096) {
            const int count = std::min(4096, input.getNumSamples() - at);
            for (int c = 0; c < input.getNumChannels(); ++c) in[(size_t)c] = input.getReadPointer(c, at);
            processor.study(in.data(), (size_t)count, at + count == input.getNumSamples());
            if (progress) progress(.3 * (at + count) / input.getNumSamples());
        }
    }
    // R3 requires RealTime mode for curves. Its explicit start pad/delay are
    // removed here in the background cache, before publication to playback.
    const int tail = dynamic ? padding + (int)std::ceil(delay / options.timeRatio) + (int)(rate * .5) : 0;
    juce::AudioBuffer<float> padded(input.getNumChannels(), padding + input.getNumSamples() + tail);
    padded.clear();
    for (int c = 0; c < input.getNumChannels(); ++c) padded.copyFrom(c, padding, input, c, 0, input.getNumSamples());
    std::vector<std::vector<float>> output((size_t)input.getNumChannels());
    juce::AudioBuffer<float> retrieved(input.getNumChannels(), 16384);
    const auto drain = [&] {
        while (processor.available() > 0) {
            const int count = (int)processor.retrieve(retrieved.getArrayOfWritePointers(), (size_t)std::min(16384, processor.available()));
            need(count > 0, "Rubber Band returned no available output");
            for (int c = 0; c < input.getNumChannels(); ++c)
                output[(size_t)c].insert(output[(size_t)c].end(), retrieved.getReadPointer(c), retrieved.getReadPointer(c) + count);
        }
    };
    for (int at = 0; at < padded.getNumSamples(); at += 256) {
        const int count = std::min(256, padded.getNumSamples() - at);
        if (dynamic) {
            const double seconds = (at - padding) / rate;
            const double currentPitch = std::pow(2., (options.semitones + controlAt(options.pitchCurve, seconds)) / 12);
            processor.setPitchScale(currentPitch);
            processor.setFormantScale(std::pow(2., (options.formantSemitones + controlAt(options.formantCurve, seconds)) / 12)
                / (options.preserveFormants ? currentPitch : 1));
        }
        for (int c = 0; c < input.getNumChannels(); ++c) in[(size_t)c] = padded.getReadPointer(c, at);
        processor.process(in.data(), (size_t)count, at + count == padded.getNumSamples());
        drain();
        if (progress) progress((dynamic ? 0 : .3) + (dynamic ? 1 : .7) * (at + count) / padded.getNumSamples());
    }
    drain();
    RenderResult result;
    result.generatedFrames = (int)output.front().size();
    result.trimmedFrames = delay;
    const int frames = (int)std::llround(input.getNumSamples() * options.timeRatio);
    need(result.generatedFrames >= delay + frames, "Rubber Band output shorter than the requested duration");
    result.audio.setSize(input.getNumChannels(), frames);
    for (int c = 0; c < input.getNumChannels(); ++c) result.audio.copyFrom(c, 0, output[(size_t)c].data() + delay, frames);
    result.version = dynamic ? "Rubber Band 4.0.0 R3 dynamic/cache" : "Rubber Band 4.0.0 R3 offline/high-quality";
    return result;
}
#endif
}
RenderResult render(const juce::AudioBuffer<float>& input,double rate,const RenderOptions& options,const Progress& progress) {
    need(input.getNumSamples()>0&&input.getNumChannels()>0&&input.getNumChannels()<=8,"Pitch rendering needs 1..8 nonempty audio channels");
    need(std::isfinite(rate)&&rate>=8000&&rate<=192000,"Invalid pitch sample rate");
    need(std::isfinite(options.semitones)&&std::abs(options.semitones)<=24&&std::isfinite(options.formantSemitones)&&std::abs(options.formantSemitones)<=24,
         "Pitch/formant shift must be finite and within 24 semitones");
    need(std::isfinite(options.timeRatio)&&options.timeRatio>=.25&&options.timeRatio<=4,"Time ratio must be .25..4");
    for (const auto* curve : {&options.pitchCurve, &options.formantCurve}) {
        double previous = -std::numeric_limits<double>::infinity();
        for (const auto& point : *curve) {
            need(std::isfinite(point.seconds) && point.seconds > previous && std::isfinite(point.semitones), "Invalid pitch control curve");
            previous = point.seconds;
        }
    }
    for (int c = 0; c < input.getNumChannels(); ++c)
        for (int at = 0; at < input.getNumSamples(); ++at) need(std::isfinite(input.getSample(c, at)), "Pitch input has non-finite samples");
    const auto began=std::chrono::steady_clock::now();RenderResult result;
    if (options.engine == "psola" || options.engine == "hybrid") {
        const auto material = classify(input, rate, progress);
        const bool usePsola = options.engine == "psola" || material.monophonic;
        if (options.semitones == 0 && options.formantSemitones == 0 && options.timeRatio == 1
            && options.pitchCurve.empty() && options.formantCurve.empty()) {
            result.audio.makeCopyOf(input);
            result.generatedFrames = input.getNumSamples();
            result.version = "Original samples";
        } else if (usePsola) result = psola(input, rate, options, material, progress);
#if AFM_PITCH_RUBBERBAND
        else result = rubberband(input, rate, options, progress);
#else
        else throw std::runtime_error("Hybrid rendering requires Rubber Band R3");
#endif
        result.diagnostics = analysis::record({{"selectedEngine", usePsola ? "psola" : "rubberband"},
            {"monophonic", material.monophonic}, {"harmonicFraction", material.harmonicFraction},
            {"voicedFraction", material.voicedFraction},
            {"backendVersion", result.version}, {"trimmedFrames", result.trimmedFrames},
            {"warning", usePsola ? "" : juce::String::fromUTF8("复音素材，音质可能下降")}});
    }
    else if(options.engine=="signalsmith")result=signalsmith(input,rate,options,progress);
#if AFM_PITCH_RUBBERBAND
    else if(options.engine=="rubberband")result=rubberband(input,rate,options,progress);
#endif
    else throw std::runtime_error("Pitch engine is not available in this build");
    result.processingSeconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-began).count();
    for(int c=0;c<result.audio.getNumChannels();++c)for(int f=0;f<result.audio.getNumSamples();++f)
        need(std::isfinite(result.audio.getSample(c,f)),"Pitch engine produced non-finite audio");
    return result;
}
}
