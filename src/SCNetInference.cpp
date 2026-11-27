#include "SCNetInference.h"
#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>
#include <chrono>
#include <complex>
#define NOMINMAX
#include <windows.h>
#include <dxgi1_2.h>
#include <d3d12.h>
#include <wrl/client.h>

namespace afm::stems {
using namespace juce;
static void need(bool condition, const char* message) { if (!condition) analysis::need(false, String::fromUTF8(message)); }
static void need(bool condition, const String& message) { analysis::need(condition, message); }
static void verify(const File& file, const var& entry) {
    need(file.existsAsFile() && file.getSize() == (int64)entry["bytes"],
         String::fromUTF8("模型或运行库大小校验失败: ") + file.getFileName());
    need(analysis::sha256(file) == entry["sha256"].toString().toLowerCase(),
         String::fromUTF8("模型或运行库 SHA-256 校验失败: ") + file.getFileName());
}

struct SCNet::Impl {
    DynamicLibrary directml;
    DynamicLibrary library; // destroyed last
    std::unique_ptr<Ort::Env> environment;
    std::unique_ptr<Ort::Session> session;
    const bool vocalModel;
    const int fftSize, hop, bins, frames, plane, samples, paddedSamples, sourceCount;
    dsp::FFT fft;
    std::vector<float> window, input;
    File folder, model;
    var manifest;
    bool gpu = false;
    bool disableMetacommands = false;
    bool disableDmlArena = false;
    int threads = 2, requestedThreads = 2;
    String adapter, fallback;
#if AFM_STEMS_TESTS
    String allocationFailureTest;
    int gpuRuns = 0;
#endif

    void closeRuntime() {
        session.reset(); environment.reset(); library.close(); directml.close(); gpu = false;
    }
    void createSession() {
        Ort::SessionOptions options;
        options.SetIntraOpNumThreads(threads).SetInterOpNumThreads(1).SetExecutionMode(ORT_SEQUENTIAL);
        options.SetGraphOptimizationLevel(ORT_ENABLE_ALL);
        options.DisableCpuMemArena().DisableMemPattern();
        options.AddConfigEntry("session.intra_op.allow_spinning", "0");
        options.AddConfigEntry("session.inter_op.allow_spinning", "0");
        if (gpu) {
            // The fixed SCNet graph cannot CompileGraph on the GTX 1060.
            // Individual DML operators preserve float32 parity and run quickly.
            options.AddConfigEntry("ep.dml.disable_graph_fusion", "1");
            if (disableDmlArena) options.AddConfigEntry("ep.dml.disable_memory_arena", "1");
            options.AppendExecutionProvider("DML", {{"device_id", std::to_string(adapterIndex)},
                {"disable_metacommands", disableMetacommands ? "true" : "false"}});
#if AFM_STEMS_TESTS
            if (allocationFailureTest == "initialization")
                throw Ort::Exception("Injected DirectML allocation failure (E_OUTOFMEMORY 0x8007000E)", ORT_FAIL);
#endif
        }
        session = std::make_unique<Ort::Session>(*environment, model.getFullPathName().toWideCharPointer(), options);
        need(session->GetInputCount() == 1 && session->GetOutputCount() == 1, "分离模型输入输出数量无效");
        const auto inputType = session->GetInputTypeInfo(0);
        const auto outputType = session->GetOutputTypeInfo(0);
        const auto inputInfo = inputType.GetTensorTypeAndShapeInfo();
        const auto outputInfo = outputType.GetTensorTypeAndShapeInfo();
        need(inputInfo.GetElementType() == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT
             && inputInfo.GetShape() == std::vector<int64_t>{1,4,bins,frames}, "分离模型输入形状或类型无效");
        need(outputInfo.GetElementType() == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, "分离模型输出类型无效");
    }
    int adapterIndex = -1;
    void findAdapter() {
        Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
        need(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))), "无法枚举 GPU");
        for (UINT i = 0;; ++i) {
            Microsoft::WRL::ComPtr<IDXGIAdapter1> candidate;
            if (factory->EnumAdapters1(i, &candidate) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_ADAPTER_DESC1 description{};
            if (FAILED(candidate->GetDesc1(&description)) || (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
            if (FAILED(D3D12CreateDevice(candidate.Get(), D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr))) continue;
            if (adapterIndex < 0 || description.DedicatedVideoMemory > videoMemory) {
                adapterIndex = (int)i; videoMemory = description.DedicatedVideoMemory;
                adapter = String(description.Description);
            }
        }
        need(adapterIndex >= 0, "没有可用的 DirectX 12 GPU");
    }
    size_t videoMemory = 0;
    void loadRuntime(bool useGpu) {
        closeRuntime();
        const auto base = useGpu ? folder.getChildFile("inference/directml") : folder;
        const auto entry = useGpu ? manifest["directml"] : manifest["runtime"];
        if (useGpu) {
            findAdapter();
            need(entry.isObject(), "缺少 DirectML 运行库清单");
            need(entry["libraries"].getArray() != nullptr, "DirectML 运行库清单无效");
            for (const auto& asset : *entry["libraries"].getArray()) verify(base.getChildFile(asset["file"].toString()), asset);
            need(directml.open(base.getChildFile("DirectML.dll").getFullPathName()), "无法加载 DirectML 运行库");
        } else verify(base.getChildFile("onnxruntime.dll"), entry);
        need(library.open(base.getChildFile("onnxruntime.dll").getFullPathName()), "无法加载本地 ONNX Runtime");
        using GetApi = const OrtApiBase* (ORT_API_CALL*)();
        auto api = reinterpret_cast<GetApi>(library.getFunction("OrtGetApiBase"));
        need(api && String(api()->GetVersionString()) == entry["version"].toString(), "ONNX Runtime 版本不匹配");
        Ort::InitApi(api()->GetApi(ORT_API_VERSION));
        environment = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_ERROR, "AIForMusic stems");
        environment->DisableTelemetryEvents();
        gpu = useGpu; threads = requestedThreads;
        createSession();
    }
    explicit Impl(const File& application, const String& id, int threadCount, const String& provider, const File& storage)
        : vocalModel(id == "kim-mel-roformer"), fftSize(vocalModel ? 2048 : 4096),
          hop(vocalModel ? 441 : 1024), bins(fftSize / 2 + 1), frames(vocalModel ? 801 : 476),
          plane(bins * frames), samples(vocalModel ? vocalSegmentSamples : segmentSamples),
          paddedSamples((frames - 1) * hop), sourceCount(vocalModel ? 1 : 4), fft(vocalModel ? 11 : 12),
          window((size_t)fftSize, 1.f), input(4 * plane), folder(application), requestedThreads(jlimit(1, 16, threadCount)) {
        // The large model's metacommand implementations raise the GTX 1060
        // working-set peak. Shader operators retain float32 quality with a
        // modest execution-time cost and lower host memory use.
        disableMetacommands = id == "scnet-large" || vocalModel;
#if AFM_STEMS_TESTS
        allocationFailureTest = SystemStats::getEnvironmentVariable("AFM_STEMS_TEST_GPU_OOM", "");
        disableDmlArena = SystemStats::getEnvironmentVariable("AFM_STEMS_TEST_DISABLE_DML_ARENA", "0") == "1";
#endif
        need(id == "scnet" || id == "scnet-large" || vocalModel, "未知的音轨分离模型");
        manifest = JSON::parse(folder.getChildFile("models/manifest.json"));
        need((int)manifest["version"] == 1, "模型清单无效");
        const auto entry = modelInfo(application, id);
        need(entry.isObject(), "缺少音轨分离模型清单");
        model = modelFile(application, storage, entry);
        verify(model, entry);
        if (vocalModel) {
            for (int i = 0; i < fftSize; ++i)
                window[(size_t)i] = (float)(.5 - .5 * std::cos(MathConstants<double>::twoPi * i / fftSize));
        }
        // Kim's graph can exhaust system commit on the reference GTX 1060
        // during DirectML initialization. Auto uses CPU for this model.
        if (provider != "cpu" && (!vocalModel || provider == "directml")) {
            try { loadRuntime(true); return; }
            catch (const std::exception& error) { fallback = String::fromUTF8(error.what()); }
        }
        loadRuntime(false);
    }
};

SCNet::SCNet(const File& folder, const String& id, int threads, const String& provider, const File& storage)
    : impl(std::make_unique<Impl>(folder, id, threads, provider, storage)) {}
SCNet::~SCNet() = default;
void SCNet::setThreads(int count) {
    impl->requestedThreads = jlimit(1, 16, count);
    if (impl->threads != impl->requestedThreads) {
        // ORT fixes its thread pool at session creation for both providers.
        // Destroy the previous session before allocating its replacement.
        impl->session.reset(); impl->threads = impl->requestedThreads;
        try { impl->createSession(); }
        catch (const std::exception& error) {
            if (!impl->gpu) throw;
            impl->fallback = String::fromUTF8(error.what());
            impl->loadRuntime(false);
        }
    }
}
var SCNet::executionInfo() const {
    return analysis::record({{"provider", impl->gpu ? "DmlExecutionProvider" : "CPUExecutionProvider"},
        {"device", impl->gpu ? impl->adapter : String("CPU")}, {"threads", impl->threads},
        {"cpuThreads", impl->requestedThreads}, {"priorityClass", (int)GetPriorityClass(GetCurrentProcess())},
        {"cpuMemoryArena", false}, {"memoryPattern", false},
        {"dmlMemoryArena", impl->gpu && !impl->disableDmlArena}, {"dmlMetacommands", impl->gpu && !impl->disableMetacommands},
        {"fallbackReason", impl->fallback},
        {"runtimeVersion", impl->gpu ? "1.23.0" : "1.23.2"}});
}

Sources SCNet::segment(const Stereo& audio, const analysis::Progress& progress) try {
    const auto transformBegan = std::chrono::steady_clock::now();
    const int fftSize = impl->fftSize, hop = impl->hop;
    const int bins = impl->bins, frames = impl->frames, plane = impl->plane;
    const int samples = impl->samples, paddedSamples = impl->paddedSamples, sourceCount = impl->sourceCount;
    const bool vocalModel = impl->vocalModel;
    const float scale = vocalModel ? 1.f : 64.f;
    need(audio[0].size() == (size_t)samples && audio[1].size() == (size_t)samples, "分离模型分段长度无效");
    std::array<float, 4096 * 2> work{};
    // SCNet appends zeros and uses an orthonormal rectangular window.
    // Kim uses the unnormalized periodic Hann transform with centered reflection.
    for (int c = 0; c < 2; ++c) {
        for (int t = 0; t < frames; ++t) {
            work.fill(0);
            for (int j = 0; j < fftSize; ++j) {
                int i = t * hop + j - fftSize / 2;
                if (i < 0) i = -i;
                if (i >= paddedSamples) i = 2 * paddedSamples - 2 - i;
                if (i < samples) work[(size_t)j] = audio[(size_t)c][(size_t)i] * impl->window[(size_t)j];
            }
            impl->fft.performRealOnlyForwardTransform(work.data(), true);
            for (int f = 0; f < bins; ++f) {
                const int k = (2*c) * plane + f*frames + t;
                impl->input[(size_t)k] = work[(size_t)(2*f)] / scale;
                impl->input[(size_t)(k+plane)] = work[(size_t)(2*f+1)] / scale;
            }
        }
    }
    stftSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now()-transformBegan).count();
    const auto label = vocalModel ? "Kim Mel-Band RoFormer" : "SCNet";
    progress(.15, String(label) + String::fromUTF8(impl->gpu ? " GPU 推理" : " CPU 推理"));
    auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    const std::array<int64_t, 4> shape{1,4,bins,frames};
    auto input = Ort::Value::CreateTensor<float>(memory, impl->input.data(), impl->input.size(), shape.data(), shape.size());
    const char* ins[]{"mix_spec"}; const char* outs[]{"stems_spec"};
    const auto began = std::chrono::steady_clock::now();
    std::vector<Ort::Value> output;
    try {
#if AFM_STEMS_TESTS
        if (impl->gpu && ++impl->gpuRuns == impl->allocationFailureTest.getIntValue())
            throw Ort::Exception("Injected DirectML allocation failure (E_OUTOFMEMORY 0x8007000E)", ORT_FAIL);
#endif
        output = impl->session->Run(Ort::RunOptions{}, ins, &input, 1, outs, 1);
    }
    catch (const Ort::Exception& error) {
        if (!impl->gpu) throw;
        // Nothing from this segment has been accumulated or published yet.
        // Release every GPU-owned object before constructing the CPU session.
        input = Ort::Value{nullptr}; memory = Ort::MemoryInfo{nullptr}; output.clear();
        impl->fallback = String::fromUTF8(error.what()); impl->loadRuntime(false);
        memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        input = Ort::Value::CreateTensor<float>(memory, impl->input.data(), impl->input.size(), shape.data(), shape.size());
        progress(.15, String::fromUTF8("GPU 不可用，已改用 CPU"));
        output = impl->session->Run(Ort::RunOptions{}, ins, &input, 1, outs, 1);
    }
    inferenceSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now()-began).count();
    need(output[0].GetTensorTypeAndShapeInfo().GetShape() == std::vector<int64_t>{1,sourceCount*4,bins,frames},
         "分离模型输出形状无效");
    const auto* z = output[0].GetTensorData<float>();
    const auto inverseBegan = std::chrono::steady_clock::now();
    Sources result;
    for (int s = 0; s < sourceCount; ++s) for (int c = 0; c < 2; ++c) {
        // The inverse uses the same window and divides by the squared-window overlap envelope.
        std::vector<double> sum((size_t)paddedSamples + fftSize), weight(sum.size());
        for (int t = 0; t < frames; ++t) {
            work.fill(0);
            for (int f = 0; f < bins; ++f) {
                const int k = 2*(s*2+c)*plane + f*frames+t;
                work[(size_t)(2*f)] = z[k]*scale;
                work[(size_t)(2*f+1)] = z[k+plane]*scale;
            }
            impl->fft.performRealOnlyInverseTransform(work.data());
            for (int j = 0; j < fftSize; ++j) {
                const auto i = (size_t)(t*hop+j);
                const double w = impl->window[(size_t)j];
                sum[i] += work[(size_t)j] * w; weight[i] += w * w;
            }
        }
        auto& target = result[(size_t)(vocalModel ? 3 : s)][(size_t)c]; target.resize((size_t)samples);
        for (int i = 0; i < samples; ++i) {
            const auto k = (size_t)i + fftSize/2;
            need(weight[k] > 0 && std::isfinite(sum[k]), "分离模型输出包含无效样本");
            target[(size_t)i] = (float)(sum[k]/weight[k]);
        }
    }
    progress(1, String(label) + String::fromUTF8(" 分段完成"));
    istftSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now()-inverseBegan).count();
    return result;
} catch (const std::exception& error) {
    if (!impl->gpu) throw;
    impl->fallback = String::fromUTF8(error.what());
    impl->loadRuntime(false);
    return segment(audio, progress);
}
}
