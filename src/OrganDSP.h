#pragma once
// AI for Music tonewheel organ ("afm_organ"): a model of the Hammond B-3 tone generator, scanner vibrato and a
// Leslie 122-style rotary speaker.
//
// * Tone generator: 91 always-running sine tonewheels. Wheel n (1..84) turns at the motor's 20 rev/s through the gear
//   pair of its semitone (C 85/104, C# 71/82, D 67/73, D# 105/108, E 103/100, F 84/77, F# 74/64, G 98/80, G# 96/74,
//   A 88/64, A# 67/46, B 108/70) and has 2^(octave + 1) teeth: f = 20 * teeth * driving/driven (A = 440 Hz exactly; the
//   other notes sit within a cent of equal temperament). Wheels 85..91 have 192 teeth on the F..B gears (C8..F#8,
//   up to 5924.6 Hz). "tune" (cents) changes the motor speed.
// * Manual: 61 keys C2..C7 (MIDI 36..96; other notes fold into it by octaves). Key k plays wheel 13 + k + offset for
//   each drawbar: 16' -12, 5 1/3' +7, 8' 0, 4' +12, 2 2/3' +19, 2' +24, 1 3/5' +28, 1 1/3' +31, 1' +36 semitones; the
//   16' of the lowest octave folds up an octave (wheel >= 13) and wheels above 91 fold down by octaves.
//   A drawbar at n (0..8) passes its busbar at 10^(-3 (8 - n) / 20) (3 dB a step; 0 is off); a drawbar at 8 plays its
//   wheel at amplitude 0.25. A wheel shared by several keys or drawbars adds linearly.
// * Key click: each key's nine contacts close (and open) at staggered times, spread over click * 3 ms (seeded per key and
//   strike), each switching its wheel in over (1 - click) * 5 ms: the abrupt switching of a running sine is the click.
// * Percussion (B-3 style, single trigger): when a key goes down with no other key held, the percussion envelope
//   restarts at 1 and falls to -60 dB at percDecay (T60); it plays the second (4') or third (2 2/3') harmonic wheel of
//   every held key at percLevel dB against a drawbar at 8. While percussion is on, the 1' drawbar is silent.
// * Leakage: while any key is held, every wheel leaks into the output at "leakage" dB against a drawbar at 8.
// * Scanner vibrato / chorus: a delay swept by a triangle at 7 Hz between 0.1 ms and 0.1 ms + swing (V1 0.3 ms, V2
//   0.6 ms, V3 1.0 ms): the pitch moves by +/- 2 * swing * 7 Hz relative. Chorus (C1..C3) mixes it half and half with
//   the direct sound.
// * Drive (the Leslie's preamp): y = tanh(k x) / tanh(k), k = 10^(dB/20) - 1 (0 dB bypasses it).
// * Leslie: a 4th-order Linkwitz-Riley crossover at 800 Hz; the treble horn (radius 0.15 m, beam depth 0.6) and the
//   bass drum (0.10 m, depth 0.35) rotate at 48 / 400 rpm (horn) and 40 / 340 rpm (drum) for slow / fast. A rotor's
//   speed approaches its target exponentially, reaching 90 % of a change at its ramp time (horn 0.9 s, drum 5.5 s by
//   default). Each of the two microphones (at -/+ width / 2 around the cabinet) hears a rotor with delay
//   r (1 - cos(theta - alpha)) / c and gain 1 - depth (1 - cos(theta - alpha)) / 2 (c = 343 m/s). Mod wheel (CC 1) at
//   or above 64 switches the Leslie to fast. Off bypasses the cabinet (the same signal on both sides).
#include "BuiltinDynamicsDSP.h"
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace afm::organ {
using builtin::ParameterSpec;
inline constexpr auto typeName = "afm_organ";
inline constexpr auto displayName = "音轮风琴";

enum Parameter { db16, db513, db8, db4, db223, db2, db135, db113, db1, perc, percHarmonic, percDecay, percLevel, click, vibrato,
                 leakage, drive, leslie, hornRamp, drumRamp, width, gain, tune, parameterCount };
using Settings = std::array<float, parameterCount>;
inline constexpr int drawbarCount = 9, keyCount = 61, lowestNote = 36, wheelCount = 91;
inline constexpr std::array<int, drawbarCount> drawbarSemitones{-12, 7, 0, 12, 19, 24, 28, 31, 36};
inline constexpr double hornRadius = .15, drumRadius = .10, hornDepth = .6, drumDepth = .35, crossover = 800, soundSpeed = 343;
inline constexpr double hornSlow = 48 / 60.0, hornFast = 400 / 60.0, drumSlow = 40 / 60.0, drumFast = 340 / 60.0;   // Hz
inline constexpr double scannerRate = 7, scannerBase = .0001;                                                  // Hz, s
inline constexpr std::array<double, 3> scannerSwing{.0003, .0006, .001};                                      // V1..V3, s

std::span<const ParameterSpec> parameterSpecs();
const Settings& defaultSettings();
int parameterIndex(std::string_view id);         // -1 when unknown
/** Frequency (Hz) of tonewheel 1..91 at the nominal motor speed. */
double wheelFrequency(int wheel);
/** The wheel a manual key (0..60, C2 = 0) plays for a drawbar (0..8), with the B-3 foldback. */
int wheelFor(int key, int drawbar);
/** MIDI note -> manual key 0..60 (notes outside C2..C7 fold in by octaves). */
int keyForNote(int note);
/** Busbar gain of a drawbar setting 0..8. */
double drawbarGain(float setting);

class OrganEngine {
public:
    OrganEngine();
    ~OrganEngine();
    void prepare(double sampleRate);
    void reset() noexcept;                       // keys up, percussion off, wheels and rotors back to their start
    void noteOn(int note, float velocity, const Settings&) noexcept;   // organ keys ignore velocity
    void noteOff(int note) noexcept;
    void allNotesOff() noexcept;
    void modWheel(int value) noexcept;           // CC 1: >= 64 switches the Leslie to fast
    void render(float* left, float* right, int frames, const Settings&) noexcept;   // replaces the buffers
    int heldKeys() const noexcept;
    std::vector<int> keysDown() const;           // MIDI notes of the held manual keys
    float peak() const noexcept { return lastPeak; }
    float percussionLevel() const noexcept { return (float)percEnvelope; }
    double hornSpeed() const noexcept { return hornHz; }
    double drumSpeed() const noexcept { return drumHz; }
    double hornAngle() const noexcept { return hornTheta; }   // radians
    double drumAngle() const noexcept { return drumTheta; }
private:
    struct Key;
    std::vector<Key> keys;
    std::vector<double> wheelRe, wheelIm, amplitude, scanner, rotor;
    double rate = 48000, percEnvelope = 0, leakGate = 0, scanPhase = 0, releaseSpread = 0, releaseRamp = 1;
    double hornHz = hornSlow, drumHz = drumSlow, hornTheta = 0, drumTheta = 0;
    std::array<double, 4> lowState{}, highState{};
    size_t scannerAt = 0, rotorAt = 0;
    float lastPeak = 0;
    int modulation = 0;
    uint32_t strikes = 0;
};

struct FactorySound { const char* name; const char* category; Settings values; };
const std::vector<FactorySound>& factorySounds();
const std::vector<std::string>& factorySoundProblems();
}
