#include "SCNetInference.h"
#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>
#include <chrono>
#include <complex>

namespace afm::stems {
using namespace juce;
static void need(bool condition, const char* message) { analysis::need(condition, String::fromUTF8(message)); }
static void need(bool condition, const String& message) { analysis::need(condition, message); }
constexpr int fftSize = 4096, hop = 1024, bins = 2049, frames = 476;
constexpr int plane = bins * frames, paddedSamples = (frames - 1) * hop;

static void verify(const File& file, const var& entry) {
    need(file.existsAsFile() && file.getSize() == (int64)entry["bytes"],
         String::fromUTF8("模型或运行库大小校验失败: ") + file.getFileName());
    need(analysis::sha256(file) == entry["sha256"].toString().toLowerCase(),
         String::fromUTF8("模型或运行库 SHA-256 校验失败: ") + file.getFileName());
}

struct SCNet::Impl {
    DynamicLibrary library; // destroyed last
    std::unique_ptr<Ort::Env> environment;
    std::unique_ptr<Ort::Session> session;
    dsp::FFT fft{12};
    std::vector<float> input;
    explicit Impl(const File& folder, const String& id) : input(4 * plane) {
        need(id == "scnet" || id == "scnet-large", "未知的音轨分离模型");
        const auto manifest = JSON::parse(folder.getChildFile("models/manifest.json"));
        need((int)manifest["version"] == 1, "模型清单无效");
        var entry;
        const auto models = manifest["models"];
        for (int i = 0; i < models.size(); ++i)
            if (models[i]["id"].toString() == id) entry = models[i];
        need(entry.isObject(), "缺少音轨分离模型清单");
        const auto model = folder.getChildFile("models").getChildFile(entry["file"].toString());
        const auto dll = folder.getChildFile("onnxruntime.dll");
        verify(model, entry); verify(dll, manifest["runtime"]);
        need(library.open(dll.getFullPathName()), "无法加载本地 ONNX Runtime");
        using GetApi = const OrtApiBase* (ORT_API_CALL*)();
        auto api = reinterpret_cast<GetApi>(library.getFunction("OrtGetApiBase"));
        need(api && String(api()->GetVersionString()) == "1.23.2", "ONNX Runtime 版本不匹配");
        Ort::InitApi(api()->GetApi(ORT_API_VERSION));
        environment = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_ERROR, "AIForMusic SCNet");
        environment->DisableTelemetryEvents();
        Ort::SessionOptions options;
        options.SetIntraOpNumThreads(2).SetInterOpNumThreads(1).SetExecutionMode(ORT_SEQUENTIAL);
        options.SetGraphOptimizationLevel(ORT_ENABLE_EXTENDED);
        session = std::make_unique<Ort::Session>(*environment, model.getFullPathName().toWideCharPointer(), options);
        need(session->GetInputCount() == 1 && session->GetOutputCount() == 1, "SCNet 输入输出数量无效");
        need(session->GetInputTypeInfo(0).GetTensorTypeAndShapeInfo().GetShape() == std::vector<int64_t>{1,4,bins,frames},
             "SCNet 输入形状无效");
    }
};

SCNet::SCNet(const File& folder, const String& id) : impl(std::make_unique<Impl>(folder, id)) {}
SCNet::~SCNet() = default;

Sources SCNet::segment(const Stereo& audio, const analysis::Progress& progress) {
    need(audio[0].size() == segmentSamples && audio[1].size() == segmentSamples, "SCNet 分段长度无效");
    std::array<float, fftSize * 2> work{};
    // SCNet.forward first appends zeros to 486400 samples, then torch.stft
    // centers with reflection. Rectangular window and norm='ortho'.
    for (int c = 0; c < 2; ++c) {
        for (int t = 0; t < frames; ++t) {
            work.fill(0);
            for (int j = 0; j < fftSize; ++j) {
                int i = t * hop + j - fftSize / 2;
                if (i < 0) i = -i;
                if (i >= paddedSamples) i = 2 * paddedSamples - 2 - i;
                if (i < segmentSamples) work[(size_t)j] = audio[(size_t)c][(size_t)i];
            }
            impl->fft.performRealOnlyForwardTransform(work.data(), true);
            for (int f = 0; f < bins; ++f) {
                const int k = (2*c) * plane + f*frames + t;
                impl->input[(size_t)k] = work[(size_t)(2*f)] / 64;
                impl->input[(size_t)(k+plane)] = work[(size_t)(2*f+1)] / 64;
            }
        }
    }
    progress(.15, String::fromUTF8("SCNet CPU 推理"));
    auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    const std::array<int64_t, 4> shape{1,4,bins,frames};
    auto input = Ort::Value::CreateTensor<float>(memory, impl->input.data(), impl->input.size(), shape.data(), shape.size());
    const char* ins[]{"mix_spec"}; const char* outs[]{"stems_spec"};
    const auto began = std::chrono::steady_clock::now();
    auto output = impl->session->Run(Ort::RunOptions{}, ins, &input, 1, outs, 1);
    inferenceSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now()-began).count();
    need(output[0].GetTensorTypeAndShapeInfo().GetShape() == std::vector<int64_t>{1,16,bins,frames}, "SCNet 输出形状无效");
    const auto* z = output[0].GetTensorData<float>();
    Sources result;
    for (int s = 0; s < 4; ++s) for (int c = 0; c < 2; ++c) {
        // Accumulate in double so overlapping inverse frames do not amplify
        // float summation error. torch.istft divides by rectangular overlap.
        std::vector<double> sum((size_t)paddedSamples + fftSize), weight(sum.size());
        for (int t = 0; t < frames; ++t) {
            work.fill(0);
            for (int f = 0; f < bins; ++f) {
                const int k = 2*(s*2+c)*plane + f*frames+t;
                work[(size_t)(2*f)] = z[k]*64;
                work[(size_t)(2*f+1)] = z[k+plane]*64;
            }
            impl->fft.performRealOnlyInverseTransform(work.data());
            for (int j = 0; j < fftSize; ++j) {
                const auto i = (size_t)(t*hop+j);
                sum[i] += work[(size_t)j]; weight[i] += 1;
            }
        }
        auto& target = result[(size_t)s][(size_t)c]; target.resize(segmentSamples);
        for (int i = 0; i < segmentSamples; ++i) {
            const auto k = (size_t)i + fftSize/2;
            need(weight[k] > 0 && std::isfinite(sum[k]), "SCNet 输出包含无效样本");
            target[(size_t)i] = (float)(sum[k]/weight[k]);
        }
    }
    progress(1, String::fromUTF8("SCNet 分段完成"));
    return result;
}
}
