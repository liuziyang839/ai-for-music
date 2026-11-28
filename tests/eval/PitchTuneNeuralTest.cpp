#define NOMINMAX
#include <windows.h>
#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
constexpr int rate = 16000, hop = 256, leftFrames = 11;

struct Runtime {
    HMODULE dll;
    explicit Runtime(const wchar_t* path) : dll(LoadLibraryExW(path, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32)) {}
    ~Runtime() { if (dll) FreeLibrary(dll); }
};

double threadSeconds() {
    FILETIME creation, exit, kernel, user;
    if (!GetThreadTimes(GetCurrentThread(), &creation, &exit, &kernel, &user)) throw std::runtime_error("GetThreadTimes failed");
    const auto ticks = [](FILETIME t) { return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return double(ticks(kernel) + ticks(user)) * 1.e-7;
}

double value(const Ort::Value& output, size_t index) {
    const auto shape = output.GetTensorTypeAndShapeInfo();
    if (index >= shape.GetElementCount()) throw std::runtime_error("Unexpected SwiftF0 output length");
    if (shape.GetElementType() == ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE) return output.GetTensorData<double>()[index];
    if (shape.GetElementType() == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) return output.GetTensorData<float>()[index];
    throw std::runtime_error("Unexpected SwiftF0 output type");
}
}

int wmain(int argc, wchar_t** argv) try {
    if (argc != 7) throw std::runtime_error("Expected runtime.dll model.onnx input.f32 output.csv offline|low|quality repetitions");
    const std::wstring_view mode(argv[5]);
    if (mode != L"offline" && mode != L"low" && mode != L"quality") throw std::runtime_error("Unknown SwiftF0 evaluation mode");
    const auto repeats = std::stoi(argv[6]);
    std::ifstream source(std::filesystem::path(argv[3]), std::ios::binary | std::ios::ate);
    const auto bytes = source.tellg();
    if (bytes < hop * sizeof(float) || bytes % sizeof(float) || repeats < 1) throw std::runtime_error("Invalid SwiftF0 fixture input");
    std::vector<float> signal(size_t(bytes) / sizeof(float));
    source.seekg(0);
    source.read(reinterpret_cast<char*>(signal.data()), bytes);
    const auto frames = int(signal.size()) / hop;

    Runtime runtime(argv[1]);
    using GetApi = const OrtApiBase* (ORT_API_CALL*)();
    const auto getApi = runtime.dll ? reinterpret_cast<GetApi>(GetProcAddress(runtime.dll, "OrtGetApiBase")) : nullptr;
    if (!getApi || std::string_view(getApi()->GetVersionString()) != "1.23.2") throw std::runtime_error("Expected repository ONNX Runtime 1.23.2");
    const auto* api = getApi()->GetApi(ORT_API_VERSION);
    if (!api) throw std::runtime_error("ONNX Runtime SDK and DLL versions disagree");
    Ort::InitApi(api);
    Ort::Env environment(ORT_LOGGING_LEVEL_ERROR, "pitch-tune SwiftF0 comparison");
    environment.DisableTelemetryEvents();
    Ort::SessionOptions options;
    options.SetIntraOpNumThreads(1).SetInterOpNumThreads(1).SetExecutionMode(ORT_SEQUENTIAL);
    options.SetGraphOptimizationLevel(ORT_ENABLE_ALL);
    Ort::Session session(environment, argv[2], options);
    const auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    constexpr const char* inputs[]{"audio", "fmin", "fmax"};
    constexpr const char* outputs[]{"pitch", "confidence"};
    const int windowSize = (leftFrames + 2) * hop;
    std::array<int64_t, 2> dimensions{1, mode == L"offline" ? int64_t(signal.size()) : int64_t(windowSize)};
    std::vector<float> window(size_t(windowSize), 0);
    auto& audio = mode == L"offline" ? signal : window;
    float minimum = 46.875f, maximum = 2093.75f;
    Ort::Value tensors[]{Ort::Value::CreateTensor<float>(memory, audio.data(), audio.size(), dimensions.data(), dimensions.size()),
                         Ort::Value::CreateTensor<float>(memory, &minimum, 1, nullptr, 0),
                         Ort::Value::CreateTensor<float>(memory, &maximum, 1, nullptr, 0)};
    std::ofstream destination{std::filesystem::path(argv[4])};
    if (!destination) throw std::runtime_error("Cannot open SwiftF0 trace output");
    destination << std::setprecision(10);
    std::vector<double> milliseconds;
    milliseconds.reserve(size_t(frames) * repeats);
    // Run on a worker, with a fixed scratch window. ONNX Runtime may allocate
    // inside Run. The model is never invoked by the audio callback.
    Ort::RunOptions run;
    session.Run(run, inputs, tensors, 3, outputs, 2);
    // Allow the worker 2 ms of the declared latency for the native call.
    const int lookahead = mode == L"low" ? 8 * rate / 1000 : 28 * rate / 1000;
    const auto began = threadSeconds();
    for (int pass = 0; pass < repeats; ++pass) {
        if (mode == L"offline") {
            const auto result = session.Run(run, inputs, tensors, 3, outputs, 2);
            if (pass == 0) for (int frame = 0; frame < frames; ++frame)
                destination << double(frame * hop) / rate << ',' << value(result[0], frame) << ',' << value(result[1], frame) << '\n';
            continue;
        }
        for (int frame = 0; frame < frames; ++frame) {
            const int centre = frame * hop;
            const int first = centre - leftFrames * hop;
            const int available = std::min(int(signal.size()), std::min(centre + lookahead, first + windowSize));
            std::fill(window.begin(), window.end(), 0.0f);
            std::copy(signal.begin() + std::max(0, first), signal.begin() + available,
                      window.begin() + std::max(0, -first));
            const auto started = std::chrono::steady_clock::now();
            const auto result = session.Run(run, inputs, tensors, 3, outputs, 2);
            milliseconds.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
            if (pass == 0)
                destination << double(centre) / rate << ',' << value(result[0], leftFrames) << ',' << value(result[1], leftFrames) << '\n';
        }
    }
    const double cpu = threadSeconds() - began;
    std::sort(milliseconds.begin(), milliseconds.end());
    const auto p95 = milliseconds.empty() ? 0 : milliseconds[(milliseconds.size() - 1) * 95 / 100];
    std::cout << "{\"cpuPercent\":" << cpu * rate * 100 / (double(signal.size()) * repeats)
              << ",\"p95InferenceMs\":" << p95 << ",\"lookaheadSamples16k\":" << (mode == L"offline" ? -1 : lookahead)
              << ",\"frames\":" << frames << "}\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
