#pragma once
#define NOMINMAX
#include <windows.h>
#include <avrt.h>
#include <intrin.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace isolation {
inline void check(bool ok, const char* what) { if (!ok) throw std::runtime_error(std::string(what) + " Win32=" + std::to_string(GetLastError())); }
struct Handle {
    HANDLE h = nullptr;
    Handle() = default;
    explicit Handle(HANDLE v) : h(v) { check(v && v != INVALID_HANDLE_VALUE, "handle"); }
    ~Handle() { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& o) noexcept : h(o.h) { o.h = nullptr; }
    operator HANDLE() const { return h; }
};
inline int64_t ticks() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
inline int64_t frequency() { static auto f = [] { LARGE_INTEGER v; QueryPerformanceFrequency(&v); return v.QuadPart; }(); return f; }
inline double micros(int64_t t) { return double(t) * 1.e6 / frequency(); }
inline int64_t fromUs(double us) { return int64_t(us * frequency() / 1.e6); }
struct Mmcss {
    DWORD index = 0;
    HANDLE task = AvSetMmThreadCharacteristicsW(L"Pro Audio", &index);
    DWORD error = task ? 0 : GetLastError();
    Mmcss() { if (task) AvSetMmThreadPriority(task, AVRT_PRIORITY_HIGH); }
    ~Mmcss() { if (task) AvRevertMmThreadCharacteristics(task); }
};
inline uint64_t cpu100ns(HANDLE p) {
    FILETIME c, e, k, u;
    check(GetProcessTimes(p, &c, &e, &k, &u) != 0, "GetProcessTimes");
    ULARGE_INTEGER a, b; a.LowPart = k.dwLowDateTime; a.HighPart = k.dwHighDateTime;
    b.LowPart = u.dwLowDateTime; b.HighPart = u.dwHighDateTime; return a.QuadPart + b.QuadPart;
}
// Only one in-flight generation per slot. Timeout quarantines the slot; never reuse
// its audio storage while a late child could still be writing it.
struct alignas(64) Shared {
    uint32_t magic = 0x304d4641, version = 1, bytes = sizeof(Shared), frames = 128;
    volatile LONG64 request = 0, complete = 0, entered = 0;
    volatile LONG stop = 0, mmcssError = -1;
    int stages = 1, load = 0, fault = 0;
    int64_t faultAt = 0;
    float input[2][512] {}, output[2][512] {};
    int midiNote = -1;
};
inline LONG64 read(volatile LONG64& v) { return InterlockedCompareExchange64(&v, 0, 0); }
struct Slot {
    std::wstring name;
    Handle mapping, request, done;
    Shared* s = nullptr;
    explicit Slot(std::wstring n, bool create) : name(std::move(n)),
        mapping(create ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), name.c_str())
                       : OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name.c_str())),
        request(create ? CreateEventW(nullptr, FALSE, FALSE, (name + L"r").c_str()) : OpenEventW(EVENT_ALL_ACCESS, FALSE, (name + L"r").c_str())),
        done(create ? CreateEventW(nullptr, FALSE, FALSE, (name + L"d").c_str()) : OpenEventW(EVENT_ALL_ACCESS, FALSE, (name + L"d").c_str())) {
        s = static_cast<Shared*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
        check(s != nullptr, "MapViewOfFile");
        if (create) new (s) Shared();
        else check(s->magic == 0x304d4641 && s->version == 1 && s->bytes == sizeof(Shared), "shared version");
    }
    ~Slot() { if (s) UnmapViewOfFile(s); }
};
struct Child {
    Handle job, process;
    Child(const std::wstring& exe, const std::wstring& args) : job(CreateJobObjectW(nullptr, nullptr)) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits {};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        check(SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) != 0, "job limits");
        STARTUPINFOW si {}; si.cb = sizeof(si); PROCESS_INFORMATION pi {};
        auto cmd = L"\"" + exe + L"\" " + args;
        check(CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi) != 0, "CreateProcess");
        process.h = pi.hProcess; Handle thread(pi.hThread);
        if (!AssignProcessToJobObject(job, process)) { TerminateProcess(process, 10); check(false, "AssignProcessToJobObject"); }
        ResumeThread(thread);
    }
    ~Child() { if (WaitForSingleObject(process, 0) != WAIT_OBJECT_0) { TerminateJobObject(job, 0); WaitForSingleObject(process, 5000); } }
};
// High-resolution per-call deadline timer is preallocated, never allocated in audio.
struct Waiter {
    Handle timer { CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS) };
    bool wait(Slot& slot, HANDLE process, LONG64 seq, int spinUs, double budgetUs) {
        const auto end = ticks() + fromUs(budgetUs);
        const auto spinEnd = std::min(end, ticks() + fromUs(spinUs));
        while (ticks() < spinEnd) { if (read(slot.s->complete) == seq) return ticks() <= end; _mm_pause(); }
        while (read(slot.s->complete) != seq) {
            const auto left = micros(end - ticks());
            if (left <= 0) return false;
            LARGE_INTEGER due; due.QuadPart = -std::max<int64_t>(1, int64_t(left * 10));
            check(SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE) != 0, "deadline timer");
            HANDLE handles[] { slot.done.h, process, timer.h };
            const auto result = WaitForMultipleObjects(3, handles, FALSE, INFINITE);
            if (result != WAIT_OBJECT_0) return read(slot.s->complete) == seq && ticks() <= end;
        }
        return ticks() <= end;
    }
};
inline void synthetic(Shared& s) {
    if (s.fault) {
        s.faultAt = ticks(); InterlockedExchange64(&s.entered, read(s.request));
        if (s.fault == 1) { *reinterpret_cast<volatile int*>(uintptr_t(1)) = 42; }
        if (s.fault == 2) { for (;;) _mm_pause(); }
        if (s.fault == 3) {
            auto until = ticks() + fromUs(double(read(s.request)) * 100);
            while (ticks() < until) _mm_pause();
        }
    }
    std::memcpy(s.output, s.input, sizeof(s.input));
    if (s.load) for (int k = 0; k < s.stages; ++k)
        for (int c = 0; c < 2; ++c) for (uint32_t i = 0; i < s.frames; ++i) {
            float x = s.output[c][i];
            for (int op = 0; op < 16; ++op) x = x * 0.99991f + 0.00001f;
            s.output[c][i] = x;
        }
}
}
