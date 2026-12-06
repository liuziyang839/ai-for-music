#include "SamplerDSP.h"
#include <algorithm>
#include <numeric>

namespace afm::builtin {
namespace {
constexpr ParameterSpec globals[]{
    {"polyphony", "复音数", 1, 64, 16, 1},
    {"mono", "单音", 0, 1, 0, 1, "", "复音|单音"},
    {"glide", "滑音", 0, 2000, 0, 0, "ms"},
};
constexpr ParameterSpec parameters[]{
    {"mode", "模式", 0, 2, 0, 1, "", "经典|单次触发|切片"},
    {"root", "根音", 0, 127, 60, 1},
    {"keyTrack", "键盘跟踪", 0, 1, 1, 1, "", "关闭|开启"},
    {"tune", "音高", -48, 48, 0, 0, "st"},
    {"start", "起点", 0, 30, 0, 0, "s"},
    {"end", "终点", 0, 30, 30, 0, "s"},
    {"loop", "循环", 0, 1, 0, 1, "", "关闭|开启"},
    {"loopStart", "循环起点", 0, 30, 0, 0, "s"},
    {"loopEnd", "循环终点", 0, 30, 30, 0, "s"},
    {"crossfade", "循环交叉淡化", 0, 1000, 5, 0, "ms"},
    {"attack", "音量启动", 0, 5000, 0, 0, "ms"},
    {"decay", "音量衰减", 0, 5000, 0, 0, "ms"},
    {"sustain", "音量持续", 0, 1, 1},
    {"release", "音量释放", 0, 10000, 50, 0, "ms"},
    {"filter", "滤波器", 0, 3, 0, 1, "", "关闭|低通|高通|带通"},
    {"cutoff", "截止频率", 20, 20000, 12000, 0, "Hz"},
    {"resonance", "谐振", .1f, 10, .70710678f},
    {"filterAttack", "滤波启动", 0, 5000, 0, 0, "ms"},
    {"filterDecay", "滤波衰减", 0, 5000, 300, 0, "ms"},
    {"filterSustain", "滤波持续", 0, 1, 0},
    {"filterRelease", "滤波释放", 0, 10000, 50, 0, "ms"},
    {"filterAmount", "滤波包络深度", -8, 8, 0, 0, "oct"},
    {"velocity", "力度灵敏度", 0, 1, 1},
    {"gain", "音量", -60, 12, 0, 0, "dB"},
    {"pan", "声像", -1, 1, 0},
    {"choke", "静音组", 0, 16, 0, 1},
    {"muted", "静音", 0, 1, 0, 1, "", "关闭|开启"},
    {"reverse", "反向", 0, 1, 0, 1, "", "关闭|开启"},
    {"filterVelocity", "力度→截止", 0, 8, 0, 0, "oct"},
    {"output", "输出总线", 0, 31, 0, 1},
};
juce::ADSR::Parameters envelope(const SamplerValues& values, int first) noexcept {
    return {values[(size_t)first] * .001f, values[(size_t)first + 1] * .001f,
        values[(size_t)first + 2], values[(size_t)first + 3] * .001f};
}
float interpolate(const float* samples, int frames, double position) noexcept {
    position = juce::jlimit(0.0, (double)frames - 1, position);
    const auto first = (int)position, next = std::min(first + 1, frames - 1);
    return samples[first] + (float)(position - first) * (samples[next] - samples[first]);
}
}
std::span<const ParameterSpec> samplerGlobalSpecs() { return globals; }
std::span<const ParameterSpec> samplerPadSpecs(bool drums) { return {parameters, std::size(parameters) - (drums ? 0 : 1)}; }
SamplerValues samplerDefaults(bool drums) {
    SamplerValues result{};
    for (size_t i = 0; i < std::size(parameters); ++i) result[i] = parameters[i].initial;
    if (drums) { result[sampleMode] = 1; result[sampleKeyTrack] = 0; result[sampleDecay] = 300; result[sampleSustain] = 0; }
    return result;
}
std::span<const ParameterSpec> samplerParameterSpecs(bool drums) {
    struct Metadata {
        std::vector<std::string> ids, names;
        std::vector<ParameterSpec> specs;
        explicit Metadata(bool percussion) {
            const auto pad = samplerPadSpecs(percussion);
            const auto count = std::size(globals) + samplerPads * pad.size();
            ids.reserve(count); names.reserve(count); specs.reserve(count);
            for (const auto& spec : globals) specs.push_back(spec);
            const auto defaults = samplerDefaults(percussion);
            for (int slot = 0; slot < samplerPads; ++slot) for (size_t index = 0; index < pad.size(); ++index) {
                ids.push_back("p" + std::to_string(slot + 1) + "." + pad[index].id);
                names.push_back("第 " + std::to_string(slot + 1) + " 垫 " + pad[index].name);
                auto spec = pad[index];
                spec.id = ids.back().c_str(); spec.name = names.back().c_str(); spec.initial = defaults[index];
                specs.push_back(spec);
            }
        }
    };
    static const Metadata sampler(false), machine(true);
    return drums ? std::span<const ParameterSpec>(machine.specs) : std::span<const ParameterSpec>(sampler.specs);
}
DetectedRoot detectSampleRoot(const juce::AudioBuffer<float>& audio, double rate) {
    const int size = std::min(8192, audio.getNumSamples());
    const int minimum = std::max(2, (int)(rate / 4000)), maximum = std::min(size / 2, (int)(rate / 30));
    if (maximum <= minimum + 2) return {};
    std::vector<double> signal((size_t)size), correlation((size_t)maximum + 2);
    for (int i = 0; i < size; ++i)
        for (int channel = 0; channel < audio.getNumChannels(); ++channel)
            signal[(size_t)i] += audio.getSample(channel, i) / audio.getNumChannels();
    const auto mean = std::accumulate(signal.begin(), signal.end(), 0.0) / size;
    for (auto& value : signal) value -= mean;
    for (int lag = minimum; lag <= maximum + 1; ++lag) {
        double cross = 0, a = 0, b = 0;
        for (int i = 0; i < size - lag; ++i) {
            const auto x = signal[(size_t)i], y = signal[(size_t)(i + lag)];
            cross += x * y; a += x * x; b += y * y;
        }
        correlation[(size_t)lag] = a * b > 1.e-20 ? cross / std::sqrt(a * b) : 0;
    }
    double best = 0;
    for (int lag = minimum + 1; lag < maximum; ++lag)
        if (correlation[(size_t)lag] > correlation[(size_t)lag - 1] && correlation[(size_t)lag] >= correlation[(size_t)lag + 1])
            best = std::max(best, correlation[(size_t)lag]);
    if (best < .5) return {};
    for (int lag = minimum + 1; lag < maximum; ++lag) {
        const auto a = correlation[(size_t)lag - 1], b = correlation[(size_t)lag], c = correlation[(size_t)lag + 1];
        if (b <= a || b < c || b < best * .98) continue;
        const auto delta = juce::jlimit(-.5, .5, .5 * (a - c) / (a - 2 * b + c));
        const auto frequency = rate / (lag + delta);
        return {juce::jlimit(0, 127, (int)std::lround(69 + 12 * std::log2(frequency / 440))), frequency, b};
    }
    return {};
}
void SamplerEngine::prepare(double sampleRate) {
    rate = sampleRate;
    for (auto& voice : voices) {
        voice.amplitude.setSampleRate(rate); voice.filterEnvelope.setSampleRate(rate);
        voice.filter.prepare({rate, 128, 2});
    }
    reset();
}
void SamplerEngine::reset() noexcept {
    for (auto& voice : voices) { voice.active = false; voice.amplitude.reset(); voice.filterEnvelope.reset(); voice.filter.reset(); }
}
int SamplerEngine::activeVoices() const noexcept {
    return (int)std::count_if(voices.begin(), voices.end(), [](const auto& voice) { return voice.active; });
}
void SamplerEngine::configure(Voice& voice, const SamplerValues& values) noexcept {
    if (voice.configured && voice.previous == values) return;
    voice.amplitude.setParameters(envelope(values, sampleAttack));
    voice.filterEnvelope.setParameters(envelope(values, sampleFilterAttack));
    const auto mode = juce::roundToInt(values[sampleFilter]);
    voice.filter.setType(mode == 2 ? juce::dsp::StateVariableTPTFilterType::highpass
        : mode == 3 ? juce::dsp::StateVariableTPTFilterType::bandpass : juce::dsp::StateVariableTPTFilterType::lowpass);
    voice.filter.setResonance(values[sampleResonance]);
    voice.filterTick = 0;
    voice.previous = values; voice.configured = true;
}
void SamplerEngine::noteOn(int slot, SampleView source, int note, int channel, float velocity,
                            const SamplerControls& controls, const SamplerGlobals& global, int sourceNote) noexcept {
    const auto& values = controls[(size_t)slot];
    if (!source.left || source.frames < 1 || values[sampleMuted] >= .5f || velocity <= 0) return;
    Voice* free = nullptr;
    Voice* oldest = nullptr;
    Voice* legato = nullptr;
    int active = 0;
    const int group = juce::roundToInt(values[sampleChoke]);
    for (auto& voice : voices) {
        if (!voice.active) { if (!free) free = &voice; continue; }
        ++active;
        if (!oldest || voice.age < oldest->age) oldest = &voice;
        if (global[samplerMono] >= .5f && voice.slot == slot && voice.keyDown && values[sampleMode] < .5f)
            if (!legato || voice.age > legato->age) legato = &voice;
        if (global[samplerMono] >= .5f || (group > 0 && juce::roundToInt(controls[(size_t)voice.slot][sampleChoke]) == group))
            voice.chokeRemaining = 32;
    }
    if (legato) {
        legato->note = sourceNote < 0 ? note : sourceNote; legato->channel = channel; legato->chokeRemaining = -1;
        legato->glideRemaining = std::max(0, (int)std::lround(rate * global[samplerGlide] * .001));
        legato->glideStep = legato->glideRemaining ? (note - legato->pitch) / legato->glideRemaining : 0;
        if (!legato->glideRemaining) legato->pitch = note;
        return;
    }
    const auto limit = global[samplerMono] >= .5f ? 1 : juce::roundToInt(global[samplerPolyphony]);
    auto* selected = active >= limit ? oldest : free ? free : oldest;
    if (!selected) return;
    auto& voice = *selected;
    voice.source = source; voice.slot = slot; voice.note = sourceNote < 0 ? note : sourceNote; voice.pitch = note; voice.channel = channel;
    voice.velocity = velocity; voice.glideRemaining = 0; voice.chokeRemaining = -1;
    voice.frame = juce::jlimit(0, source.frames - 1, (int)std::lround(values[sampleStart] * source.rate));
    voice.age = ++serial; voice.configured = false; voice.active = true; voice.keyDown = true;
    voice.filter.reset(); voice.amplitude.reset(); voice.filterEnvelope.reset();
    configure(voice, values);
    voice.amplitude.noteOn(); voice.filterEnvelope.noteOn();
}
void SamplerEngine::noteOff(int note, int channel, const SamplerControls& controls) noexcept {
    for (auto& voice : voices) if (voice.active && voice.note == note && voice.channel == channel
        && controls[(size_t)voice.slot][sampleMode] < .5f) {
        voice.amplitude.noteOff(); voice.filterEnvelope.noteOff();
        voice.keyDown = false;
    }
}
void SamplerEngine::allNotesOff(int channel) noexcept {
    for (auto& voice : voices) if (voice.active && (channel == 0 || voice.channel == channel)) voice.chokeRemaining = 32;
}
void SamplerEngine::render(juce::AudioBuffer<float>& audio, int first, int count,
                            const SamplerControls& controls, const SamplerGlobals&) noexcept {
    for (auto& voice : voices) if (voice.active) {
        const auto& values = controls[(size_t)voice.slot];
        configure(voice, values);
        const auto& source = voice.source;
        const int end = juce::jlimit(1, source.frames, (int)std::lround(values[sampleEnd] * source.rate));
        const int trimStart = juce::jlimit(0, end - 1, (int)std::lround(values[sampleStart] * source.rate));
        voice.frame = std::max(voice.frame, (double)trimStart);
        int start = juce::jlimit(trimStart, end - 1, (int)std::lround(values[sampleLoopStart] * source.rate));
        int stop = juce::jlimit(start + 1, end, (int)std::lround(values[sampleLoopEnd] * source.rate));
        // Reverse: play the start..end range backwards. Playback runs in a mirrored time line; every read is mirrored
        // back (index M - frame), and the loop is mirrored too so it still loops the region the markers show.
        const bool reversed = values[sampleReverse] >= .5f;
        const double mirror = trimStart + end - 1;
        if (reversed) { const int loopStart = start; start = juce::jlimit(trimStart, end - 1, (int)(mirror - stop)); stop = juce::jlimit(start + 1, end, (int)(mirror - loopStart)); }
        const auto at = [&](double frame) { return reversed ? std::max(0.0, mirror - frame) : frame; };
        const auto softer = std::exp2(-values[sampleFilterVelocity] * (1 - voice.velocity));   // velocity -> cutoff
        const bool looping = values[sampleLoop] >= .5f && values[sampleMode] < .5f;
        const auto crossfade = std::min((stop - start) / 2, (int)std::lround(values[sampleCrossfade] * source.rate * .001));
        const auto gain = juce::Decibels::decibelsToGain(values[sampleGain]) * (1 - values[sampleVelocity] * (1 - voice.velocity));
        const auto leftGain = gain * std::sqrt(std::min(1.0f, 1 - values[samplePan]));
        const auto rightGain = gain * std::sqrt(std::min(1.0f, 1 + values[samplePan]));
        const int bus = juce::jlimit(0, std::max(0, audio.getNumChannels() / 2 - 1), juce::roundToInt(values[sampleOutput]));
        const int left = bus * 2, right = std::min(left + 1, audio.getNumChannels() - 1);
        for (int i = first; i < first + count; ++i) {
            if (!voice.amplitude.isActive() || voice.chokeRemaining == 0 || values[sampleMuted] >= .5f) { voice.active = false; break; }
            if (looping && voice.frame >= stop)
                voice.frame = start + crossfade + std::fmod(voice.frame - stop, (double)(stop - start - crossfade));
            if (voice.frame >= end) { voice.active = false; break; }
            auto a = interpolate(source.left, end, at(voice.frame));
            auto b = interpolate(source.right ? source.right : source.left, end, at(voice.frame));
            if (looping && crossfade > 0 && voice.frame >= stop - crossfade) {
                const auto distance = voice.frame - (stop - crossfade);
                const auto weight = (float)(distance / crossfade);
                a += weight * (interpolate(source.left, source.frames, at(start + distance)) - a);
                b += weight * (interpolate(source.right ? source.right : source.left, source.frames, at(start + distance)) - b);
            }
            const auto filterEnvelope = voice.filterEnvelope.getNextSample();
            voice.filterLevel = filterEnvelope;
            if (values[sampleFilter] >= .5f) {
                if (voice.filterTick++ % 8 == 0) {
                    const auto cutoff = values[sampleCutoff] * std::exp2(filterEnvelope * values[sampleFilterAmount]) * (float)softer;
                    voice.filter.setCutoffFrequency(juce::jlimit(10.0f, (float)(rate * .45), cutoff));
                }
                a = voice.filter.processSample(0, a); b = voice.filter.processSample(1, b);
            }
            auto amplitude = voice.amplitude.getNextSample();
            voice.amplitudeLevel = amplitude;
            if (voice.chokeRemaining > 0) amplitude *= voice.chokeRemaining-- / 32.0f;
            if (left == right) audio.addSample(left, i, amplitude * (a * leftGain + b * rightGain) * .5f);
            else { audio.addSample(left, i, amplitude * a * leftGain); audio.addSample(right, i, amplitude * b * rightGain); }
            if (voice.glideRemaining > 0) { voice.pitch += voice.glideStep; --voice.glideRemaining; }
            const auto semitones = values[sampleTune] + (values[sampleKeyTrack] >= .5f ? voice.pitch - values[sampleRoot] : 0);
            voice.frame += source.rate / rate * std::exp2(semitones / 12);
        }
        voice.readFrame = at(voice.frame);
    }
}
std::array<float, 2> SamplerEngine::envelopeLevels(int slot) const noexcept {
    const Voice* latest = nullptr;
    for (const auto& voice : voices)
        if (voice.active && voice.slot == slot && (!latest || voice.age > latest->age)) latest = &voice;
    return latest ? std::array<float, 2>{latest->amplitudeLevel, latest->filterLevel} : std::array<float, 2>{};
}
std::vector<std::pair<int, float>> SamplerEngine::playheads(int limit) const {
    std::vector<const Voice*> sounding;
    for (const auto& voice : voices) if (voice.active && voice.source.frames > 0) sounding.push_back(&voice);
    std::sort(sounding.begin(), sounding.end(), [](const Voice* a, const Voice* b) { return a->age > b->age; });
    std::vector<std::pair<int, float>> result;
    for (const auto* voice : sounding) {
        if ((int)result.size() >= limit) break;
        result.emplace_back(voice->slot, (float)juce::jlimit(0.0, 1.0, voice->readFrame / voice->source.frames));
    }
    return result;
}
std::vector<std::pair<int, float>> SamplerEngine::sounding() const {
    std::vector<std::pair<int, float>> result;
    for (const auto& voice : voices) {
        if (!voice.active) continue;
        auto found = std::find_if(result.begin(), result.end(), [&](const auto& p) { return p.first == voice.note; });
        if (found == result.end()) result.emplace_back(voice.note, voice.amplitudeLevel);
        else found->second = std::max(found->second, voice.amplitudeLevel);
    }
    std::sort(result.begin(), result.end());
    return result;
}
}
