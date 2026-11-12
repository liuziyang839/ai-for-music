#include "PitchTypes.h"
#include <numeric>

namespace afm::pitch {
namespace {
constexpr double pi = juce::MathConstants<double>::pi;

std::vector<float> monoSignal(const juce::AudioBuffer<float>& input) {
    std::vector<float> mono((size_t)input.getNumSamples());
    std::vector<double> channelEnergy((size_t)input.getNumChannels());
    double mixedEnergy = 0;
    for (int at = 0; at < input.getNumSamples(); ++at) {
        for (int c = 0; c < input.getNumChannels(); ++c) {
            const double value = input.getSample(c, at);
            channelEnergy[(size_t)c] += value * value;
            mono[(size_t)at] += (float)(value / input.getNumChannels());
        }
        mixedEnergy += mono[(size_t)at] * mono[(size_t)at];
    }
    const int strongest = (int)(std::max_element(channelEnergy.begin(), channelEnergy.end()) - channelEnergy.begin());
    if (mixedEnergy < channelEnergy[(size_t)strongest] * .1)
        std::copy_n(input.getReadPointer(strongest), input.getNumSamples(), mono.begin());
    return mono;
}

float sample(const float* input, int count, double position) {
    const int at = (int)std::floor(position);
    const double fraction = position - at;
    const auto value = [&](int index) { return input[std::clamp(index, 0, count - 1)]; };
    const double a = value(at - 1), b = value(at), c = value(at + 1), d = value(at + 2);
    return (float)(b + .5 * fraction * (c - a + fraction *
        (2 * a - 5 * b + 4 * c - d + fraction * (3 * (b - c) + d - a))));
}

double frequency(const std::vector<analysis::PitchFrame>& frames, double seconds) {
    const double index = std::clamp(seconds / (220. / 22050), 0., (double)frames.size() - 1);
    const size_t first = (size_t)index, second = std::min(first + 1, frames.size() - 1);
    if (frames[first].note < 0 && frames[second].note < 0) return 120;
    if (frames[first].note < 0) return 440 * std::pow(2., (frames[second].midi - 69) / 12);
    if (frames[second].note < 0) return 440 * std::pow(2., (frames[first].midi - 69) / 12);
    const double midi = frames[first].midi + (frames[second].midi - frames[first].midi) * (index - first);
    return 440 * std::pow(2., (midi - 69) / 12);
}

bool voiced(const std::vector<analysis::PitchFrame>& frames, double seconds) {
    const auto at = (size_t)std::clamp((int)std::llround(seconds / (220. / 22050)), 0, (int)frames.size() - 1);
    return frames[at].note >= 0 && frames[at].probability > .15;
}

double peak(const std::vector<float>& mono, double centre, double radius, double polarity) {
    const int first = std::max(1, (int)std::floor(centre - radius));
    const int last = std::min((int)mono.size() - 2, (int)std::ceil(centre + radius));
    int best = std::clamp((int)centre, first, std::max(first, last));
    for (int at = first; at <= last; ++at)
        if (mono[(size_t)at] * polarity > mono[(size_t)best] * polarity) best = at;
    const double a = mono[(size_t)best - 1], b = mono[(size_t)best], c = mono[(size_t)best + 1];
    const double denominator = a - 2 * b + c;
    return best + (std::abs(denominator) > 1e-12 ? std::clamp(.5 * (a - c) / denominator, -.5, .5) : 0);
}

std::vector<double> pitchMarks(const std::vector<float>& mono, double rate, const Material& material) {
    std::vector<double> marks;
    bool inVoiced = false;
    double at = 1, polarity = 1;
    while (at + 2 < mono.size()) {
        if (!voiced(material.frames, at / rate)) {
            inVoiced = false;
            at += rate * .002;
            continue;
        }
        const double period = rate / frequency(material.frames, at / rate);
        if (!inVoiced) {
            int maximum = (int)at;
            for (int j = (int)at; j < std::min((int)mono.size() - 1, (int)(at + period)); ++j)
                if (std::abs(mono[(size_t)j]) > std::abs(mono[(size_t)maximum])) maximum = j;
            polarity = mono[(size_t)maximum] >= 0 ? 1 : -1;
            at = peak(mono, maximum, 1, polarity);
            inVoiced = true;
        } else {
            at = peak(mono, at, period * .18, polarity);
        }
        if (at + 2 >= mono.size()) break;
        marks.push_back(at);
        at += period;
    }
    return marks;
}
}

analysis::Audio trackingAudio(const juce::AudioBuffer<float>& input, double rate) {
    analysis::Audio audio;
    const auto mono = monoSignal(input);
    audio.samples.resize((size_t)std::llround(input.getNumSamples() * audio.rate / rate));
    // Analysis-only windowed-sinc downsampling, matching the existing pYIN path.
    const double ratio = rate / audio.rate, cutoff = std::min(1., 1. / ratio) * .94;
    constexpr int radius = 24;
    for (size_t at = 0; at < audio.samples.size(); ++at) {
        const double position = at * ratio;
        const int centre = (int)position;
        double sum = 0, weight = 0;
        for (int j = std::max(0, centre - radius + 1); j <= std::min(input.getNumSamples() - 1, centre + radius); ++j) {
            const double delta = position - j, z = pi * delta * cutoff;
            const double w = (std::abs(z) < 1e-10 ? 1 : std::sin(z) / z) * (.5 + .5 * std::cos(pi * delta / radius)) * cutoff;
            sum += mono[(size_t)j] * w;
            weight += w;
        }
        audio.samples[at] = (float)(sum / std::max(1e-12, weight));
    }
    return audio;
}

Material classify(const juce::AudioBuffer<float>& input, double rate, const Progress& progress) {
    const auto audio = trackingAudio(input, rate);
    Material material;
    material.frames = analysis::trackPitch(audio, [&](double value, const juce::String&) { if (progress) progress(value * .25); });
    // pYIN's 92-ms window attenuates a fast vibrato. Use its voiced path and
    // period to find waveform epochs, then refine the continuous F0 over two
    // cycles. The discrete pYIN note path remains the segmentation authority.
    const auto marks = pitchMarks(monoSignal(input), rate, material);
    std::vector<ControlPoint> refined;
    for (size_t i = 1; i + 1 < marks.size(); ++i) {
        const double seconds = (marks[i - 1] + marks[i + 1]) / (2 * rate);
        const double period = (marks[i + 1] - marks[i - 1]) / 2;
        if (std::abs(period * frequency(material.frames, seconds) / rate - 1) < .12)
            refined.push_back({seconds, 69 + 12 * std::log2(rate / period / 440)});
    }
    for (auto& frame : material.frames) {
        const double midi = controlAt(refined, frame.seconds);
        if (frame.note >= 0 && !refined.empty() && std::abs(midi - frame.midi) < .5) frame.midi = midi;
    }
    juce::dsp::FFT fft(12);
    std::vector<float> data(8192);
    double harmonics = 0, total = 0;
    int active = 0, periodic = 0;
    for (size_t f = 0; f < material.frames.size(); f += 3) {
        const auto& frame = material.frames[f];
        if (frame.rms < .0003) continue;
        ++active;
        if (frame.note < 0 || frame.probability <= .15) continue;
        ++periodic;
        std::fill(data.begin(), data.end(), 0);
        const int first = (int)(frame.seconds * audio.rate) - 2048;
        for (int j = 0; j < 4096; ++j) {
            const int at = first + j;
            if (at >= 0 && at < (int)audio.samples.size())
                data[(size_t)j] = audio.samples[(size_t)at] * (float)(.5 - .5 * std::cos(2 * pi * j / 4096));
        }
        fft.performFrequencyOnlyForwardTransform(data.data());
        const double fundamental = 440 * std::pow(2., (frame.midi - 69) / 12);
        for (int bin = 4; bin < 1800; ++bin) {
            const double hz = bin * audio.rate / 4096;
            const double power = data[(size_t)bin] * data[(size_t)bin];
            total += power;
            const double harmonic = std::round(hz / fundamental);
            if (harmonic >= 1 && std::abs(hz - harmonic * fundamental) < std::max(12., fundamental * .10)) harmonics += power;
        }
    }
    material.voicedFraction = (double)periodic / std::max(1, active);
    material.harmonicFraction = harmonics / std::max(1e-20, total);
    material.monophonic = material.voicedFraction >= .65 && material.harmonicFraction >= .85;
    return material;
}

RenderResult psola(const juce::AudioBuffer<float>& input, double rate, const RenderOptions& options,
                   const Material& material, const Progress& progress) {
    const auto mono = monoSignal(input);
    const auto marks = pitchMarks(mono, rate, material);
    const int count = (int)std::llround(input.getNumSamples() * options.timeRatio);
    RenderResult result;
    result.audio.setSize(input.getNumChannels(), count);
    result.audio.clear();
    std::vector<double> weights((size_t)count), wet((size_t)count);
    size_t closest = 0;
    double synthesis = marks.empty() ? count : marks.front() * options.timeRatio;
    while (synthesis < count && !marks.empty()) {
        const double source = synthesis / options.timeRatio;
        const double pitchFactor = std::pow(2., (options.semitones + controlAt(options.pitchCurve, source / rate)) / 12);
        const double formantFactor = std::pow(2., (options.formantSemitones + controlAt(options.formantCurve, source / rate)) / 12)
            * (options.preserveFormants ? 1 : pitchFactor);
        while (closest + 1 < marks.size() && std::abs(marks[closest + 1] - source) < std::abs(marks[closest] - source)) ++closest;
        const double mark = marks[closest];
        const double guidedPeriod = rate / frequency(material.frames, source / rate);
        // The measured epochs refine pYIN's period estimate without quantising
        // synthesis marks to integer samples. Gaps across consonants are excluded.
        const size_t left = closest > 0 ? closest - 1 : 0, right = std::min(closest + 1, marks.size() - 1);
        const double measuredPeriod = right > left ? (marks[right] - marks[left]) / (right - left) : guidedPeriod;
        const double period = std::abs(measuredPeriod / guidedPeriod - 1) < .12 ? measuredPeriod : guidedPeriod;
        if (std::abs(mark - source) < guidedPeriod * 1.5 && voiced(material.frames, source / rate)) {
            const double radius = guidedPeriod / formantFactor;
            const int first = std::max(0, (int)std::ceil(synthesis - radius));
            const int last = std::min(count - 1, (int)std::floor(synthesis + radius));
            for (int at = first; at <= last; ++at) {
                const double delta = at - synthesis;
                const double weight = .5 + .5 * std::cos(pi * delta / radius);
                const double sourceAt = mark + delta * formantFactor;
                if (sourceAt < 0 || sourceAt >= input.getNumSamples() - 1) continue;
                weights[(size_t)at] += weight;
                for (int c = 0; c < input.getNumChannels(); ++c)
                    result.audio.addSample(c, at, (float)(weight * sample(input.getReadPointer(c), input.getNumSamples(), sourceAt)));
            }
        }
        synthesis += period / pitchFactor;
    }
    // Smooth the voiced mask over 10 ms in both directions. Unvoiced interiors
    // are copied exactly when duration is unchanged, including consonants.
    const double step = 1 / std::max(1., rate * .01);
    double blend = 0;
    for (int at = 0; at < count; ++at) {
        const bool active = weights[(size_t)at] > .05 && voiced(material.frames, at / options.timeRatio / rate);
        blend = std::clamp(blend + (active ? step : -step), 0., 1.);
        wet[(size_t)at] = blend;
    }
    blend = 0;
    for (int at = count - 1; at >= 0; --at) {
        const bool active = weights[(size_t)at] > .05 && voiced(material.frames, at / options.timeRatio / rate);
        blend = std::clamp(blend + (active ? step : -step), 0., 1.);
        const double mix = std::min(blend, wet[(size_t)at]);
        for (int c = 0; c < input.getNumChannels(); ++c) {
            const float dry = options.timeRatio == 1 ? input.getSample(c, at) : sample(input.getReadPointer(c), input.getNumSamples(), at / options.timeRatio);
            const double processed = weights[(size_t)at] > .05 ? result.audio.getSample(c, at) / weights[(size_t)at] : dry;
            result.audio.setSample(c, at, (float)(dry + mix * (processed - dry)));
        }
    }
    result.generatedFrames = count;
    result.version = "AFM TD-PSOLA 1 / pYIN epochs";
    if (progress) progress(1);
    return result;
}
}
