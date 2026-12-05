#pragma once
// AI for Music multisample player ("afm_multisample"): plays SFZ and SF2 instruments.
//
// * SFZ: a practical opcode subset of SFZ v1/v2 + common ARIA extensions:
//   #define/#include, <control>/<global>/<master>/<group>/<region>/<curve>,
//   key/velocity ranges, round robin (seq_length/seq_position, lorand/hirand),
//   release triggers (trigger=release/release_key/first/legato, rt_decay), loops
//   (loop_mode, loop_start/loop_end or the WAV smpl chunk), per-region DAHDSR
//   amplitude envelopes, filters with their own envelope, keyswitches,
//   group/off_by choking, polyphony/note_polyphony, CC conditions (locc/hicc),
//   CC triggers (on_locc/on_hicc) and CC modulation (*_oncc, *_curvecc, set_cc),
//   SFZ v1 LFOs (amplfo/pitchlfo/fillfo: delay, fade, freq, depth) and pitch
//   envelope (pitcheg_*, pitcheg_depth).
//   Unknown opcodes are counted and reported, never fatal.
// * SF2: presets, instrument/preset zones with generator layering (sec. 9.4 of
//   the SoundFont 2.04 spec), loops, volume/modulation envelopes, filter,
//   exclusive classes, key-number scaling of hold/decay, modulation and vibrato
//   LFOs (to volume, pitch, filter) and modulation envelope to pitch.
// * Large sample files are streamed from disk: the head of each file stays in
//   memory, a background thread fills per-voice ring buffers ahead of playback.
//
// Every host control is an automatable parameter in physical units, so MCP
// tools can set them by value; the offline fixture renders the same engine.
#include "BuiltinDynamicsDSP.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <atomic>
#include <map>
#include <memory>
#include <string_view>

namespace afm::multisample {
using builtin::ParameterSpec;
inline constexpr auto typeName = "afm_multisample";
inline constexpr auto displayName = "多采样乐器";
inline constexpr int maxVoices = 256, extraVoices = 32;
inline constexpr int64_t defaultPreloadFrames = 32768;
inline constexpr int streamCapacity = 65536;  // ring buffer frames per streamed voice

enum Parameter {
    gain, polyphony, transpose, tune, bendRange, velocity, pan, width,
    ampMode, attack, hold, decay, sustain, release, attackScale, decayScale, releaseScale,
    filterMode, cutoff, resonance, keytrack, brightness, filterVelocity,
    pedal, releaseTriggers, releaseGain, roundRobin, startOffset, interpolation, parameterCount
};
using Settings = std::array<float, parameterCount>;
std::span<const ParameterSpec> parameterSpecs();
const Settings& defaultSettings();
int parameterIndex(std::string_view id);  // -1 when unknown

// ---------------- instrument model ----------------
enum class Trigger { attack, release, first, legato, releaseKey };
enum class LoopMode { unset, none, oneShot, continuous, sustain };
enum class OffMode { fast, normal, time };
enum class FilterType { none, lpf1, lpf2, lpf4, hpf1, hpf2, hpf4, bpf2, brf2 };
enum class CcTarget { amplitude, volume, pan, ampVeltrack, delay, attack, hold, decay, sustain, release, offset, pitch, cutoff, resonance };

struct Envelope {
    float delay = 0, start = 0, attack = 0, hold = 0, decay = 0, sustain = 100, release = 0;  // seconds, %
    bool linear = false;  // decay/release: false = 100 dB per stage time (SFZ, SF2 volume), true = full scale per stage time
};                        // (SF2 modulation envelope, sec. 8.1.2)
// Triangle LFO (SF2 sec. 8.1.2: starts at 0 rising), silent for `delay` s, depth fades in over `fade` s.
struct Lfo { float delay = 0, fade = 0, freq = 0, volume = 0, pitch = 0, cutoff = 0; };  // s, s, Hz, dB, cents, cents at peak
struct CcRange { int cc = 0; float low = 0, high = 1; };   // normalised 0..1, inclusive
struct CcMod { CcTarget target{}; int cc = 0; float amount = 0; int curve = 0; };

struct Region {
    int sample = -1;
    int loKey = 0, hiKey = 127, loVel = 1, hiVel = 127;
    int keycenter = 60;            // -1: from the sample (smpl chunk / SF2 header)
    float keytrack = 100;          // cents per key
    float tune = 0;                // cents
    int transpose = 0;             // semitones (pitch only)
    float bendUp = 200, bendDown = -200;  // cents at full bend (scaled by the host bend range / 2)
    float volume = 0, amplitude = 100, pan = 0, width = 100;  // dB, %, -100..100, %
    float ampVeltrack = 100;       // %
    std::vector<std::pair<int, float>> velocityCurve;  // amp_velcurve_N points (velocity, gain 0..1)
    Envelope amp, filterEnvelope, pitchEnvelope;
    float filterEnvelopeDepth = 0, pitchEnvelopeDepth = 0;  // cents at full envelope
    std::array<Lfo, 3> lfos{};     // SFZ amplfo, pitchlfo, fillfo; SF2 modulation LFO (0) and vibrato LFO (1)
    FilterType filter = FilterType::none;
    float cutoff = -1, resonance = 0, filterKeytrack = 0, filterVeltrack = 0;  // Hz, dB, cents/key, cents
    int filterKeycenter = 60;
    Trigger trigger = Trigger::attack;
    float rtDecay = 0;             // dB per second since note-on (release triggers)
    int64_t offset = 0, end = -1;  // frames; end inclusive, -1 = sample end
    LoopMode loopMode = LoopMode::unset;
    int64_t loopStart = -1, loopEnd = -1;  // inclusive; -1 = from the sample
    float delay = 0;               // seconds before the voice starts
    int seqLength = 1, seqPosition = 1;
    float loRand = 0, hiRand = 1;
    int64_t group = 0, offBy = 0;
    bool hasOffBy = false;
    OffMode offMode = OffMode::fast;
    float offTime = .006f;
    int polyphony = -1, notePolyphony = -1;
    std::vector<CcRange> conditions, ccTriggers;
    int swLast = -1;
    int fixedVelocity = -1;        // SF2 "velocity" generator
    float keyToHold = 0, keyToDecay = 0;  // SF2 timecents per key relative to key 60
    std::vector<CcMod> modulations;
};

struct SampleData {
    juce::String path;             // source file (streaming); empty for embedded SF2 data
    double rate = 48000;
    int channels = 1;
    int64_t frames = 0;
    int64_t resident = 0;          // frames held in memory; < frames when the rest is streamed
    std::vector<float> data[2];
    int64_t loopStart = -1, loopEnd = -1;  // from the file (inclusive), -1 when none
    int rootKey = -1;              // from the file, -1 when none
    float pitchCorrection = 0;     // cents (SF2)
    bool streamed() const noexcept { return resident < frames; }
};

struct Preset { juce::String name; int bank = 0, program = 0; };
struct Curve { std::array<float, 128> values{}; };

struct Instrument {
    juce::String name, format, path;
    std::vector<Region> regions;
    std::vector<std::unique_ptr<SampleData>> samples;
    std::array<float, 128> initialCc = [] { std::array<float, 128> v{}; v[7] = 100.0f / 127; v[10] = .5f; return v; }();
                                           // normalised; set_cc / set_hdcc (CC7 = 100, CC10 = 64 by default)
    int noteOffset = 0;                    // note_offset / octave_offset, applied to incoming notes
    std::map<int, juce::String> ccLabels;
    std::map<int, Curve> curves;
    int keyswitchLow = -1, keyswitchHigh = -1, keyswitchDefault = -1;
    std::map<int, juce::String> keyswitchLabels;
    std::vector<Preset> presets;           // SF2
    int preset = 0;
    juce::StringArray problems;            // missing samples, unreadable files, skipped zones
    std::map<juce::String, int> unsupported;  // opcode/generator -> occurrences
    int64_t residentBytes = 0;
    int streamedSamples = 0, missingSamples = 0;
};
struct LoadOptions { int preset = 0; int64_t preloadFrames = defaultPreloadFrames; bool stream = true; int threads = 4; };
// Throws std::runtime_error for unreadable/invalid files. progress (0..1) and cancel are optional.
std::shared_ptr<Instrument> loadInstrument(const juce::File&, const LoadOptions& = {},
                                           const std::atomic<bool>* cancel = nullptr, std::atomic<float>* progress = nullptr);
std::vector<Preset> soundFontPresets(const juce::File&);
int noteNumber(const juce::String& text);  // "c4" = 60, "c#4", "db4", "60"; -1 when invalid
float curveValue(const Instrument&, int curve, float x) noexcept;  // SFZ curves 0..6 built in

// ---------------- engine ----------------
class StreamPool;
class MultisampleEngine {
public:
    MultisampleEngine();
    ~MultisampleEngine();
    void prepare(double sampleRate, int maximumBlock);
    // Swaps the instrument (message thread). Voices stop; returns once no stream still reads the old one.
    std::shared_ptr<const Instrument> setInstrument(std::shared_ptr<const Instrument>);
    const Instrument* instrument() const noexcept { return current.get(); }
    void setOffline(bool waitForDisk) noexcept { offline = waitForDisk; }
    void reset() noexcept;                 // silence immediately
    void noteOn(int note, float velocity, const Settings&) noexcept;
    void noteOff(int note, const Settings&) noexcept;
    void controller(int number, float value, const Settings&) noexcept;  // value 0..1; CC64 = sustain pedal
    void pitchBend(float value) noexcept { bend = juce::jlimit(-1.0f, 1.0f, value); }
    void allNotesOff() noexcept;           // release every voice
    // Replaces the output of the given range. Takes the engine lock without waiting; renders silence if busy.
    void render(float* left, float* right, int frames, const Settings&) noexcept;

    int activeVoices() const noexcept;
    float peak() const noexcept { return telemetryPeak; }
    int64_t underruns() const noexcept { return underrunCount.load(std::memory_order_relaxed); }
    int keyswitch() const noexcept { return currentSwitch; }
    // Per key: bit 0 held, bit 1 sounding.
    std::array<uint8_t, 128> keyStates() const noexcept;
    float ccValue(int number) const noexcept { return juce::isPositiveAndBelow(number, 128) ? cc[(size_t)number] : 0; }
private:
    struct Voice;
    void startRegions(int note, int velocity, Trigger, const Settings&) noexcept;
    void startVoice(const Region&, int note, int velocity, bool releaseTrigger, float randomValue, const Settings&) noexcept;
    void stopVoice(Voice&, OffMode, float time) noexcept;
    void releaseVoice(Voice&, const Settings&) noexcept;
    void releaseKey(int note, const Settings&) noexcept;
    void configureVoice(Voice&, const Settings&) noexcept;
    void renderVoice(Voice&, float* left, float* right, int frames, const Settings&) noexcept;
    float modulation(const Region&, CcTarget) const noexcept;

    std::shared_ptr<const Instrument> current;
    std::unique_ptr<StreamPool> streams;
    std::vector<Voice> voices;
    std::vector<int> sequence;             // round-robin counters per region
    juce::SpinLock lock;
    double rate = 48000;
    uint64_t now = 0, serial = 0;
    std::array<float, 128> cc{};
    std::array<bool, 128> held{}, pendingRelease{};
    std::array<uint8_t, 128> keyVelocity{};
    std::array<uint64_t, 128> keyOnTime{};
    std::array<int16_t, 128> noteKey{};  // incoming MIDI note -> mapped key (transpose may change while held)
    float bend = 0;
    int currentSwitch = -1, heldCount = 0;
    bool pedalDown = false, offline = false;
    uint32_t random = 0x9e3779b9u;
    float telemetryPeak = 0;
    std::atomic<int64_t> underrunCount{0};
};

// Factory sounds: playing styles applied on top of whatever instrument is loaded.
struct FactorySound { const char* name; const char* category; Settings values; };
const std::vector<FactorySound>& factorySounds();
const std::vector<std::string>& factorySoundProblems();
}
