#include "StemWorker.h"
#include "SCNetInference.h"
#include <numeric>
#include <chrono>
#define NOMINMAX
#include <windows.h>
#include <psapi.h>

namespace afm::stems {
using namespace juce;
using analysis::record;
using Channels = std::vector<std::vector<float>>;
using Clock = std::chrono::steady_clock;
static void need(bool condition, const char* message) {
    if (!condition) analysis::need(false, String::fromUTF8(message));
}
static int reflect(int64 i, int n) {
    if (n <= 1) return 0;
    const int64 period = 2LL * (n - 1);
    i = (i % period + period) % period;
    return (int)(i < n ? i : period - i);
}

// Random access is bounded to one requested block, including reflected edges.
// The original and intermediate audio remain on disk for the entire job.
class WaveReader {
public:
    WaveReader(const File& file, int wantedChannels, int64 first = 0, int length = 0)
        : channels(wantedChannels), offset(first) {
        AudioFormatManager formats; formats.registerBasicFormats();
        reader.reset(formats.createReaderFor(file));
        need(reader != nullptr, "无法读取音轨文件");
        rate = (int)std::llround(reader->sampleRate);
        count = length > 0 ? length : (int)reader->lengthInSamples;
        need((channels == 1 || channels == 2) && rate >= 8000 && rate <= 192000
            && count > 0 && first >= 0 && first + count <= reader->lengthInSamples, "无法读取完整的可见音频区域");
    }
    Channels read(int64 start, int length) {
        need(length > 0, "音轨读取长度无效");
        int lo, hi;
        const bool interior = start >= 0 && start + length <= count;
        if (interior) { lo = (int)start; hi = lo + length - 1; }
        else {
            lo = count - 1; hi = 0;
            for (int i = 0; i < length; ++i) { const int at = reflect(start + i, count); lo = std::min(lo, at); hi = std::max(hi, at); }
        }
        AudioBuffer<float> buffer(std::min(2, (int)reader->numChannels), hi - lo + 1);
        need(reader->read(&buffer, 0, buffer.getNumSamples(), offset + lo, true, true), "音频读取失败");
        Channels result((size_t)channels, std::vector<float>((size_t)length));
        for (int c = 0; c < channels; ++c) {
            const auto* source = buffer.getReadPointer(std::min(c, buffer.getNumChannels() - 1));
            for (int i = 0; i < length; ++i) {
                const float value = source[interior ? i : reflect(start + i, count) - lo];
                need(std::isfinite(value), "音频包含无效样本");
                result[(size_t)c][(size_t)i] = value;
            }
        }
        return result;
    }
    int rate = 0, count = 0, channels = 0;
private:
    int64 offset;
    std::unique_ptr<AudioFormatReader> reader;
};

class WaveWriter {
public:
    WaveWriter(const File& file, int rate, int channels) : channelCount(channels) {
        auto fileStream = file.createOutputStream();
        need(fileStream != nullptr && fileStream->setPosition(0) && fileStream->truncate().wasOk(), "无法创建分离音轨文件");
        std::unique_ptr<OutputStream> stream = std::move(fileStream);
        WavAudioFormat wav;
        writer = wav.createWriterFor(stream, AudioFormatWriterOptions{}.withSampleRate(rate)
            .withNumChannels(channels).withBitsPerSample(32).withSampleFormat(AudioFormatWriterOptions::SampleFormat::floatingPoint));
        need(writer != nullptr, "无法写入分离音轨");
    }
    void write(const Channels& samples) {
        const float* pointers[2]{};
        for (int c = 0; c < channelCount; ++c) pointers[c] = samples[(size_t)c].data();
        need(writer->writeFromFloatArrays(pointers, channelCount, (int)samples[0].size()), "音轨保存失败");
    }
private:
    int channelCount;
    std::unique_ptr<AudioFormatWriter> writer;
};

// Same symmetric 128-tap Blackman sinc and exact rational phases as before.
// Edge reflection is resolved when reading a block, outside the hot tap loop.
class Resampler {
public:
    Resampler(WaveReader& input, int outputRate) : source(input), rate(outputRate) {
        if (source.rate == rate) return;
        divisor = std::gcd(source.rate, rate);
        const int phases = rate / divisor;
        const double cutoff = .96 * std::min(1., (double)rate / source.rate);
        filters.resize((size_t)phases);
        for (int p = 0; p < phases; ++p) {
            double sum = 0;
            for (int k = 0; k < taps; ++k) {
                const double d = k - half + 1 - (double)p / phases;
                const double a = MathConstants<double>::pi * d * cutoff;
                const double window = .42 + .5 * std::cos(MathConstants<double>::pi * d / half)
                    + .08 * std::cos(2 * MathConstants<double>::pi * d / half);
                const double w = std::abs(d) < half ? (std::abs(a) < 1e-12 ? cutoff : cutoff * std::sin(a) / a) * window : 0;
                filters[(size_t)p][(size_t)k] = w; sum += w;
            }
            for (auto& w : filters[(size_t)p]) w /= sum;
        }
    }
    Channels read(int start, int length) {
        if (source.rate == rate) return source.read(start, length);
        const int64 first = (int64)start * source.rate / rate - half + 1;
        const int64 end = (int64)(start + length - 1) * source.rate / rate + half;
        const auto x = source.read(first, (int)(end - first + 1));
        Channels y((size_t)source.channels, std::vector<float>((size_t)length));
        for (int i = 0; i < length; ++i) {
            const int64 numerator = (int64)(start + i) * source.rate;
            const int at = (int)(numerator / rate - half + 1 - first);
            const auto* weights = filters[(size_t)((numerator % rate) / divisor)].data();
            for (int c = 0; c < source.channels; ++c) {
                const auto* samples = x[(size_t)c].data() + at;
                double sum = 0;
                for (int k = 0; k < taps; ++k) sum += samples[k] * weights[k];
                y[(size_t)c][(size_t)i] = (float)sum;
            }
        }
        return y;
    }
private:
    static constexpr int half = 64, taps = 128;
    WaveReader& source;
    int rate, divisor = 1;
    std::vector<std::array<double, taps>> filters;
};

static void atomicJson(const File& target, const var& value) {
    TemporaryFile temporary(target);
    need(temporary.getFile().replaceWithText(JSON::toString(value, true))
        && temporary.overwriteTargetFileWithTemporary(), "无法更新分离任务状态");
}

var downloadModel(const var& config, const File& application, const analysis::Progress& progress) {
    const String id = config["id"].toString();
    const auto model = modelInfo(application, id);
    need(model.isObject() && !(bool)model["bundled"], "分离模型不可按需下载");
    const File storage(config["modelStorage"].toString());
    need(storage.createDirectory().wasOk(), "无法创建分离模型目录");
    const File target = modelFile(application, storage, model);
    const File partial = target.getSiblingFile(target.getFileName() + ".part");
    const File transfer(config["transferFile"].toString());
    const int64 total = (int64)model["bytes"];
    const auto started = Clock::now();
    const auto publish = [&](int64 received, const char* state, const char* message) {
        progress(jmin(.99, (double)received / (double)total), String::fromUTF8(message));
        atomicJson(transfer, record({{"id", id}, {"receivedBytes", received}, {"totalBytes", total}, {"state", state}}));
    };
    const auto complete = [&](bool cached) {
        return record({{"ok", true}, {"id", id}, {"receivedBytes", total}, {"totalBytes", total},
                       {"cached", cached}, {"seconds", std::chrono::duration<double>(Clock::now() - started).count()}});
    };

    InterProcessLock lock("AFM-StemModel-" + String::toHexString(target.getFullPathName().toLowerCase().hashCode64()));
    need(lock.enter(0), "该模型已有下载任务");
    struct Lease {
        InterProcessLock& lock;
        ~Lease() { lock.exit(); }
    } lease { lock };
    const String expectedHash = model["sha256"].toString();
    if (modelPresent(target, model)) {
        publish(total, "verifying", "正在校验本地模型");
        if (analysis::sha256(target) == expectedHash) {
            if (partial.existsAsFile()) partial.deleteFile();
            return complete(true);
        }
        need(target.deleteFile(), "无法移除未通过校验的模型文件");
    }

    if (partial.existsAsFile() && partial.getSize() > total)
        need(partial.deleteFile(), "无法移除过大的模型临时文件");
    int64 received = partial.existsAsFile() ? partial.getSize() : 0;
    if (received == total && analysis::sha256(partial) != expectedHash) {
        need(partial.deleteFile(), "无法移除未通过校验的模型临时文件");
        received = 0;
    }
    if (received < total) {
        String address = model["url"].toString();
        need(address.startsWith("https://"), "分离模型下载地址无效");
#if AFM_STEMS_TESTS
        const auto fixture = SystemStats::getEnvironmentVariable("AFM_STEMS_TEST_DOWNLOAD_URL", "");
        if (fixture.isNotEmpty()) {
            const URL testUrl(fixture);
            need(fixture.startsWith("http://127.0.0.1:") && testUrl.getDomain() == "127.0.0.1"
                && testUrl.getPort() > 0, "分离模型测试地址无效");
            address = fixture;
        }
#endif
        WebInputStream incoming(URL(address), false);
        String headers = "Accept-Encoding: identity\r\n";
        if (received > 0) headers += "Range: bytes=" + String(received) + "-\r\n";
        incoming.withConnectionTimeout(15000).withNumRedirectsToFollow(8).withExtraHeaders(headers);
        publish(received, "downloading", "正在连接分离模型下载");
        need(incoming.connect(nullptr), "无法连接分离模型下载");
        const int status = incoming.getStatusCode();
        if (status == 200) received = 0; // A server may ignore Range and return the entire asset.
        else if (status == 206 && received > 0) {
            auto headers = incoming.getResponseHeaders();
            headers.setIgnoresCase(true);
            const auto expected = "bytes " + String(received) + "-" + String(total - 1) + "/" + String(total);
            need(headers.getValue("Content-Range", {}).trim() == expected, "模型下载的续传范围无效");
        } else {
            if (status == 416) partial.deleteFile(); // The next explicit attempt starts at zero.
            analysis::need(false, String::fromUTF8("模型下载请求失败，HTTP ") + String(status));
        }
        const int64 advertised = incoming.getTotalLength();
        need(advertised < 0 || advertised == total - received, "模型下载长度与清单不符");
        auto output = partial.createOutputStream();
        need(output && output->setPosition(received) && output->truncate().wasOk(), "无法写入分离模型临时文件");
        publish(received, "downloading", "正在下载分离模型");
        auto lastUpdate = Clock::now();
        std::array<char, 64 * 1024> buffer{};
        while (received < total) {
            const int requested = (int)std::min<int64>((int64)buffer.size(), total - received);
            const int length = incoming.read(buffer.data(), requested);
            need(length > 0 && length <= requested, "模型下载已中断，可重新发起以续传");
            need(output->write(buffer.data(), (size_t)length), "无法保存模型下载数据");
            received += length;
            if (Clock::now() - lastUpdate >= std::chrono::milliseconds(150)) {
                publish(received, "downloading", "正在下载分离模型");
                lastUpdate = Clock::now();
            }
        }
        output->flush();
        need(output->getStatus().wasOk(), "无法完成分离模型文件写入");
    }

    publish(total, "verifying", "正在校验分离模型");
    if (!modelPresent(partial, model) || analysis::sha256(partial) != expectedHash) {
        partial.deleteFile();
        need(false, "模型下载 SHA-256 校验失败");
    }
    progress(.99, String::fromUTF8("正在保存已校验模型"));
    need(partial.replaceFileIn(target), "无法保存已校验的分离模型");
    return complete(false);
}

var separateFile(const var& config, const File& application, const analysis::Progress& progress) {
    const auto began = Clock::now();
    const File input(config["path"].toString()), directory(config["outputDirectory"].toString());
    const auto scratch = directory.getSiblingFile("streaming");
    need(scratch.createDirectory().wasOk(), "无法创建流式音轨目录");
    const int rate = (int)config["sampleRate"], channels = (int)config["channels"], count = (int)config["frames"];
    WaveReader original(input, channels, (int64)config["firstFrame"], count);
    need(original.rate == rate, "音频采样率不匹配");
    const String explicitModel = config["modelId"].toString();
    const String modelId = explicitModel.isNotEmpty() ? explicitModel
        : config["quality"].toString() == "high" ? "scnet-large" : "scnet";
    const bool vocalModel = modelId == "kim-mel-roformer";
    const int firstStem = vocalModel ? 3 : 0;
    const String mode = config["mode"].toString();
    need(!vocalModel || mode == "vocals" || mode == "instrumental", "人声专用档支持提取人声或伴奏");
    constexpr int block = 16384;
    const int segmentSamples = vocalModel ? vocalSegmentSamples : afm::stems::segmentSamples;
    const int step = segmentSamples / (vocalModel ? 2 : 4), border = segmentSamples - step, fade = segmentSamples / 10;
    const int64 internalFrames = std::llround((double)count * sampleRate / rate);
    need(internalFrames > 0 && internalFrames <= std::numeric_limits<int>::max() - 2 * border, "音频长度超出分离范围");
    const int n = (int)internalFrames;
    const int idleThreads = std::max(1, SystemStats::getNumPhysicalCpus() - 1);
    const int liveThreads = std::min(vocalModel ? 4 : 2, idleThreads);
    bool realtime = (bool)config["realtime"];
    int64 policyRevision = 0, policyPublishedTicks = 0;
    const File control(config["controlFile"].toString());
    const auto readPolicy = [&] {
        if (control.existsAsFile()) {
            const auto state = JSON::parse(control);
            if (state.isObject() && state.hasProperty("realtime")) {
                realtime = (bool)state["realtime"];
                policyRevision = (int64)state["revision"];
                policyPublishedTicks = (int64)state["publishedTicks"];
            }
        }
        need(SetPriorityClass(GetCurrentProcess(), realtime ? BELOW_NORMAL_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS)
            && SetThreadPriority(GetCurrentThread(), realtime ? THREAD_PRIORITY_BELOW_NORMAL : THREAD_PRIORITY_NORMAL), "无法应用分离线程优先级");
        return realtime ? liveThreads : idleThreads;
    };
    progress(.02, String::fromUTF8("校验并加载音轨分离模型"));
    const auto provider = SystemStats::getEnvironmentVariable("AFM_STEMS_PROVIDER", "auto");
    SCNet model(application, modelId, readPolicy(), provider, File(config["modelStorage"].toString()));

    // Spool the resampled input once. The second pass preserves the old global
    // mean / sample standard deviation, rather than normalizing per window.
    const File resampled = scratch.getChildFile("input-44100.wav");
    double mean = 0, squares = 0;
    {
        WaveWriter writer(resampled, sampleRate, channels); Resampler resampler(original, sampleRate);
        for (int first = 0; first < n; first += block) {
            progress(.03 + .04 * first / n, String::fromUTF8("流式准备音轨"));
            const auto samples = resampler.read(first, std::min(block, n - first));
            if (!vocalModel)
                for (size_t i = 0; i < samples[0].size(); ++i) mean += (samples[0][i] + samples[(size_t)(channels - 1)][i]) * .5;
            writer.write(samples);
        }
    }
    mean /= n;
    WaveReader audio(resampled, channels);
    for (int first = 0; !vocalModel && first < n; first += block) {
        progress(.07 + .01 * first / n, String::fromUTF8("计算全片段归一化"));
        const auto samples = audio.read(first, std::min(block, n - first));
        for (size_t i = 0; i < samples[0].size(); ++i) {
            const double d = (samples[0][i] + samples[(size_t)(channels - 1)][i]) * .5 - mean;
            squares += d * d;
        }
    }
    const double deviation = vocalModel ? 1.0 : std::sqrt(squares / std::max(1, n - 1)) + 1e-8;
    const bool wide = n > 2 * border;
    const int length = n + (wide ? 2 * border : 0);
    std::vector<int> starts;
    if (vocalModel) {
        // Match the reference's half-window stride. Chunks starting entirely
        // in the right-hand reflection have no samples in the visible clip.
        for (int64 i = 0; i < n + (wide ? border : 0); i += step) starts.push_back((int)i);
    } else {
        for (int i = 0;; i += step) { starts.push_back(i); if ((int64)i + segmentSamples >= length) break; }
    }
    std::array<std::unique_ptr<WaveWriter>, 4> spool;
    for (int s = firstStem; s < 4; ++s) spool[(size_t)s] = std::make_unique<WaveWriter>(scratch.getChildFile(String(s) + ".wav"), sampleRate, channels);
    std::array<std::vector<std::vector<double>>, 4> sums;
    for (int s = firstStem; s < 4; ++s)
        sums[(size_t)s] = std::vector<std::vector<double>>((size_t)channels, std::vector<double>(segmentSamples));
    std::vector<double> weights(segmentSamples);
    int produced = 0;
    Array<var> executionSegments, policyHistory;
    int activeSegment = 0;
    String phase = "preparing";
    bool restartedOnCpu = false;
    bool gpuAttempt = model.executionInfo()["provider"].toString() == "DmlExecutionProvider";
    std::vector<double> times;
    const File execution = directory.getSiblingFile("execution.json");
    const auto publishExecution = [&](int completed) {
        auto info = model.executionInfo(); auto* o = info.getDynamicObject();
        double average = vocalModel ? 8.0 : modelId == "scnet" ? .8 : 2.3;
        if (!times.empty()) {
            const auto from = times.size() > 3 ? times.size() - 3 : 0;
            average = std::accumulate(times.begin() + (ptrdiff_t)from, times.end(), 0.) / (times.size() - from);
        }
        o->setProperty("realtime", realtime); o->setProperty("completedSegments", completed);
        o->setProperty("activeSegment", activeSegment); o->setProperty("phase", phase);
        o->setProperty("policyRevision", policyRevision); o->setProperty("policyHistory", policyHistory);
        o->setProperty("restartedOnCpu", restartedOnCpu);
        o->setProperty("totalSegments", (int)starts.size());
        o->setProperty("remainingSeconds", average * (starts.size() - completed) + 1.5);
        o->setProperty("updatedAtMs", Time::currentTimeMillis());
        atomicJson(execution, info);
    };
    publishExecution(0);
    for (size_t k = 0; k < starts.size();) {
        const auto boundaryTicks = Time::getHighResolutionTicks();
        model.setThreads(readPolicy());
        activeSegment = (int)k + 1; phase = "segment";
        auto info = model.executionInfo(); info.getDynamicObject()->setProperty("segment", (int)k + 1);
        info.getDynamicObject()->setProperty("realtime", realtime);
        info.getDynamicObject()->setProperty("boundaryTicks", boundaryTicks);
        info.getDynamicObject()->setProperty("policyRevision", policyRevision);
        info.getDynamicObject()->setProperty("policyPublishedTicks", policyPublishedTicks);
        info.getDynamicObject()->setProperty("attempt", restartedOnCpu ? 2 : 1);
        executionSegments.add(info);
        policyHistory.add(info);
        publishExecution((int)k);
        const auto segmentBegan = Clock::now();
        progress(.08 + .79 * k / starts.size(), String::fromUTF8("正在分离音轨（") + String((int)k + 1) + "/" + String((int)starts.size()) + String::fromUTF8("）"));
        const int start = starts[k], valid = std::min(segmentSamples, length - start);
        const auto context = audio.read(start - (wide ? border : 0), valid);
        Stereo segment;
        for (int c = 0; c < 2; ++c) {
            auto& target = segment[(size_t)c]; target.resize(segmentSamples);
            for (int j = 0; j < segmentSamples; ++j) {
                if (j >= valid && valid <= segmentSamples / 2) { target[(size_t)j] = 0; continue; }
                const int at = j < valid ? j : reflect(j, valid);
                target[(size_t)j] = (float)((context[(size_t)std::min(c, channels - 1)][(size_t)at] - mean) / deviation);
            }
        }
        const auto output = model.segment(segment, [&](double p, const String& m) {
            // Publish the selected provider at inference entry and immediately
            // after a GPU failure, before the CPU retry starts.
            if (p < 1) { phase = "inference"; publishExecution((int)k); }
            progress(.08 + .79 * (k + p) / starts.size(), m);
        });
        if (gpuAttempt && model.executionInfo()["provider"].toString() == "CPUExecutionProvider") {
            gpuAttempt = false;
            if (k > 0) {
                // Earlier GPU segments differ numerically from CPU. Rebuild
                // every output on CPU so the complete files have CPU parity.
                spool = {};
                for (int s = firstStem; s < 4; ++s)
                    spool[(size_t)s] = std::make_unique<WaveWriter>(scratch.getChildFile(String(s) + ".wav"), sampleRate, channels);
                for (auto& stem : sums) for (auto& channel : stem) std::fill(channel.begin(), channel.end(), 0.);
                std::fill(weights.begin(), weights.end(), 0.);
                produced = 0; k = 0; times.clear(); executionSegments.clear();
                restartedOnCpu = true; activeSegment = 0; phase = "restarting";
                publishExecution(0);
                progress(.08, String::fromUTF8("已改用 CPU，正在重新生成完整音轨"));
                continue;
            }
            auto effective = model.executionInfo();
            for (const auto& key : {"segment", "realtime", "boundaryTicks", "policyRevision", "policyPublishedTicks", "attempt"})
                effective.getDynamicObject()->setProperty(key, info[key]);
            executionSegments.set((int)k, effective);
        }
        for (int j = 0; j < valid; ++j) {
            const int dest = start + j - (wide ? border : 0); if (dest < 0 || dest >= n) continue;
            double w = 1;
            if (k > 0 && j < fade) w = (double)j / (fade - 1);
            if (k + 1 < starts.size() && j >= segmentSamples - fade) w = std::min(w, (double)(segmentSamples - 1 - j) / (fade - 1));
            const auto at = (size_t)(dest % segmentSamples); weights[at] += w;
            for (int s = firstStem; s < 4; ++s) for (int c = 0; c < channels; ++c) {
                double value = output[(size_t)s][(size_t)c][(size_t)j];
                if (channels == 1) value = .5 * (value + output[(size_t)s][1][(size_t)j]);
                sums[(size_t)s][(size_t)c][at] += value * w;
            }
        }
        // Only the prefix preceding the next window can no longer change.
        const int until = k + 1 == starts.size() ? n : jlimit(0, n, starts[k + 1] - (wide ? border : 0));
        while (produced < until) {
            const int size = std::min(block, until - produced);
            for (int s = firstStem; s < 4; ++s) {
                Channels samples((size_t)channels, std::vector<float>((size_t)size));
                for (int i = 0; i < size; ++i) {
                    const auto at = (size_t)((produced + i) % segmentSamples);
                    need(weights[at] > 0, "音轨分段出现空隙");
                    for (int c = 0; c < channels; ++c) {
                        samples[(size_t)c][(size_t)i] = (float)(sums[(size_t)s][(size_t)c][at] * deviation / weights[at]);
                        sums[(size_t)s][(size_t)c][at] = 0;
                    }
                }
                spool[(size_t)s]->write(samples);
            }
            for (int i = 0; i < size; ++i) weights[(size_t)((produced + i) % segmentSamples)] = 0;
            produced += size;
        }
        times.push_back(std::chrono::duration<double>(Clock::now() - segmentBegan).count());
        phase = "completed";
        publishExecution((int)k + 1);
        ++k;
    }
    spool = {}; sums = {}; weights.clear();

    std::array<std::unique_ptr<WaveReader>, 4> readers;
    std::array<std::unique_ptr<Resampler>, 4> resamplers;
    for (int s = firstStem; s < 4; ++s) {
        readers[(size_t)s] = std::make_unique<WaveReader>(scratch.getChildFile(String(s) + ".wav"), channels);
        resamplers[(size_t)s] = std::make_unique<Resampler>(*readers[(size_t)s], rate);
    }
    const bool lossless = (bool)config["lossless"];
    const StringArray names = mode == "four" ? StringArray{"vocals", "drums", "bass", "other"}
        : mode == "vocals" ? StringArray{"vocals", "instrumental"} : StringArray{"instrumental"};
    std::vector<std::unique_ptr<WaveWriter>> writers;
    Array<var> files;
    for (const auto& name : names) {
        const File file = directory.getChildFile(name + ".wav");
        writers.push_back(std::make_unique<WaveWriter>(file, rate, channels));
        files.add(record({{"stem", name}, {"fileName", file.getFileName()}, {"frames", count}, {"channels", channels}, {"sampleRate", rate}}));
    }
    double error = 0, residualPower = 0;
    const auto writeBegan = Clock::now();
    for (int first = 0; first < count; first += block) {
        progress(.88 + .11 * first / count, String::fromUTF8("流式重采样与保存音轨"));
        const int size = std::min(block, count - first);
        const auto source = original.read(first, size);
        if (vocalModel) {
            const auto vocals = resamplers[3]->read(first, size);
            Channels accompaniment = source;
            for (int c = 0; c < channels; ++c) for (int i = 0; i < size; ++i) {
                const auto ch = (size_t)c, at = (size_t)i;
                accompaniment[ch][at] = source[ch][at] - vocals[ch][at];
                const double residual = (double)source[ch][at] - vocals[ch][at] - accompaniment[ch][at];
                residualPower += residual * residual;
                error = std::max(error, std::abs(residual));
            }
            if (mode == "vocals") writers.front()->write(vocals);
            writers.back()->write(accompaniment);
            continue;
        }
        std::array<Channels, 4> separated;
        for (int s = 0; s < 4; ++s) separated[(size_t)s] = resamplers[(size_t)s]->read(first, size);
        for (int c = 0; c < channels; ++c) for (int i = 0; i < size; ++i) {
            const auto ch = (size_t)c, at = (size_t)i;
            double sum = 0; for (int s = 0; s < 4; ++s) sum += separated[(size_t)s][ch][at];
            const double residual = source[ch][at] - sum; residualPower += residual * residual;
            if (lossless) {
                separated[2][ch][at] = (float)((double)source[ch][at] - separated[0][ch][at] - separated[1][ch][at] - separated[3][ch][at]);
                sum = 0; for (int s = 0; s < 4; ++s) sum += separated[(size_t)s][ch][at];
            }
            error = std::max(error, std::abs(sum - source[ch][at]));
        }
        if (mode == "four") {
            for (int i = 0; i < 4; ++i) writers[(size_t)i]->write(separated[(size_t)std::array<int, 4>{3, 0, 1, 2}[(size_t)i]]);
        } else {
            Channels accompaniment((size_t)channels, std::vector<float>((size_t)size));
            for (int c = 0; c < channels; ++c) for (int i = 0; i < size; ++i) {
                const auto ch = (size_t)c, at = (size_t)i;
                accompaniment[ch][at] = lossless ? source[ch][at] - separated[3][ch][at]
                    : separated[0][ch][at] + separated[1][ch][at] + separated[2][ch][at];
            }
            if (mode == "vocals") writers[0]->write(separated[3]);
            writers.back()->write(accompaniment);
        }
    }
    if (lossless) need(error <= 1e-6, "音轨无损重建校验失败");
    writers.clear();
    Array<var> segmentTimes; for (const auto value : times) segmentTimes.add(value);
    PROCESS_MEMORY_COUNTERS_EX memory{}; memory.cb = sizeof(memory);
    need(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory)), "无法读取内存指标");
    return record({{"ok", true}, {"files", files}, {"model", modelId}, {"tier", config["tier"]}, {"segments", (int)starts.size()},
        {"sampleRate", rate}, {"frames", count}, {"channels", channels}, {"lossless", lossless},
        {"maximumReconstructionError", error}, {"residualRmsDbfs", 20 * std::log10(std::max(1e-30, std::sqrt(residualPower / ((double)count * channels))))},
        {"execution", model.executionInfo()}, {"executionSegments", executionSegments}, {"segmentSeconds", segmentTimes},
        {"policyHistory", policyHistory}, {"restartedOnCpu", restartedOnCpu},
        {"normalizationMean", mean}, {"normalizationDeviation", deviation}, {"streaming", true}, {"overlapBufferFrames", segmentSamples},
        {"inferenceSeconds", model.inferenceSeconds}, {"stftSeconds", model.stftSeconds}, {"istftSeconds", model.istftSeconds},
        {"writeSeconds", std::chrono::duration<double>(Clock::now() - writeBegan).count()},
        {"peakWorkingSetBytes", (int64)memory.PeakWorkingSetSize}, {"peakCommitBytes", (int64)memory.PeakPagefileUsage},
        {"processingSeconds", std::chrono::duration<double>(Clock::now() - began).count()}});
}
}
