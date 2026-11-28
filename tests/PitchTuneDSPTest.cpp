#include "../src/PitchTuneDSP.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
 #define NOMINMAX
 #include <windows.h>
#else
 #include <time.h>
#endif

namespace {
thread_local bool inProcess = false;
thread_local size_t allocations = 0, frees = 0;

double threadSeconds() {
#ifdef _WIN32
    FILETIME creation, exit, kernel, user;
    if (!GetThreadTimes(GetCurrentThread(), &creation, &exit, &kernel, &user)) throw std::runtime_error("GetThreadTimes failed");
    const auto ticks = [](FILETIME t) { return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return double(ticks(kernel) + ticks(user)) * 1.e-7;
#else
    timespec t{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) != 0) throw std::runtime_error("CLOCK_THREAD_CPUTIME_ID failed");
    return double(t.tv_sec) + double(t.tv_nsec) * 1.e-9;
#endif
}

struct Trace {
    std::ofstream output;
    uint64_t sequence = 0;

    void drain(const afm::pitchTune::History& history) {
        const auto latest = history.latest();
        for (; sequence < latest;) {
            afm::pitchTune::Point p;
            if (!history.read(++sequence, p)) throw std::runtime_error("Trace lost a point");
            output << p.sequence << ',' << p.seconds << ',' << p.inputMidi << ',' << p.confidence << ','
                << p.targetMidi << ',' << p.correctionCents << ',' << p.notes << '\n';
        }
    }
};
}

void* operator new(size_t bytes) {
    if (inProcess) ++allocations;
    if (auto* pointer = std::malloc(std::max(size_t{1}, bytes))) return pointer;
    throw std::bad_alloc{};
}
void* operator new[](size_t bytes) { return ::operator new(bytes); }
void operator delete(void* pointer) noexcept { if (inProcess && pointer) ++frees; std::free(pointer); }
void operator delete[](void* pointer) noexcept { ::operator delete(pointer); }
void operator delete(void* pointer, size_t) noexcept { ::operator delete(pointer); }
void operator delete[](void* pointer, size_t) noexcept { ::operator delete(pointer); }

int main(int argc, char** argv) try {
    using namespace afm::pitchTune;
    if (argc < 6) throw std::runtime_error("Pass: rate block input.f32 output.f32 trace.csv [parameter=value ...]");
    const double rate = std::stod(argv[1]);
    const int block = std::stoi(argv[2]);
    std::ifstream input(argv[3], std::ios::binary | std::ios::ate);
    if (!input || input.tellg() <= 0 || rate <= 0 || block < 1) throw std::runtime_error("Invalid fixture arguments");
    const auto bytes = input.tellg();
    if (bytes % sizeof(float)) throw std::runtime_error("Invalid float32 input");
    std::vector<float> audio(size_t(bytes) / sizeof(float));
    input.seekg(0);
    input.read(reinterpret_cast<char*>(audio.data()), bytes);
    auto settings = defaults();
    int repeat = 1;
    for (int i = 6; i < argc; ++i) {
        const std::string_view argument(argv[i]);
        const auto separator = argument.find('=');
        if (separator == std::string_view::npos) throw std::runtime_error("Expected parameter=value");
        const auto id = argument.substr(0, separator);
        const auto value = std::stof(argv[i] + separator + 1);
        if (id == "repeat") { repeat = std::max(1, int(value)); continue; }
        const auto parameters = specs();
        const auto spec = std::find_if(parameters.begin(), parameters.end(), [&](const auto& row) { return row.id == id; });
        if (spec == parameters.end() || value < spec->minimum || value > spec->maximum) throw std::runtime_error("Invalid parameter");
        settings[size_t(spec - parameters.begin())] = value;
    }
    auto dsp = std::make_unique<DSP>();
    dsp->prepare(rate);
    const bool writeTrace = std::string_view(argv[5]) != "-";
    Trace trace;
    if (writeTrace) {
        trace.output.open(argv[5]);
        if (!trace.output) throw std::runtime_error("Cannot open trace");
        trace.output << std::setprecision(10);
    }
    const auto frames = int(audio.size());
    const auto start = threadSeconds();
    std::vector<float> right(size_t(block), 0), left(size_t(block), 0), output(audio.size());
    for (int pass = 0; pass < repeat; ++pass) {
        dsp->reset();
        for (int at = 0; at < frames; at += block) {
            const auto count = std::min(block, frames - at);
            std::copy_n(audio.data() + at, count, left.data());
            std::copy_n(audio.data() + at, count, right.data());
            inProcess = true;
            dsp->process(left.data(), right.data(), count, settings, {}, at / rate);
            inProcess = false;
            if (pass == 0) {
                std::copy_n(left.data(), count, output.data() + at);
                if (writeTrace) trace.drain(dsp->history());
            }
        }
    }
    const double cpu = threadSeconds() - start;
    if (std::string_view(argv[4]) != "-") {
        std::ofstream file(argv[4], std::ios::binary);
        file.write(reinterpret_cast<const char*>(output.data()), std::streamsize(output.size() * sizeof(float)));
        if (!file) throw std::runtime_error("Cannot write output");
    }
    std::cout << "{\"cpuPercent\":" << cpu * rate * 100 / (double(frames) * repeat)
        << ",\"allocations\":" << allocations << ",\"frees\":" << frees
        << ",\"latencySamples\":" << latencySamples(rate, settings[latencyMode] >= .5f) << "}\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
