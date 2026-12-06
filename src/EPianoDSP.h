#pragma once
// AI for Music electric piano ("afm_epiano"): a physical model of the two classic electromechanical pianos.
//
// * Tone generator: a hammer strikes a tine (tine model, like a Rhodes Mark I) or a steel reed (reed model, like a
//   Wurlitzer 200A). Both are cantilevers; their motion is the fundamental plus the second cantilever mode at
//   6.267 x f0 (the "bell"), x(t) = e1(t) sin(w t) + c e2(t) sin(6.267 w t). Each mode decays exponentially to -60 dB at
//   its T60: decay (fundamental) and bellDecay (bell), both quoted at middle C and halving every two octaves up,
//   T60(note) = T60(60) * 2^-((note - 60) / 24). The hammer contact (3 - 2 v ms, raised-cosine) softens the attack.
// * Pickup: the output is the pickup's response to the moving tip, out = phi'(y) * dy/dt / w with y = y0 + A x(t).
//   - tine, electromagnetic: the pole piece's field is modelled as a Lorentzian, phi(y) = 1 / (1 + y^2) (y in units of
//     the pickup's field width); the rest offset y0 = 1.2 * voicing. Centred (voicing 0) the fundamental vanishes and
//     the octave dominates; the slope is steepest at y0 = 1/sqrt(3) (voicing 48 %).
//   - reed, electrostatic: phi(y) = 1 / (1 - y) (y = displacement over the reed-to-plate gap), rest y0 = 0.4 * voicing,
//     the approach to the plate soft-limited at y = 0.95.
//   The swing A = Amax * h grows with the hammer: Amax = 0.02 + 1.48 bark (tine) or 0.02 + 0.78 bark (reed), and
//   h = v^sensitivity (v = MIDI velocity / 127). The pickup is normalised so that a small swing gives
//   out = h * cos(w t) * (tine: phi'(y0) / max phi' ; reed: 1): bigger swings add the pickup's harmonics ("bark").
//   The bell partial's output level relative to the fundamental is "bell" dB at full velocity (scaled by h).
//   The voices run at twice the sample rate and are decimated by a linear-phase low-pass (0.5 ms delay).
// * Amp: first-order shelves (bass at 200 Hz, treble at 2 kHz: H = 1 + (G - 1) LP or HP), then the tremolo
//   (pan: constant-power stereo pan by depth * sin, like the Suitcase stereo vibrato; level: gain 1 - depth (1 - sin) / 2),
//   then drive y = tanh(k x) / tanh(k), k = 10^(dB/20) - 1 (0 dB bypasses it; a full-scale peak stays at full scale),
//   then the output gain.
// * Keys: note-off starts the damper (all modes then fall at least as fast as the release T60); the sustain pedal holds
//   released keys until it is lifted. Re-striking a sounding key fades the old strike out over 3 ms; 32 keys sound at
//   once (the oldest is faded out). Every control is a parameter in physical units (dB, ms, s, Hz, %, cents).
#include "BuiltinDynamicsDSP.h"
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace afm::epiano {
using builtin::ParameterSpec;
inline constexpr auto typeName = "afm_epiano";
inline constexpr auto displayName = "电钢琴";

enum Model { tine, reed, modelCount };
enum Parameter { model, voicing, bark, bell, bellDecay, decay, release, velocity, bass, treble, drive, gain, tremRate, tremDepth,
                 tremMode, tune, parameterCount };
using Settings = std::array<float, parameterCount>;
inline constexpr double bellRatio = 6.267;        // second cantilever mode over the first: (4.694 / 1.875)^2
inline constexpr double bassCorner = 200, trebleCorner = 2000;   // Hz
inline constexpr int polyphony = 32;

std::span<const ParameterSpec> parameterSpecs();
const Settings& defaultSettings();
int parameterIndex(std::string_view id);         // -1 when unknown
/** The keyboard of the instrument a model follows: tine E1..E7 (73 keys), reed A1..C7 (64 keys). Other notes still play. */
std::pair<int, int> keyRange(int model);
const char* modelName(int model);                // 音叉 / 簧片

class EPianoEngine {
public:
    EPianoEngine();
    ~EPianoEngine();
    void prepare(double sampleRate);
    void reset() noexcept;                       // silence, pedal up, tremolo phase back to zero
    void noteOn(int note, float velocity, const Settings&) noexcept;   // velocity 0..1
    void noteOff(int note) noexcept;
    void sustain(bool down) noexcept;
    void allNotesOff() noexcept;                 // releases every key and lifts the pedal
    void render(float* left, float* right, int frames, const Settings&) noexcept;   // replaces the buffers
    int activeVoices() const noexcept;
    float peak() const noexcept { return lastPeak; }
    bool pedal() const noexcept { return pedalDown; }
    /** Sounding keys (note, level 0..1 of the fundamental's envelope times the hammer), loudest strike per key. */
    std::vector<std::pair<int, float>> sounding() const;
    int latencySamples() const noexcept;
private:
    struct Voice;
    std::vector<Voice> voices;
    std::vector<double> fir, history;
    std::vector<float> mono;
    double rate = 48000, lfoPhase = 0;
    double bassState = 0, trebleState = 0;
    size_t historyAt = 0;
    float lastPeak = 0;
    bool pedalDown = false;
    uint64_t age = 0;
};

struct FactorySound { const char* name; const char* category; Settings values; };
const std::vector<FactorySound>& factorySounds();
const std::vector<std::string>& factorySoundProblems();
}
