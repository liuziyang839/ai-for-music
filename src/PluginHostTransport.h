#pragma once
// Versioned, bounded, same-executable IPC. There is one in-flight audio request
// per generation. A timed-out generation is never published again.
#include "../tests/isolation/Transport.h"
#include <bit>
namespace afm::remotePlugin::ipc {
using namespace isolation;
constexpr uint32_t magic = 0x504d4641, version = 2;
constexpr int maxFrames = 32768, maxParameters = 32768, midiBytes = 65536;
constexpr int diagnosticParameters = 16;
constexpr size_t controlBytes = 64 * 1024 * 1024;
enum class Command : uint32_t { describe, snapshot, restore, prepare, editorOpen, editorClose, program };
struct MidiEvent { int32_t offset; uint32_t bytes; };
struct Position {
    uint32_t valid = 0, playing = 0, recording = 0, looping = 0;
    int64_t samples = 0;
    double seconds = 0, bpm = 120, ppq = 0, barStart = 0, loopStart = 0, loopEnd = 0;
    int numerator = 4, denominator = 4;
};
struct Parameter {
    // Each value travels with the host revision that produced it. Reading or
    // acknowledging either half separately can roll automation back a block.
    volatile LONG64 hostState = 0, childState = 0;
    volatile LONG appliedHostVersion = 0, childVersion = 0;
    volatile LONG gesture = 0, gestureVersion = 0;
};
struct alignas(64) Shared {
    uint32_t tag = magic, protocol = version, bytes = sizeof(Shared), frames = 0;
    volatile LONG64 request = 0, complete = 0, controlRequest = 0, controlComplete = 0;
    volatile LONG64 entered = 0, audioStartTick = 0, audioCompleteTick = 0;
    volatile LONG audioStage = 0, audioErrorReady = 0;
    volatile LONG64 exceptionOffset = 0;
    char audioError[256]{};
    volatile LONG observedParameters[diagnosticParameters]{};
    volatile LONG stop = 0, ready = 0, mmcssError = -1, latency = 0, editorOpen = 0;
    uint32_t parameterCount = 0, midiSize = 0, midiOutputSize = 0, nonRealtime = 0;
    uint32_t nativeInputChannels = 0, nativeOutputChannels = 0;
    uint32_t originalInputChannels = 0, originalOutputChannels = 0;
    double sampleRate = 48000;
    int blockSize = 512;
    Position position;
    float audio[2][maxFrames]{};
    uint8_t midi[midiBytes]{}, midiOutput[midiBytes]{};
    Parameter parameters[maxParameters];
    uint32_t command = 0, controlSize = 0, responseSize = 0, controlError = 0;
    volatile LONG controlStage = 0, controlParameter = -1;
    uint64_t owner = 0;
};
inline LONG read32(volatile LONG& v) { return InterlockedCompareExchange(&v, 0, 0); }
inline uint64_t parameterState(float v, uint32_t revision) { return (uint64_t(revision) << 32) | std::bit_cast<uint32_t>(v); }
inline float parameterValue(uint64_t state) { return std::bit_cast<float>((uint32_t)state); }
inline uint32_t parameterRevision(uint64_t state) { return (uint32_t)(state >> 32); }
inline float value(volatile LONG& v) { return std::bit_cast<float>((uint32_t)read32(v)); }
inline void value(volatile LONG& v, float f) { InterlockedExchange(&v, (LONG)std::bit_cast<uint32_t>(f)); }
struct Mapping {
    std::wstring name;
    Handle memory, controlMemory, request, done, controlRequest, controlDone;
    Shared* s = nullptr;
    uint8_t* control = nullptr;
    Mapping(std::wstring n, bool create) : name(std::move(n)),
        memory(create ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), name.c_str()) : OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name.c_str())),
        controlMemory(create ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, (DWORD)controlBytes, (name + L"-control").c_str()) : OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, (name + L"-control").c_str())),
        request(event(name + L"-request", create)), done(event(name + L"-done", create)),
        controlRequest(event(name + L"-control-request", create)), controlDone(event(name + L"-control-done", create)) {
        s = (Shared*)MapViewOfFile(memory, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared));
        control = (uint8_t*)MapViewOfFile(controlMemory, FILE_MAP_ALL_ACCESS, 0, 0, controlBytes);
        check(s && control, "remote mapping view");
        if (create) new(s) Shared;
        else check(s->tag == magic && s->protocol == version && s->bytes == sizeof(Shared), "remote protocol");
    }
    static HANDLE event(const std::wstring& n, bool create) { return create ? CreateEventW(nullptr, FALSE, FALSE, n.c_str()) : OpenEventW(EVENT_ALL_ACCESS, FALSE, n.c_str()); }
    ~Mapping() { if (s) UnmapViewOfFile(s); if (control) UnmapViewOfFile(control); }
};
}
