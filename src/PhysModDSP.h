#pragma once
// AI for Music physical-model instrument ("afm_physmod"): a plucked string and struck resonant bodies.
//
// * Plucked string (model 0), an extended Karplus-Strong loop (Jaffe & Smith): one delay loop of total delay P = fs / f0
//   samples = an integer delay D, the loss filter H(z) = (1 - S) + S z^-1 (S = damping / 200, phase delay tH(w0)) and a
//   first-order allpass A(z) = (eta + z^-1) / (1 + eta z^-1) whose phase delay at w0 is exactly the remainder
//   d = P - D - tH (0.5 <= d < 1.5): eta = sin(w0 (1 - d) / 2) / sin(w0 (1 + d) / 2). So the pitch is exact.
//   The loop gain g = rho / |H(w0)| with rho = 10^(-3 / (T60 f0)) makes the fundamental fall 60 dB in its T60 (capped at
//   g <= 0.99999 so the DC path never grows); harmonic k then loses g |H(k w0)| per period, so with damping the upper
//   harmonics die faster: T60_k = -3 / (f0 log10(g |H(k w0)|)).
//   The empty loop is driven by an ideal pluck over exactly one period of P samples (the last one weighted by the
//   fraction left; starting where the shape crosses its mean, so it sets out from zero): the string at rest
//   pulled to a triangle with its apex at the pluck position beta (harmonic k ~ sin(k pi beta) / k^2: the harmonics
//   with k beta whole are missing), rounded by the pick: a zero-phase one-pole low-pass at fc = f0 * 2^(8 he),
//   he = hardness (0.6 + 0.4 v). The output is the signal entering the delay (no added latency), h = v^sensitivity at
//   its peak. Note-off: the loop gain falls to the release T60.
// * Struck (model 1), modal synthesis: per material a table of mode frequency ratios r_k and levels a_k
//   (tuned bar 1:4:10 like a marimba; free bar 1, 2.756, 5.404, 8.933, 13.34 (Euler-Bernoulli); Hemony bell hum 0.5,
//   prime 1, tierce 1.2, quint 1.5, nominal 2, 2.5, 3; ideal circular membrane 1, 1.594, 2.136, 2.296, 2.653, 2.918,
//   3.156 (Bessel zeros)). Each mode is a decaying complex resonator driven by the mallet's force, a half sine of
//   contact time tau = 0.5 + 7.5 (1 - he) ms: mode k rings at a_k * w_k(p) * |F(f_k)| / F(0) * h, where
//   |F(f)| / F(0) = |cos(pi f tau) / (1 - 4 f^2 tau^2)| (the half-sine spectrum) and w_k(p) = |sin(pi k p)| for the
//   strike position p (an idealised mode shape: a centre strike, p = 50 %, leaves out the even modes).
//   T60_k = T60 * r_k^(-alpha), alpha = 2 * damping: higher modes ring shorter. Modes above 0.45 fs are left out.
// * Both: T60 is quoted at middle C and halves every two octaves up, T60(note) = T60 * 2^-((note - 60) / 24).
//   Then a body of three resonances (TPT band-passes at 98, 204 and 412 Hz, Q 12, 10, 8, weights 2, 1.5, 1:
//   y = x + body * sum(w_i BP_i(x))), a 2 kHz first-order treble shelf (tone dB), constant-power panning of each note
//   by spread * clamp((note - 60) / 36, -1, 1), and the output gain. 32 notes sound at once; a re-struck note fades
//   its old strike out over 3 ms. Every control is a parameter in physical units (s, ms, %, dB, cents).
#include "BuiltinDynamicsDSP.h"
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace afm::physmod {
using builtin::ParameterSpec;
inline constexpr auto typeName = "afm_physmod";
inline constexpr auto displayName = "物理建模";

enum Model { pluck, strike, modelCount };
enum Material { tunedBar, freeBar, bell, membrane, materialCount };
enum Parameter { model, material, decay, damping, hardness, position, body, release, velocity, tone, spread, gain, tune,
                 parameterCount };
using Settings = std::array<float, parameterCount>;
inline constexpr int polyphony = 32;
inline constexpr int maxModes = 7;
inline constexpr double toneCorner = 2000;   // Hz
struct BodyMode { double hz, q, weight; };
inline constexpr std::array<BodyMode, 3> bodyModes{{{98, 12, 2}, {204, 10, 1.5}, {412, 8, 1}}};
struct Mode { double ratio, level; };

std::span<const ParameterSpec> parameterSpecs();
const Settings& defaultSettings();
int parameterIndex(std::string_view id);       // -1 when unknown
const char* materialName(int material);         // 木琴 / 金属条 / 钟 / 鼓膜
std::span<const Mode> materialModes(int material);

class PhysModEngine {
public:
    PhysModEngine();
    ~PhysModEngine();
    void prepare(double sampleRate);
    void reset() noexcept;                     // silence; the pluck noise-free, so renders repeat exactly
    void noteOn(int note, float velocity, const Settings&) noexcept;   // velocity 0..1
    void noteOff(int note) noexcept;
    void sustain(bool down) noexcept;
    void allNotesOff() noexcept;               // releases every key and lifts the pedal
    void render(float* left, float* right, int frames, const Settings&) noexcept;   // replaces the buffers
    int activeVoices() const noexcept;
    float peak() const noexcept { return lastPeak; }
    bool pedal() const noexcept { return pedalDown; }
    /** Sounding notes (note, level 0..1: the strike's envelope times h), loudest per note. */
    std::vector<std::pair<int, float>> sounding() const;
private:
    struct Voice;
    std::vector<Voice> voices;
    double rate = 48000;
    std::array<std::array<double, 4>, 3> bodyState{};   // per resonance: left ic1, ic2, right ic1, ic2
    std::array<double, 2> toneState{};
    float lastPeak = 0;
    bool pedalDown = false;
    uint64_t age = 0;
    int maxDelay = 0;
};

struct FactorySound { const char* name; const char* category; Settings values; };
const std::vector<FactorySound>& factorySounds();
const std::vector<std::string>& factorySoundProblems();
}
