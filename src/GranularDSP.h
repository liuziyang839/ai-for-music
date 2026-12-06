#pragma once
// AI for Music granular texture instrument ("afm_granular").
//
// * Source: a mono buffer at the engine rate whose root key is C4 (MIDI 60). Six are built in, generated at prepare
//   time (repeatable): 正弦 a sine at C4; 扫频 an exponential sweep C3 -> C6 over its 4 s (the frequency at position u is
//   130.81 * 8^u Hz); 弦乐 seven detuned band-limited saws at C4; 人声 a glottal pulse train at C4 through formants that
//   morph a-e-i-o-u along the buffer; 钟 inharmonic bell partials restruck every second; 风 noise through a slowly
//   moving resonance. An audio file can be loaded instead (mono mix, resampled to the engine rate, up to 30 s).
// * Grains: each held note spawns grains every 1 / density seconds, each interval scaled by 1 + jitter * (u - 0.5)
//   (u uniform in [0, 1)). A grain is size ms long, windowed by a Tukey window of taper shape (100 % = Hann, 0 = flat;
//   read from a 1024-point table with linear interpolation),
//   and reads the source from its centre c = position + scan * t (wrapping; t = seconds since the note started) plus
//   spray * (u - 0.5) (as fractions of the source), so the window's middle sits on c. It plays at the rate
//   2^((note - 60 + pitch) / 12 + detune * (u - 0.5) / 1200) (cubic Hermite interpolation; detune is the whole random
//   width in cents, +-detune / 2), and is panned at constant power by spread * (2u - 1). Overlapping grains are scaled by 1 / sqrt(max(1, density * size)), so a dense cloud keeps its
//   loudness. Every random number comes from a per-note generator seeded by the note's order, so renders repeat.
// * Notes: a linear attack (attack ms) to h = v^sensitivity, held while the key (or sustain pedal) is down, then an
//   exponential release falling 60 dB in release ms. 16 notes at once (the oldest released one is cut); at most 768
//   grains sound at once. Then a 2 kHz first-order treble shelf (tone dB) and the output gain.
#include "BuiltinDynamicsDSP.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace afm::granular {
using builtin::ParameterSpec;
inline constexpr auto typeName = "afm_granular";
inline constexpr auto displayName = "颗粒纹理";

enum Source { sine, sweep, strings, voice, bell, wind, loaded, sourceCount };
enum Parameter { source, position, scan, spray, size, density, jitter, shape, pitch, detune, spread, attack, release, velocity, tone,
                 gain, parameterCount };
using Settings = std::array<float, parameterCount>;
inline constexpr int polyphony = 16;
inline constexpr int maxGrains = 768;
inline constexpr double rootHz = 261.6255653005986;   // C4
inline constexpr double sweepLowHz = 130.8127826502993, sweepRatio = 8, builtinSeconds = 4;
inline constexpr double toneCorner = 2000;
inline constexpr double maxLoadedSeconds = 30;

std::span<const ParameterSpec> parameterSpecs();
const Settings& defaultSettings();
int parameterIndex(std::string_view id);       // -1 when unknown
const char* sourceName(int source);             // 正弦 / 扫频 / 弦乐 / 人声 / 钟 / 风 / 导入
/** Built-in source `which` generated at `rate` (the engine builds the same buffers). */
std::vector<float> builtinSource(int which, double rate);
/** Mono mix of interleaved-free channel data, resampled (cubic) from `fromRate` to `toRate`, at most 30 s. */
std::vector<float> resampleSource(const std::vector<std::vector<float>>& channels, double fromRate, double toRate);
/** Tukey window at x in [0, 1] with taper fraction alpha (1 = Hann, 0 = rectangle). */
double tukey(double x, double alpha) noexcept;

struct SourceBuffer {
    std::vector<float> samples;
    std::string name;
};

class GranularEngine {
public:
    GranularEngine();
    ~GranularEngine();
    void prepare(double sampleRate);
    void reset() noexcept;                     // silence, keys up; renders from here repeat exactly
    /** The loaded audio (already at the engine rate), or null to drop it. Safe to call from another thread. */
    void setLoaded(std::shared_ptr<const SourceBuffer> buffer) noexcept;
    std::shared_ptr<const SourceBuffer> loadedSource() const noexcept;
    void noteOn(int note, float velocity, const Settings&) noexcept;   // velocity 0..1
    void noteOff(int note) noexcept;
    void sustain(bool down) noexcept;
    void allNotesOff() noexcept;
    void render(float* left, float* right, int frames, const Settings&) noexcept;   // replaces the buffers
    int activeVoices() const noexcept;
    int activeGrains() const noexcept;
    float peak() const noexcept { return lastPeak; }
    bool pedal() const noexcept { return pedalDown; }
    std::vector<std::pair<int, float>> sounding() const;   // (note, envelope * h)
    /** Audio thread (after render): the sounding grains as (read head 0..1 of the source, playback rate, pan -1..1), at most 64. */
    std::vector<std::array<float, 3>> grains(const Settings&) const;
    /** Any thread: the current source as min/max pairs over `points` columns (for the window's overview). */
    std::vector<std::pair<float, float>> overview(const Settings&, int points) const;
    double sourceSeconds(const Settings&) const;
private:
    struct Voice;
    struct Grain;
    const std::vector<float>& sourceFor(const Settings&) const noexcept;
    std::vector<Voice> voices;
    std::vector<Grain> grainPool;
    std::array<std::vector<float>, loaded> builtins;
    std::atomic<std::shared_ptr<const SourceBuffer>> loadedBuffer;   // set from the message thread, read per block
    std::shared_ptr<const SourceBuffer> playing;        // the audio thread's copy for the current block
    double rate = 48000;
    std::array<double, 2> toneState{};
    float lastPeak = 0;
    bool pedalDown = false;
    uint64_t age = 0;
};

struct FactorySound { const char* name; const char* category; Settings values; };
const std::vector<FactorySound>& factorySounds();
const std::vector<std::string>& factorySoundProblems();
}
