#include "AnalysisTypes.h"
#include "SCNetInference.h"
#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <cstring>
#include <chrono>

namespace afm::analysis {
String sha256(const File& file) {
    struct Hash {
        BCRYPT_ALG_HANDLE algorithm = nullptr;
        BCRYPT_HASH_HANDLE hash = nullptr;
        std::vector<unsigned char> object; // backing storage outlives BCryptDestroyHash
        ~Hash() { if (hash) BCryptDestroyHash(hash); if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0); }
    } state;
    need(BCryptOpenAlgorithmProvider(&state.algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0, "Cannot initialize SHA-256");
    DWORD bytes = 0, size = 0;
    need(BCryptGetProperty(state.algorithm, BCRYPT_OBJECT_LENGTH, (PUCHAR)&size, sizeof(size), &bytes, 0) >= 0, "Cannot query SHA-256");
    state.object.resize(size);
    need(BCryptCreateHash(state.algorithm, &state.hash, state.object.data(), size, nullptr, 0, 0) >= 0, "Cannot create SHA-256");
    auto input = file.createInputStream();
    need(input != nullptr, "Cannot read model file: " + file.getFileName());
    std::array<unsigned char, 65536> buffer;
    while (!input->isExhausted()) {
        const int count = input->read(buffer.data(), (int)buffer.size());
        need(count > 0 && BCryptHashData(state.hash, buffer.data(), (ULONG)count, 0) >= 0, "Cannot hash model file");
    }
    std::array<unsigned char, 32> digest{};
    need(BCryptFinishHash(state.hash, digest.data(), (ULONG)digest.size(), 0) >= 0, "Cannot finish SHA-256");
    return juce::String::toHexString(digest.data(), (int)digest.size(), 0).toLowerCase();
}
static var manifest(const File& folder) {
    const auto result = juce::JSON::parse(folder.getChildFile("models/manifest.json"));
    need(result.isObject() && (int)result["version"] == 1 && result["models"].isArray(), "Model manifest is missing or invalid");
    return result;
}
var modelCatalog(const File& folder, bool licenses) {
    auto result = manifest(folder);
    auto* fields = result.getDynamicObject();
    fields->setProperty("provider", "CPUExecutionProvider");
    fields->setProperty("availableModes", juce::Array<var>{"melody", "harmony", "drums"});
    if (licenses) {
        juce::Array<var> notices;
        for (auto name : {"Basic-Pitch-LICENSE.txt", "Basic-Pitch-NOTICE.txt", "ONNX-Runtime-LICENSE.txt", "ONNX-Runtime-ThirdPartyNotices.txt",
                          "Rubber-Band-COPYING.txt", "Signalsmith-Stretch-LICENSE.txt", "Signalsmith-Linear-LICENSE.txt",
                          "ARA-API-LICENSE.txt", "ARA-Library-LICENSE.txt", "ARA-SDK-NOTICE.txt",
                          "SCNet-LICENSE.txt", "SCNet-Converter-LICENSE.txt", "SCNet-Converter-NOTICE.txt",
                          "SCNet-Training-Repository-LICENSE.txt", "SCNet-INT8-LICENSE.txt", "SCNet-large-INT8-LICENSE.txt"})
            notices.add(record({{"name", name}, {"text", folder.getChildFile("licenses").getChildFile(name).loadFileAsString()}}));
        fields->setProperty("notices", notices);
        fields->setProperty("pitchEngines", juce::JSON::parse(folder.getChildFile("licenses/pitch-manifest.json")));
        fields->setProperty("araSdk", juce::JSON::parse(folder.getChildFile("licenses/ara-manifest.json")));
    }
    return result;
}
static void verify(const File& file, const var& info) {
    need(file.existsAsFile() && file.getSize() == (juce::int64)info["bytes"], "Model/runtime size check failed: " + file.getFileName());
    need(sha256(file) == info["sha256"].toString().toLowerCase(), "Model/runtime SHA-256 check failed: " + file.getFileName());
}
ModelOutput runBasicPitch(const Audio& audio, const File& folder, const Progress& progress, bool capture) {
    const auto began=std::chrono::steady_clock::now();
    progress(.02, "Verifying local model");
    const auto description = manifest(folder);
    const auto models = description["models"];
    var basicPitch;
    for (int i = 0; i < models.size(); ++i)
        if (models[i]["id"].toString() == "basic-pitch") basicPitch = models[i];
    need(basicPitch.isObject(), "Basic Pitch model manifest entry missing");
    const auto model = folder.getChildFile("models/basic-pitch.onnx");
    const auto dll = folder.getChildFile("onnxruntime.dll");
    verify(model, basicPitch); verify(dll, description["runtime"]);
    // All ORT objects die before the app-local DLL. The main audio/UI process
    // never loads this library; even a native runtime fault stays in this worker.
    juce::DynamicLibrary library;
    need(library.open(dll.getFullPathName()), "Cannot load app-local ONNX Runtime");
    using GetApi = const OrtApiBase* (ORT_API_CALL*)();
    const auto getApi = reinterpret_cast<GetApi>(library.getFunction("OrtGetApiBase"));
    need(getApi != nullptr && String(getApi()->GetVersionString()) == "1.23.2", "ONNX Runtime version mismatch");
    Ort::InitApi(getApi()->GetApi(ORT_API_VERSION));
    Ort::Env environment(ORT_LOGGING_LEVEL_ERROR, "AIForMusic analysis");
    environment.DisableTelemetryEvents();
    Ort::SessionOptions options;
    options.SetIntraOpNumThreads(1).SetInterOpNumThreads(1).SetExecutionMode(ORT_SEQUENTIAL);
    options.SetGraphOptimizationLevel(ORT_ENABLE_EXTENDED);
    progress(.08, "Loading CPU model");
    Ort::Session session(environment, model.getFullPathName().toWideCharPointer(), options);
    auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    constexpr int window = 43844, overlap = 7680, hop = window-overlap, bins = 88;
    const std::array<int64_t, 3> shape{1, window, 1};
    const char* inputNames[]{"serving_default_input_2:0"};
    const char* outputNames[]{"StatefulPartitionedCall:1", "StatefulPartitionedCall:2", "StatefulPartitionedCall:0"};
    std::vector<float> input(window);
    const int length = (int)audio.samples.size();
    const int padded = length + overlap/2;
    ModelOutput result;
    result.sessionSeconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-began).count();
    Ort::RunOptions run;
    for (int first = 0; first < padded; first += hop) {
        progress(.1 + .85*first/std::max(1,padded), "CPU inference");
        std::fill(input.begin(), input.end(), 0);
        for (int j = 0; j < window; ++j) {
            const int source = first+j-overlap/2;
            if (source >= 0 && source < length) input[(size_t)j] = audio.samples[(size_t)source];
        }
        auto tensor = Ort::Value::CreateTensor<float>(memory, input.data(), input.size(), shape.data(), shape.size());
        const auto runStarted=std::chrono::steady_clock::now();
        auto outputs = session.Run(run, inputNames, &tensor, 1, outputNames, 3);
        result.inferenceSeconds+=std::chrono::duration<double>(std::chrono::steady_clock::now()-runStarted).count();
        ++result.windows;
        const auto dimensions = outputs[0].GetTensorTypeAndShapeInfo().GetShape();
        need(dimensions.size() == 3 && dimensions[1] == 172 && dimensions[2] == bins, "Unexpected basic-pitch tensor shape");
        if (capture) {
            for (int index = 0; index < 3; ++index) {
                const int width = index == 2 ? 264 : bins;
                const auto* data = outputs[(size_t)index].GetTensorData<float>();
                auto& target = index == 0 ? result.notes : index == 1 ? result.onsets : result.contours;
                target.insert(target.end(), data+15*width, data+(172-15)*width);
            }
            result.frames += 142;
        }
    }
    if (capture) {
        result.frames = std::min(result.frames, (int)std::floor(audio.samples.size()*86.0/22050));
        result.notes.resize((size_t)result.frames*88); result.onsets.resize((size_t)result.frames*88);
        result.contours.resize((size_t)result.frames*264);
    }
    progress(1, "Inference complete");
    return result;
}
}

namespace afm::stems {
using namespace juce;

var modelInfo(const File& application, const String& id) {
    const auto catalog = analysis::manifest(application);
    for (const auto* category : {"models", "optionalStemModels"}) {
        const auto list = catalog[category];
        if (const auto* entries = list.getArray()) {
            for (const auto& entry : *entries) {
                if (entry["id"].toString() != id || !entry["sources"].isArray()) continue;
                const String name = entry["file"].toString(), hash = entry["sha256"].toString();
                analysis::need(name.isNotEmpty() && name != "." && name != ".." && name == File::createLegalFileName(name)
                    && !name.containsAnyOf("/\\:") && (int64)entry["bytes"] > 0
                    && hash.length() == 64 && hash.containsOnly("0123456789abcdef"), String::fromUTF8("音轨分离模型条目无效"));
                auto copy = entry.clone();
                copy.getDynamicObject()->setProperty("bundled", String(category) == "models");
                return copy;
            }
        }
    }
    return {};
}

File modelFile(const File& application, const File& storage, const var& model) {
    const bool bundled = (bool)model["bundled"];
    analysis::need(model.isObject() && (bundled || storage != File{}), String::fromUTF8("缺少分离模型目录"));
    return (bundled ? application.getChildFile("models") : storage).getChildFile(model["file"].toString());
}

bool modelPresent(const File& file, const var& model) {
    return file.existsAsFile() && file.getSize() == (int64)model["bytes"];
}
}
