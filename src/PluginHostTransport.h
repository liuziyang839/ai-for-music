#pragma once
// Versioned, bounded, same-executable IPC. There is one in-flight audio request
// per generation. A timed-out generation is never published again.
#include "../tests/isolation/Transport.h"
#include <bit>
namespace afm::remotePlugin::ipc {
using namespace isolation;
constexpr uint32_t magic = 0x504d4641, version = 5;
constexpr int maxFrames = 32768, maxParameters = 32768, midiBytes = 65536;
constexpr int maxAudioChannels = 256, maxBuses = 256;
constexpr int diagnosticParameters = 16;
constexpr int parameterEventCapacity = 8192;
constexpr size_t controlBytes = 64 * 1024 * 1024;
enum class Command : uint32_t { describe, snapshot, restore, prepare, editorOpen, editorClose, program, text, flushParameters };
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
    volatile LONG gesture = 0;
    volatile LONG eventsPending = 0;
};
enum class ParameterEventType : uint32_t { begin, value, hold, end };
struct ParameterEvent {
    uint32_t index = 0;
    ParameterEventType type = ParameterEventType::value;
    float value = 0;
    double seconds = -1;
};
struct ParameterEventSlot {
    volatile LONG64 sequence = 0;
    ParameterEvent event;
};
struct alignas(64) Shared {
    uint32_t tag = magic, protocol = version, bytes = sizeof(Shared), frames = 0;
    volatile LONG64 request = 0, complete = 0, controlRequest = 0, controlComplete = 0;
    volatile LONG64 entered = 0, audioStartTick = 0, audioCompleteTick = 0;
    volatile LONG audioStage = 0, audioErrorReady = 0;
    volatile LONG64 exceptionOffset = 0;
    char audioError[256]{};
    volatile LONG observedParameters[diagnosticParameters]{};
    volatile LONG stop = 0, ready = 0, detached = 0, mmcssError = -1, latency = 0, editorOpen = 0;
    int32_t groupSlot = -1, batchNext = -1;
    LONG64 batchSequence = 0;
    uint32_t parameterCount = 0, midiSize = 0, midiOutputSize = 0, nonRealtime = 0;
    uint32_t nativeInputChannels = 0, nativeOutputChannels = 0;
    uint32_t midiOutputStart = 0, midiOutputDropped = 0;
    uint32_t originalInputChannels = 0, originalOutputChannels = 0;
    double sampleRate = 48000;
    int blockSize = 512;
    Position position;
    uint8_t midi[midiBytes]{}, midiOutput[midiBytes]{};
    Parameter parameters[maxParameters];
    volatile LONG64 parameterEventWrite = 0, parameterEventRead = 0, parameterEventsDropped = 0;
    ParameterEventSlot parameterEvents[parameterEventCapacity];
    uint32_t command = 0, controlSize = 0, responseSize = 0, controlError = 0;
    volatile LONG controlStage = 0, controlParameter = -1;
    uint64_t owner = 0;
    Shared() {
        for (int i = 0; i < parameterEventCapacity; ++i) parameterEvents[i].sequence = i;
    }
};
inline LONG read32(volatile LONG& v) { return InterlockedCompareExchange(&v, 0, 0); }
// Bounded MPSC queue. Plugin callbacks may originate on the UI or audio thread.
// Reservation and publication are separate, so a consumer never reads a partial
// event or skips an earlier producer. A full queue never waits on the audio thread.
inline bool pushParameterEvent(Shared& shared, const ParameterEvent& event) {
    for (;;) {
        const auto position = read(shared.parameterEventWrite);
        auto& slot = shared.parameterEvents[position % parameterEventCapacity];
        const auto available = read(slot.sequence) - position;
        if (available < 0) {
            InterlockedIncrement64(&shared.parameterEventsDropped);
            return false;
        }
        if (available != 0 || InterlockedCompareExchange64(&shared.parameterEventWrite, position + 1, position) != position)
            continue;
        slot.event = event;
        InterlockedExchange64(&slot.sequence, position + 1);
        return true;
    }
}
inline bool popParameterEvent(Shared& shared, ParameterEvent& event) {
    const auto position = read(shared.parameterEventRead);
    auto& slot = shared.parameterEvents[position % parameterEventCapacity];
    if (read(slot.sequence) != position + 1) return false;
    event = slot.event;
    InterlockedExchange64(&slot.sequence, position + parameterEventCapacity);
    InterlockedExchange64(&shared.parameterEventRead, position + 1);
    return true;
}
inline uint64_t parameterState(float v, uint32_t revision) { return (uint64_t(revision) << 32) | std::bit_cast<uint32_t>(v); }
inline float parameterValue(uint64_t state) { return std::bit_cast<float>((uint32_t)state); }
inline uint32_t parameterRevision(uint64_t state) { return (uint32_t)(state >> 32); }
inline float value(volatile LONG& v) { return std::bit_cast<float>((uint32_t)read32(v)); }
inline void value(volatile LONG& v, float f) { InterlockedExchange(&v, (LONG)std::bit_cast<uint32_t>(f)); }
// A layout change creates a new section. Both processes open it on the
// control path before the host publishes an audio request for that layout.
struct AudioMapping {
    const int channels, frames;
    const size_t bytes;
    Handle memory;
    float* samples;
    AudioMapping(const std::wstring& prefix, uint64_t revision, int c, int f, bool create)
        : channels(c), frames(f), bytes(size_t(c) * size_t(f) * sizeof(float)),
          memory(open(prefix + L"-audio-" + std::to_wstring(revision), bytes, create)),
          samples(static_cast<float*>(MapViewOfFile(memory, FILE_MAP_ALL_ACCESS, 0, 0, bytes))) {
        check(samples != nullptr, "remote audio mapping view");
        // Touch the pages off the audio thread.
        if (create) std::memset(samples, 0, bytes);
    }
    ~AudioMapping() { UnmapViewOfFile(samples); }
    float* channel(int index) const noexcept { return samples + size_t(index) * size_t(frames); }
private:
    static HANDLE open(const std::wstring& name, size_t bytes, bool create) {
        return create ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, (DWORD)bytes, name.c_str())
                      : OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name.c_str());
    }
};

inline void writeMidiRing(uint8_t* ring, uint32_t offset, const void* data, size_t size) noexcept {
    offset %= midiBytes;
    const auto first = std::min(size, size_t(midiBytes - offset));
    std::memcpy(ring + offset, data, first);
    if (first != size) std::memcpy(ring, static_cast<const uint8_t*>(data) + first, size - first);
}

struct Mapping {
    std::wstring name;
    Handle memory, controlMemory, request, done, controlRequest, controlDone;
    Shared* s = nullptr;
    uint8_t* control = nullptr;
    Mapping(std::wstring n, bool create) : name(std::move(n)),
        memory(create ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), name.c_str()) : OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name.c_str())),
        controlMemory(create ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE | SEC_RESERVE, 0, (DWORD)controlBytes, (name + L"-control").c_str()) : OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, (name + L"-control").c_str())),
        request(event(name + L"-request", create)), done(event(name + L"-done", create)),
        controlRequest(event(name + L"-control-request", create)), controlDone(event(name + L"-control-done", create)) {
        s = (Shared*)MapViewOfFile(memory, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared));
        control = (uint8_t*)MapViewOfFile(controlMemory, FILE_MAP_ALL_ACCESS, 0, 0, controlBytes);
        check(s && control, "remote mapping view");
        if (create) new(s) Shared;
        else check(s->tag == magic && s->protocol == version && s->bytes == sizeof(Shared), "remote protocol");
    }
    void commitControl(size_t bytes) {
        if (bytes != 0) check(VirtualAlloc(control, bytes, MEM_COMMIT, PAGE_READWRITE) != nullptr,
                              "remote control commit");
    }
    static HANDLE event(const std::wstring& n, bool create) { return create ? CreateEventW(nullptr, FALSE, FALSE, n.c_str()) : OpenEventW(EVENT_ALL_ACCESS, FALSE, n.c_str()); }
    ~Mapping() { if (s) UnmapViewOfFile(s); if (control) UnmapViewOfFile(control); }
};

struct GroupMailbox {
    volatile LONG64 request = 0, complete = 0;
    bool offline = false;
    wchar_t config[32768]{};
};

struct GroupMapping {
    std::wstring name;
    Handle memory, audioRequest;
    GroupMailbox* mailbox;

    GroupMapping(std::wstring n, bool create) : name(std::move(n)),
        memory(create ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(GroupMailbox), name.c_str())
                      : OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name.c_str())),
        audioRequest(Mapping::event(name + L"-audio-request", create)),
        mailbox(static_cast<GroupMailbox*>(MapViewOfFile(memory, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(GroupMailbox)))) {
        check(mailbox != nullptr, "remote group mailbox");
        if (create) new(mailbox) GroupMailbox;
    }

    ~GroupMapping() { UnmapViewOfFile(mailbox); }
};
}
