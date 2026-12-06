#pragma once
// AI for Music drum synthesiser ("afm_drumsynth"): eight analogue-style drum voices synthesised in real time.
//
// * Kick, toms: a sine whose pitch falls exponentially, f(t) = f0 * 2^(sweep/12 * exp(-t / sweepTime)); the kick adds a
//   high-passed noise click (20 ms), toms a low-passed noise skin.
// * Snare: two sine modes (f0 and 1.84 f0, the second at half level) with the same sweep, plus high-passed noise.
// * Clap: band-passed noise (centre = pitch) in three bursts 11 ms apart, a decaying tail, then a low-pass (tone).
// * Hats: six band-limited square oscillators at the TR-808 frequency ratios (base = pitch) mixed with noise,
//   high-passed at the tone frequency; a closed hat chokes a ringing open hat (5 ms fade) when "choke" is on.
// Every hit: amplitude falls exponentially to -60 dB at "decay" (T60); "drive" g = 10^(dB/20) is tanh(g x) / tanh(g):
// a full-scale peak stays at full scale and the level below it is lifted (0 dB bypasses it exactly); velocity gain = (v/127)^(2 * sensitivity); constant-power pan; re-hitting a drum
// fades its previous hit out over 3 ms. Noise is seeded per drum and hit count, so a render is repeatable sample for
// sample from a reset. Every control is a parameter in physical units (Hz, ms, dB, semitones, %).
#include "BuiltinDynamicsDSP.h"
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace afm::drumsynth {
using builtin::ParameterSpec;
inline constexpr auto typeName = "afm_drumsynth";
inline constexpr auto displayName = "鼓合成器";

enum Drum { kick, snare, clap, hatClosed, hatOpen, tomLow, tomMid, tomHigh, drumCount };
enum Field { level, pan, pitch, sweep, sweepTime, decay, tone, noise, drive, fieldCount };
enum Global { gain, velocity, choke, tune, globalCount };
inline constexpr int parameterCount = globalCount + drumCount * fieldCount;
using Settings = std::array<float, parameterCount>;
constexpr int index(Drum drum, Field field) { return globalCount + (int)drum * fieldCount + (int)field; }

std::span<const ParameterSpec> parameterSpecs();
const Settings& defaultSettings();
int parameterIndex(std::string_view id);       // -1 when unknown
const char* drumId(int drum);                  // "kick", "snare", ... (parameter id prefix)
const char* drumName(int drum);                // 底鼓, 军鼓, ...
int drumForNote(int note);                     // General MIDI drum notes -> drum, -1 when unmapped
int noteForDrum(int drum);                     // the main GM note of a drum
/** Which fields a drum's model uses (pitch sweep does nothing for clap and hats, for example). */
bool usesField(int drum, Field field);

class DrumEngine {
public:
    DrumEngine();
    ~DrumEngine();
    void prepare(double sampleRate);
    void reset() noexcept;                     // silence, and restart the noise sequences (repeatable renders)
    void noteOn(int note, float velocity, const Settings&) noexcept;   // velocity 0..1; unmapped notes are ignored
    void trigger(int drum, float velocity, const Settings&) noexcept;
    void render(float* left, float* right, int frames, const Settings&) noexcept;  // replaces the buffers
    int activeVoices() const noexcept;
    float peak() const noexcept { return lastPeak; }
    /** Current envelope level of each drum (0..1, the loudest of its sounding hits), for pad lights. */
    std::array<float, drumCount> activity() const noexcept { return drumLevel; }
    std::array<uint32_t, drumCount> hits() const noexcept { return hitCount; }
private:
    struct Voice;
    std::vector<Voice> voices;
    double rate = 48000;
    std::array<uint32_t, drumCount> hitCount{};
    std::array<float, drumCount> drumLevel{};
    float lastPeak = 0;
    uint64_t age = 0;
};

struct FactorySound { const char* name; const char* category; Settings values; };
const std::vector<FactorySound>& factorySounds();
const std::vector<std::string>& factorySoundProblems();
}
