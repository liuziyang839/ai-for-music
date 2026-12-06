#include "MixAssistantDSP.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>

namespace afm::mix {
namespace {

constexpr double kEps = 1.0e-12;
constexpr double kFloorDb = -120.0;

struct BandRange {
    double lowHz;
    double highHz;
    double centerHz;
    const char* nameZh;
};

constexpr std::array<BandRange, kSpectralBandCount> kBands{{
    {20.0, 60.0, 38.0, "超低频 (20-60 Hz)"},
    {60.0, 160.0, 100.0, "低频 (60-160 Hz)"},
    {160.0, 500.0, 280.0, "中低频 (160-500 Hz)"},
    {500.0, 2000.0, 1000.0, "中频 (0.5-2 kHz)"},
    {2000.0, 6000.0, 3500.0, "临场频段 (2-6 kHz)"},
    {6000.0, 18000.0, 10000.0, "空气频段 (6-18 kHz)"}
}};

double toDbPower(double power) noexcept {
    return power > kEps ? 10.0 * std::log10(power) : kFloorDb;
}

double toDbAmp(double amp) noexcept {
    return amp > 1.0e-6 ? 20.0 * std::log10(amp) : kFloorDb;
}

double toLufs(double kWeightedEnergy) noexcept {
    return kWeightedEnergy > kEps ? -0.691 + 10.0 * std::log10(kWeightedEnergy) : kFloorDb;
}

float dbToGain(double db) noexcept {
    if (db <= -100.0) return 0.0f;
    return (float)std::pow(10.0, db / 20.0);
}

double sanitize(double value, double fallback = 0.0) noexcept {
    return std::isfinite(value) ? value : fallback;
}

struct BiquadCoeffs {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
};

struct BiquadState {
    double z1 = 0, z2 = 0;
    void reset() noexcept { z1 = z2 = 0; }
    double process(double x, const BiquadCoeffs& c) noexcept {
        const double y = c.b0 * x + z1;
        z1 = c.b1 * x - c.a1 * y + z2;
        z2 = c.b2 * x - c.a2 * y;
        return y;
    }
};

struct KWeightFilter {
    BiquadCoeffs shelf, highpass;
    std::array<BiquadState, 2> shelfState{}, hpState{};

    void prepare(double sampleRate) noexcept {
        sampleRate = std::max(8000.0, sampleRate);
        const double k = std::tan(juce::MathConstants<double>::pi * 1681.974450955533 / sampleRate);
        const double vh = std::pow(10.0, 3.999843853973347 / 20.0);
        const double vb = std::pow(vh, 0.4996667741545416);
        const double q = 0.7071752369554196;
        const double den = 1.0 + k / q + k * k;
        shelf = {(vh + vb * k / q + k * k) / den, 2.0 * (k * k - vh) / den,
                 (vh - vb * k / q + k * k) / den, 2.0 * (k * k - 1.0) / den, (1.0 - k / q + k * k) / den};

        const double h = std::tan(juce::MathConstants<double>::pi * 38.13547087602444 / sampleRate);
        const double hq = 0.5003270373238773;
        const double hden = 1.0 + h / hq + h * h;
        highpass = {1.0 / hden, -2.0 / hden, 1.0 / hden, 2.0 * (h * h - 1.0) / hden, (1.0 - h / hq + h * h) / hden};
        for (auto& s : shelfState) s.reset();
        for (auto& s : hpState) s.reset();
    }

    double process(int ch, double x) noexcept {
        return hpState[(size_t)ch].process(shelfState[(size_t)ch].process(x, shelf), highpass);
    }
};

BiquadCoeffs makeLowpass(double sampleRate, double cutoffHz, double q = 0.70710678) noexcept {
    cutoffHz = juce::jlimit(10.0, sampleRate * 0.45, cutoffHz);
    const double w = juce::MathConstants<double>::twoPi * cutoffHz / sampleRate;
    const double c = std::cos(w), s = std::sin(w), alpha = s / (2.0 * q);
    const double a0 = 1.0 + alpha;
    return {((1.0 - c) * 0.5) / a0, (1.0 - c) / a0, ((1.0 - c) * 0.5) / a0, (-2.0 * c) / a0, (1.0 - alpha) / a0};
}

BiquadCoeffs makeHighpass(double sampleRate, double cutoffHz, double q = 0.70710678) noexcept {
    cutoffHz = juce::jlimit(10.0, sampleRate * 0.45, cutoffHz);
    const double w = juce::MathConstants<double>::twoPi * cutoffHz / sampleRate;
    const double c = std::cos(w), s = std::sin(w), alpha = s / (2.0 * q);
    const double a0 = 1.0 + alpha;
    return {((1.0 + c) * 0.5) / a0, -(1.0 + c) / a0, ((1.0 + c) * 0.5) / a0, (-2.0 * c) / a0, (1.0 - alpha) / a0};
}

void ensureStereo(const juce::AudioBuffer<float>& src, juce::AudioBuffer<float>& dst) {
    const int n = src.getNumSamples();
    dst.setSize(2, n, false, false, true);
    if (n == 0 || src.getNumChannels() == 0) {
        dst.clear();
        return;
    }
    dst.copyFrom(0, 0, src, 0, 0, n);
    dst.copyFrom(1, 0, src, src.getNumChannels() > 1 ? 1 : 0, 0, n);
}

juce::AudioBuffer<float> sliceSegments(const juce::AudioBuffer<float>& src, double sampleRate,
                                       const std::vector<AnalysisSegment>& segments, const juce::String& kind) {
    int totalFrames = 0;
    const int maxFrames = src.getNumSamples();
    std::vector<std::pair<int, int>> spans;
    for (const auto& seg : segments) {
        if (seg.kind != kind) continue;
        const int a = juce::jlimit(0, maxFrames, (int)std::llround(seg.startSeconds * sampleRate));
        const int b = juce::jlimit(a, maxFrames, (int)std::llround(seg.endSeconds * sampleRate));
        if (b > a) {
            spans.emplace_back(a, b - a);
            totalFrames += (b - a);
        }
    }
    if (totalFrames <= 0) {
        juce::AudioBuffer<float> copy;
        ensureStereo(src, copy);
        return copy;
    }
    juce::AudioBuffer<float> out(2, totalFrames);
    const int fade = std::min(64, totalFrames / 8);
    int cursor = 0;
    for (size_t s = 0; s < spans.size(); ++s) {
        const auto [start, len] = spans[s];
        for (int c = 0; c < 2; ++c) {
            const int srcCh = std::min(c, std::max(0, src.getNumChannels() - 1));
            if (src.getNumChannels() > 0) out.copyFrom(c, cursor, src, srcCh, start, len);
            else out.clear(c, cursor, len);
            if (s > 0 && fade > 0 && len > fade * 2) {
                for (int i = 0; i < fade; ++i) {
                    const float w = (float)i / (float)fade;
                    out.setSample(c, cursor + i, out.getSample(c, cursor + i) * w);
                }
            }
            if (s + 1 < spans.size() && fade > 0 && len > fade * 2) {
                for (int i = 0; i < fade; ++i) {
                    const float w = (float)(fade - i) / (float)fade;
                    out.setSample(c, cursor + len - fade + i, out.getSample(c, cursor + len - fade + i) * w);
                }
            }
        }
        cursor += len;
    }
    return out;
}

int rolePriority(TrackRole role) noexcept {
    switch (role) {
        case TrackRole::vocal: return 100;
        case TrackRole::kick: return 92;
        case TrackRole::snare: return 82;
        case TrackRole::bass: return 76;
        case TrackRole::synth: return 62;
        case TrackRole::guitar: return 60;
        case TrackRole::keys: return 58;
        case TrackRole::drums: return 55;
        case TrackRole::bus: return 50;
        case TrackRole::pad: return 35;
        case TrackRole::fx: return 20;
        default: return 45;
    }
}

struct StyleTarget {
    std::array<double, kSpectralBandCount> bandRelDb;
    double crestTargetDb;
    double sideToMidTargetDb;
    double lraTargetLu;
};

StyleTarget targetForGoal(MixGoal goal) noexcept {
    // Normalized 6-band relative targets (sum of linear powers ~ 1.0 -> around -6..-18 dB per band)
    switch (goal) {
        case MixGoal::vocalFocus:
            return {{-15.0, -7.5, -8.5, -5.2, -7.2, -13.5}, 11.5, -9.5, 6.5};
        case MixGoal::bright:
            return {{-15.0, -7.8, -8.8, -6.2, -6.5, -10.8}, 12.0, -8.5, 7.0};
        case MixGoal::warm:
            return {{-13.5, -5.8, -6.8, -6.5, -9.5, -15.5}, 11.5, -9.5, 6.5};
        case MixGoal::punchy:
            return {{-12.8, -5.8, -8.8, -6.5, -7.5, -13.5}, 13.5, -9.5, 7.5};
        case MixGoal::wide:
            return {{-14.5, -7.0, -8.0, -6.2, -7.5, -12.0}, 12.0, -6.0, 7.5};
        case MixGoal::balanced:
        default:
            return {{-14.2, -6.8, -7.8, -6.0, -8.0, -13.2}, 12.0, -8.8, 7.0};
    }
}

void applyFaderPanPolarity(juce::AudioBuffer<float>& buffer, double gainDb, double pan, bool polarityInverted) noexcept {
    const int n = buffer.getNumSamples();
    if (n <= 0) return;
    const float g = dbToGain(gainDb) * (polarityInverted ? -1.0f : 1.0f);
    // Match Tracktion's default linear/sin-cos stereo balance behavior cleanly:
    const float p = juce::jlimit(-1.0f, 1.0f, (float)pan);
    const float leftGain = g * (p <= 0.0f ? 1.0f : (1.0f - p));
    const float rightGain = g * (p >= 0.0f ? 1.0f : (1.0f + p));
    buffer.applyGain(0, 0, n, leftGain);
    if (buffer.getNumChannels() > 1) buffer.applyGain(1, 0, n, rightGain);
}

void setEqBand(builtin::AnalysisValues& eq, int bandIdx, bool enabled, int type, float freqHz,
               float gainDb, float q, float slopeDbOct = 12.0f, int channel = 0) noexcept {
    if (bandIdx < 0 || bandIdx >= builtin::eqBands) return;
    const size_t base = (size_t)(bandIdx * builtin::eqBandParameters);
    eq[base + builtin::eqEnabled] = enabled ? 1.0f : 0.0f;
    eq[base + builtin::eqType] = (float)type;
    eq[base + builtin::eqFrequency] = freqHz;
    eq[base + builtin::eqGain] = gainDb;
    eq[base + builtin::eqQ] = q;
    eq[base + builtin::eqSlope] = slopeDbOct;
    eq[base + builtin::eqChannel] = (float)channel;
    eq[base + builtin::eqSolo] = 0.0f;
}

int findFreeEqBand(const builtin::AnalysisValues& eq, int startFrom = 0) noexcept {
    for (int b = std::max(0, startFrom); b < builtin::eqBands; ++b) {
        if (eq[(size_t)(b * builtin::eqBandParameters + builtin::eqEnabled)] < 0.5f) return b;
    }
    return -1;
}

} // namespace

const char* roleId(TrackRole role) noexcept {
    switch (role) {
        case TrackRole::vocal: return "vocal";
        case TrackRole::kick: return "kick";
        case TrackRole::bass: return "bass";
        case TrackRole::snare: return "snare";
        case TrackRole::drums: return "drums";
        case TrackRole::keys: return "keys";
        case TrackRole::guitar: return "guitar";
        case TrackRole::pad: return "pad";
        case TrackRole::synth: return "synth";
        case TrackRole::fx: return "fx";
        case TrackRole::bus: return "bus";
        case TrackRole::master: return "master";
        case TrackRole::autoDetect:
        default: return "auto";
    }
}

const char* roleDisplayName(TrackRole role) noexcept {
    switch (role) {
        case TrackRole::vocal: return "主唱/人声";
        case TrackRole::kick: return "底鼓";
        case TrackRole::bass: return "贝斯/808";
        case TrackRole::snare: return "军鼓";
        case TrackRole::drums: return "套鼓/打击乐";
        case TrackRole::keys: return "键盘/钢琴";
        case TrackRole::guitar: return "吉他";
        case TrackRole::pad: return "铺底/弦乐";
        case TrackRole::synth: return "合成器/主音";
        case TrackRole::fx: return "氛围/效果";
        case TrackRole::bus: return "编组母线";
        case TrackRole::master: return "总输出母线";
        case TrackRole::autoDetect:
        default: return "自动识别";
    }
}

TrackRole parseRole(const juce::String& text) {
    const auto t = text.trim().toLowerCase();
    if (t.isEmpty() || t == "auto") return TrackRole::autoDetect;
    if (t == "vocal" || t == "vocals" || t == "vox" || t == "lead_vocal" || t == "backing_vocal") return TrackRole::vocal;
    if (t == "kick" || t == "bd") return TrackRole::kick;
    if (t == "bass" || t == "808" || t == "sub") return TrackRole::bass;
    if (t == "snare" || t == "sd") return TrackRole::snare;
    if (t == "drums" || t == "drum" || t == "percussion") return TrackRole::drums;
    if (t == "keys" || t == "keyboard" || t == "piano") return TrackRole::keys;
    if (t == "guitar" || t == "gtr") return TrackRole::guitar;
    if (t == "pad" || t == "pads" || t == "strings" || t == "pad_keys") return TrackRole::pad;
    if (t == "synth" || t == "lead" || t == "lead_instrument") return TrackRole::synth;
    if (t == "fx" || t == "sfx" || t == "return") return TrackRole::fx;
    if (t == "bus" || t == "group") return TrackRole::bus;
    if (t == "master") return TrackRole::master;
    throw std::runtime_error("Unknown track role: " + text.toStdString());
}

const char* goalId(MixGoal goal) noexcept {
    switch (goal) {
        case MixGoal::vocalFocus: return "vocal_focus";
        case MixGoal::bright: return "bright";
        case MixGoal::warm: return "warm";
        case MixGoal::punchy: return "punchy";
        case MixGoal::wide: return "wide";
        case MixGoal::balanced:
        default: return "balanced";
    }
}

const char* goalDisplayName(MixGoal goal) noexcept {
    switch (goal) {
        case MixGoal::vocalFocus: return "人声突出";
        case MixGoal::bright: return "明亮清晰";
        case MixGoal::warm: return "温暖饱满";
        case MixGoal::punchy: return "紧凑有力";
        case MixGoal::wide: return "宽广空间";
        case MixGoal::balanced:
        default: return "均衡通透";
    }
}

MixGoal parseGoal(const juce::String& text) {
    const auto t = text.trim().toLowerCase();
    if (t.isEmpty() || t == "balanced") return MixGoal::balanced;
    if (t == "vocal_focus" || t == "vocal_forward" || t == "vocal") return MixGoal::vocalFocus;
    if (t == "bright") return MixGoal::bright;
    if (t == "warm") return MixGoal::warm;
    if (t == "punchy" || t == "tight") return MixGoal::punchy;
    if (t == "wide") return MixGoal::wide;
    throw std::runtime_error("Unknown mix goal: " + text.toStdString());
}

TrackMetrics measureAudio(const juce::AudioBuffer<float>& inputBuffer, double sampleRate, bool findResonances) {
    TrackMetrics m;
    sampleRate = std::max(8000.0, sampleRate);
    const int n = inputBuffer.getNumSamples();
    if (n <= 0 || inputBuffer.getNumChannels() <= 0) return m;
    m.durationSeconds = (double)n / sampleRate;

    const float* left = inputBuffer.getReadPointer(0);
    const float* right = inputBuffer.getNumChannels() > 1 ? inputBuffer.getReadPointer(1) : left;

    KWeightFilter kFilter;
    kFilter.prepare(sampleRate);
    builtin::TruePeakDetector tpDetector;
    tpDetector.reset();

    BiquadCoeffs lowLp = makeLowpass(sampleRate, 120.0);
    BiquadState lowStateL{}, lowStateR{};

    const int packetFrames = std::max(1, (int)std::lround(sampleRate * 0.01)); // 10 ms packets
    std::vector<double> packetKPower;
    packetKPower.reserve((size_t)(n / packetFrames + 2));

    double curPacketEnergy = 0.0;
    int curPacketCount = 0;
    double totalKPower = 0.0;
    float maxTruePeak = 0.0f;
    float maxSamplePeak = 0.0f;
    double dcSum = 0.0;
    int clipped = 0;

    double midEnergy = 0.0, sideEnergy = 0.0;
    double leftEnergy = 0.0, rightEnergy = 0.0, lrCross = 0.0;
    double lowL2 = 0.0, lowR2 = 0.0, lowCross = 0.0, lowMonoSum2 = 0.0;

    // 40ms frames for active RMS / duty cycle / noise floor
    const int rmsFrameLen = std::max(1, (int)std::lround(sampleRate * 0.04));
    std::vector<double> framePowers;
    framePowers.reserve((size_t)(n / rmsFrameLen + 2));
    double curFramePower = 0.0;
    int curFrameCount = 0;

    for (int i = 0; i < n; ++i) {
        const float sl = std::isfinite(left[i]) ? left[i] : 0.0f;
        const float sr = std::isfinite(right[i]) ? right[i] : 0.0f;

        const float absL = std::abs(sl), absR = std::abs(sr);
        maxSamplePeak = std::max(maxSamplePeak, std::max(absL, absR));
        if (absL >= 0.9999f || absR >= 0.9999f) ++clipped;
        dcSum += 0.5 * ((double)sl + (double)sr);

        maxTruePeak = std::max(maxTruePeak, tpDetector.process(0, sl).peak);
        maxTruePeak = std::max(maxTruePeak, tpDetector.process(1, sr).peak);

        const double kwL = kFilter.process(0, (double)sl);
        const double kwR = kFilter.process(1, (double)sr);
        const double kwSum = kwL * kwL + kwR * kwR;
        curPacketEnergy += kwSum;
        totalKPower += kwSum;
        if (++curPacketCount == packetFrames) {
            packetKPower.push_back(curPacketEnergy / (double)packetFrames);
            curPacketEnergy = 0.0;
            curPacketCount = 0;
        }

        const double power = 0.5 * ((double)sl * sl + (double)sr * sr);
        curFramePower += power;
        if (++curFrameCount == rmsFrameLen) {
            framePowers.push_back(curFramePower / (double)rmsFrameLen);
            curFramePower = 0.0;
            curFrameCount = 0;
        }

        const double mid = ((double)sl + (double)sr) * 0.7071067811865475;
        const double side = ((double)sl - (double)sr) * 0.7071067811865475;
        midEnergy += mid * mid;
        sideEnergy += side * side;
        leftEnergy += (double)sl * sl;
        rightEnergy += (double)sr * sr;
        lrCross += (double)sl * sr;

        const double ll = lowStateL.process((double)sl, lowLp);
        const double lr = lowStateR.process((double)sr, lowLp);
        lowL2 += ll * ll;
        lowR2 += lr * lr;
        lowCross += ll * lr;
        const double lmono = 0.5 * (ll + lr);
        lowMonoSum2 += lmono * lmono;
    }
    if (curPacketCount > 0) packetKPower.push_back(curPacketEnergy / (double)curPacketCount);
    if (curFrameCount > 0) framePowers.push_back(curFramePower / (double)curFrameCount);

    m.dcOffset = sanitize(dcSum / (double)n);
    m.clippedSamples = clipped;
    m.samplePeakDbFs = sanitize(toDbAmp(maxSamplePeak), kFloorDb);
    m.truePeakDbTp = sanitize(toDbAmp(std::max(maxTruePeak, maxSamplePeak)), kFloorDb);

    if (maxSamplePeak < 1.0e-5f || totalKPower / (double)n < 1.0e-11) {
        m.silent = true;
        return m;
    }
    m.silent = false;

    // Active RMS, duty cycle, and noise floor
    double maxFrameDb = kFloorDb;
    std::vector<double> frameDbs;
    frameDbs.reserve(framePowers.size());
    for (const double fp : framePowers) {
        const double db = toDbPower(fp);
        frameDbs.push_back(db);
        maxFrameDb = std::max(maxFrameDb, db);
    }
    const double activeGateDb = std::max(-65.0, maxFrameDb - 32.0);
    double activePowerSum = 0.0;
    size_t activeFrames = 0;
    std::vector<double> inactiveDbs;
    for (size_t i = 0; i < framePowers.size(); ++i) {
        if (frameDbs[i] >= activeGateDb) {
            activePowerSum += framePowers[i];
            ++activeFrames;
        } else if (frameDbs[i] > -110.0) {
            inactiveDbs.push_back(frameDbs[i]);
        }
    }
    m.dutyCycle = framePowers.empty() ? 0.0 : (double)activeFrames / (double)framePowers.size();
    m.sparse = m.dutyCycle < 0.14;
    const double activeMeanPower = activeFrames > 0 ? activePowerSum / (double)activeFrames : totalKPower / (2.0 * n);
    m.activeRmsDbFs = sanitize(toDbPower(activeMeanPower), kFloorDb);
    m.crestFactorDb = std::max(0.0, m.samplePeakDbFs - m.activeRmsDbFs);
    if (!inactiveDbs.empty()) {
        std::sort(inactiveDbs.begin(), inactiveDbs.end());
        m.noiseFloorDbFs = inactiveDbs[inactiveDbs.size() / 2];
    }

    // BS.1770-4 Momentary (400ms = 40 packets, hop 10 packets) & Short-term (300 packets, hop 10 packets)
    std::vector<double> momentaryBlocks;
    std::vector<double> shortBlocks;
    if (packetKPower.size() >= 40) {
        for (size_t end = 40; end <= packetKPower.size(); end += 10) {
            double sum = 0.0;
            for (size_t j = end - 40; j < end; ++j) sum += packetKPower[j];
            const double mean = sum / 40.0;
            const double lufs = toLufs(mean);
            m.momentaryMaxLufs = std::max(m.momentaryMaxLufs, lufs);
            if (lufs >= -70.0) momentaryBlocks.push_back(mean);
        }
    }
    if (packetKPower.size() >= 300) {
        for (size_t end = 300; end <= packetKPower.size(); end += 10) {
            double sum = 0.0;
            for (size_t j = end - 300; j < end; ++j) sum += packetKPower[j];
            const double mean = sum / 300.0;
            const double lufs = toLufs(mean);
            if (lufs >= -70.0) shortBlocks.push_back(mean);
        }
    } else if (!momentaryBlocks.empty()) {
        // Fallback for clips between 0.4s and 3.0s so short phrases still have valid short-term stats
        shortBlocks = momentaryBlocks;
    }

    if (!momentaryBlocks.empty()) {
        const double absMean = std::accumulate(momentaryBlocks.begin(), momentaryBlocks.end(), 0.0) / (double)momentaryBlocks.size();
        const double relGate = absMean * 0.1; // -10 LU relative gate
        double gatedSum = 0.0;
        size_t gatedCount = 0;
        for (const double e : momentaryBlocks) {
            if (e >= relGate) {
                gatedSum += e;
                ++gatedCount;
            }
        }
        m.integratedLufs = gatedCount > 0 ? toLufs(gatedSum / (double)gatedCount) : toLufs(absMean);
    } else {
        m.integratedLufs = toLufs(totalKPower / (double)n);
        m.momentaryMaxLufs = m.integratedLufs;
    }

    if (!shortBlocks.empty()) {
        std::sort(shortBlocks.begin(), shortBlocks.end());
        const double absMean = std::accumulate(shortBlocks.begin(), shortBlocks.end(), 0.0) / (double)shortBlocks.size();
        const double relGate = absMean * 0.01; // -20 LU relative gate for LRA
        auto first = std::lower_bound(shortBlocks.begin(), shortBlocks.end(), relGate);
        const ptrdiff_t count = shortBlocks.end() - first;
        if (count > 0) {
            auto pct = [&](double q) {
                const ptrdiff_t idx = juce::jlimit<ptrdiff_t>(0, count - 1, (ptrdiff_t)std::llround((double)(count - 1) * q));
                return toLufs(*(first + idx));
            };
            m.shortTermMedianLufs = pct(0.50);
            m.shortTermP95Lufs = pct(0.95);
            m.lraLu = std::max(0.0, pct(0.95) - pct(0.10));
        }
    } else {
        m.shortTermMedianLufs = m.integratedLufs;
        m.shortTermP95Lufs = m.integratedLufs;
    }

    m.plrDb = m.integratedLufs > -115.0 ? (m.truePeakDbTp - m.integratedLufs) : 0.0;

    // Spatial & Low-frequency Mono Compatibility
    m.sideToMidDb = sanitize(10.0 * std::log10((sideEnergy + kEps) / (midEnergy + kEps)), -60.0);
    m.lrBalanceDb = sanitize(10.0 * std::log10((rightEnergy + kEps) / (leftEnergy + kEps)), 0.0);
    const double lrDen = std::sqrt(leftEnergy * rightEnergy);
    m.stereoCorrelation = lrDen > kEps ? juce::jlimit(-1.0, 1.0, lrCross / lrDen) : 1.0;

    const double lowDen = std::sqrt(lowL2 * lowR2);
    m.lowMonoCorrelation = lowDen > kEps ? juce::jlimit(-1.0, 1.0, lowCross / lowDen) : 1.0;
    const double lowIndivMean = 0.5 * (lowL2 + lowR2);
    m.lowMonoDropDb = lowIndivMean > kEps ? sanitize(10.0 * std::log10((lowMonoSum2 + kEps) / (lowIndivMean + kEps)), 0.0) : 0.0;

    // 6-band spectral distribution + per-band M/S (2048 FFT)
    constexpr int fftOrder = 11;
    constexpr int fftSize = 1 << fftOrder; // 2048
    const int hop = fftSize / 2;
    juce::dsp::FFT fft(fftOrder);
    std::vector<float> window((size_t)fftSize);
    double winNorm = 0.0;
    for (int i = 0; i < fftSize; ++i) {
        window[(size_t)i] = (float)(0.5 - 0.5 * std::cos(juce::MathConstants<double>::twoPi * i / fftSize));
        winNorm += (double)window[(size_t)i] * window[(size_t)i];
    }
    winNorm = std::max(1.0, winNorm * fftSize);

    std::array<double, kSpectralBandCount> bandMidSum{}, bandSideSum{};
    double centroidNum = 0.0, centroidDen = 0.0;
    std::vector<float> bufMid((size_t)fftSize * 2, 0.0f), bufSide((size_t)fftSize * 2, 0.0f);
    int spectralFrames = 0;

    for (int start = 0; start < n; start += hop) {
        if (start > 0 && start + fftSize > n) break;
        const int avail = std::min(fftSize, n - start);
        double frameEnergy = 0.0;
        std::fill(bufMid.begin(), bufMid.end(), 0.0f);
        std::fill(bufSide.begin(), bufSide.end(), 0.0f);
        for (int i = 0; i < avail; ++i) {
            const float sl = std::isfinite(left[start + i]) ? left[start + i] : 0.0f;
            const float sr = std::isfinite(right[start + i]) ? right[start + i] : 0.0f;
            const float mid = (sl + sr) * 0.70710678f;
            const float side = (sl - sr) * 0.70710678f;
            frameEnergy += 0.5 * ((double)sl * sl + (double)sr * sr);
            bufMid[(size_t)i] = mid * window[(size_t)i];
            bufSide[(size_t)i] = side * window[(size_t)i];
        }
        if (toDbPower(frameEnergy / std::max(1, avail)) < activeGateDb) continue;
        fft.performFrequencyOnlyForwardTransform(bufMid.data());
        fft.performFrequencyOnlyForwardTransform(bufSide.data());
        ++spectralFrames;

        for (int bin = 1; bin <= fftSize / 2; ++bin) {
            const double freq = (double)bin * sampleRate / (double)fftSize;
            const double pm = ((double)bufMid[(size_t)bin] * bufMid[(size_t)bin]) / winNorm;
            const double ps = ((double)bufSide[(size_t)bin] * bufSide[(size_t)bin]) / winNorm;
            const double ptot = pm + ps;
            if (freq >= 20.0 && freq <= 18000.0) {
                centroidNum += freq * ptot;
                centroidDen += ptot;
            }
            for (int b = 0; b < kSpectralBandCount; ++b) {
                if (freq >= kBands[(size_t)b].lowHz && freq < kBands[(size_t)b].highHz) {
                    bandMidSum[(size_t)b] += pm;
                    bandSideSum[(size_t)b] += ps;
                    break;
                }
            }
        }
    }

    if (spectralFrames > 0) {
        double totalBandPower = 0.0;
        for (int b = 0; b < kSpectralBandCount; ++b)
            totalBandPower += (bandMidSum[(size_t)b] + bandSideSum[(size_t)b]) / (double)spectralFrames;
        totalBandPower = std::max(totalBandPower, kEps);
        for (int b = 0; b < kSpectralBandCount; ++b) {
            const double pMid = bandMidSum[(size_t)b] / (double)spectralFrames;
            const double pSide = bandSideSum[(size_t)b] / (double)spectralFrames;
            const double pBand = pMid + pSide;
            m.bandAbsDb[(size_t)b] = sanitize(toDbPower(pBand), kFloorDb);
            m.bandRelDb[(size_t)b] = sanitize(10.0 * std::log10((pBand + kEps) / totalBandPower), -60.0);
            m.bandSideToMidDb[(size_t)b] = sanitize(10.0 * std::log10((pSide + kEps) / (pMid + kEps)), -60.0);
        }
        m.spectralCentroidHz = centroidDen > kEps ? centroidNum / centroidDen : 1000.0;

        // Linear regression of bandRelDb against log2(centerHz / 1000) for spectral tilt (dB/oct)
        double sumX = 0, sumY = 0, sumXX = 0, sumXY = 0;
        int validBands = 0;
        for (int b = 1; b < kSpectralBandCount; ++b) {
            if (m.bandAbsDb[(size_t)b] > -95.0) {
                const double x = std::log2(kBands[(size_t)b].centerHz / 1000.0);
                const double y = m.bandRelDb[(size_t)b];
                sumX += x; sumY += y; sumXX += x * x; sumXY += x * y;
                ++validBands;
            }
        }
        if (validBands >= 3) {
            const double den = validBands * sumXX - sumX * sumX;
            if (std::abs(den) > 1e-9) m.spectralTiltDbPerOct = (validBands * sumXY - sumX * sumY) / den;
        }
    }

    // Persistent Narrowband Resonance Detection (4096-pt FFT, conservative P2-3 detector)
    if (findResonances && n >= 4096) {
        constexpr int resOrder = 12;
        constexpr int resFftSize = 1 << resOrder; // 4096
        const int resHop = resFftSize / 2;
        juce::dsp::FFT resFft(resOrder);
        std::vector<float> resWin((size_t)resFftSize);
        for (int i = 0; i < resFftSize; ++i)
            resWin[(size_t)i] = (float)(0.5 - 0.5 * std::cos(juce::MathConstants<double>::twoPi * i / resFftSize));

        const int minBin = std::max(2, (int)std::ceil(180.0 * resFftSize / sampleRate));
        const int maxBin = std::min(resFftSize / 2 - 2, (int)std::floor(9000.0 * resFftSize / sampleRate));
        const int numBins = std::max(0, maxBin - minBin + 1);

        if (numBins > 8) {
            std::vector<int> persistCount((size_t)numBins, 0);
            std::vector<double> prominenceAccum((size_t)numBins, 0.0);
            std::vector<float> frameBuf((size_t)resFftSize * 2, 0.0f);
            std::vector<double> binDb((size_t)maxBin + 1, kFloorDb);
            std::vector<double> scratch;
            scratch.reserve(64);
            int activeResFrames = 0;

            for (int start = 0; start + resFftSize <= n; start += resHop) {
                double e = 0.0;
                std::fill(frameBuf.begin(), frameBuf.end(), 0.0f);
                for (int i = 0; i < resFftSize; ++i) {
                    const float mono = 0.5f * ((std::isfinite(left[start + i]) ? left[start + i] : 0.0f)
                                             + (std::isfinite(right[start + i]) ? right[start + i] : 0.0f));
                    e += (double)mono * mono;
                    frameBuf[(size_t)i] = mono * resWin[(size_t)i];
                }
                if (toDbPower(e / resFftSize) < activeGateDb) continue;
                resFft.performFrequencyOnlyForwardTransform(frameBuf.data());
                ++activeResFrames;

                for (int bin = std::max(1, minBin - 16); bin <= std::min(resFftSize / 2, maxBin + 16); ++bin) {
                    const double mag = (double)frameBuf[(size_t)bin] / (resFftSize * 0.25);
                    if (bin < (int)binDb.size()) binDb[(size_t)bin] = toDbAmp(mag);
                }

                for (int bin = minBin; bin <= maxBin; ++bin) {
                    // Local +/-0.35 octave baseline median
                    const int lo = std::max(1, (int)std::floor(bin * 0.78));
                    const int hi = std::min((int)binDb.size() - 1, (int)std::ceil(bin * 1.28));
                    const int step = std::max(1, (hi - lo) / 24);
                    scratch.clear();
                    for (int k = lo; k <= hi; k += step) {
                        if (std::abs(k - bin) <= 1) continue;
                        scratch.push_back(binDb[(size_t)k]);
                    }
                    if (scratch.size() < 4) continue;
                    std::nth_element(scratch.begin(), scratch.begin() + scratch.size() / 2, scratch.end());
                    const double baseline = scratch[scratch.size() / 2];
                    const double prom = binDb[(size_t)bin] - baseline;
                    // Local spectral maximum check + prominence threshold
                    if (prom >= 6.0 && binDb[(size_t)bin] >= binDb[(size_t)(bin - 1)]
                        && binDb[(size_t)bin] >= binDb[(size_t)(bin + 1)] && binDb[(size_t)bin] > -62.0) {
                        // Accumulate with +/-1 bin tolerance for slight frequency jitter
                        for (int nb = std::max(minBin, bin - 1); nb <= std::min(maxBin, bin + 1); ++nb) {
                            persistCount[(size_t)(nb - minBin)] += 1;
                            prominenceAccum[(size_t)(nb - minBin)] += prom;
                        }
                    }
                }
            }

            if (activeResFrames >= 4) {
                struct Cand { int bin; double persistence; double meanProm; };
                std::vector<Cand> cands;
                for (int i = 0; i < numBins; ++i) {
                    const double pers = (double)persistCount[(size_t)i] / (double)activeResFrames;
                    if (pers >= 0.48) {
                        const double meanProm = prominenceAccum[(size_t)i] / std::max(1, persistCount[(size_t)i]);
                        if (meanProm >= 6.5) cands.push_back({minBin + i, pers, meanProm});
                    }
                }
                std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
                    return a.meanProm * a.persistence > b.meanProm * b.persistence;
                });
                // Note: a pure single-tone synth/sine has ONLY one dominant fundamental and nearly empty baseline;
                // require broadband musical content (at least 3 spectral bands > -75 dB) so pure test tones/basses aren't misread as harsh resonances!
                int populatedBands = 0;
                for (int b = 1; b < kSpectralBandCount; ++b)
                    if (m.bandAbsDb[(size_t)b] > m.activeRmsDbFs - 28.0) ++populatedBands;

                if (populatedBands >= 2) {
                    for (const auto& c : cands) {
                        const double freq = (double)c.bin * sampleRate / (double)resFftSize;
                        bool tooClose = false;
                        for (const auto& existing : m.resonances) {
                            const double octDist = std::abs(std::log2(freq / existing.frequencyHz));
                            if (octDist < 0.40) { tooClose = true; break; }
                        }
                        if (tooClose) continue;
                        const double cut = -juce::jlimit(1.5, 4.2, (c.meanProm - 5.0) * 0.42);
                        const double q = juce::jlimit(3.5, 7.0, 3.5 + (c.meanProm - 6.0) * 0.25);
                        m.resonances.push_back({freq, c.meanProm, std::min(1.0, c.persistence), q, cut});
                        if (m.resonances.size() >= 2) break;
                    }
                }
            }
        }
    }

    return m;
}

std::pair<TrackRole, double> classifyTrackRole(const juce::String& name, const juce::String& kind, const TrackMetrics& metrics) {
    if (kind == "master") return {TrackRole::master, 1.0};
    if (kind == "group") return {TrackRole::bus, 0.95};
    if (kind == "return") return {TrackRole::fx, 0.95};

    const auto lower = name.trim().toLowerCase();
    auto matchAny = [&](std::initializer_list<const char*> keys) {
        for (const char* k : keys)
            if (lower.contains(juce::String::fromUTF8(k))) return true;
        return false;
    };

    if (matchAny({"vocal", "vox", "lead vox", "singer", "主唱", "人声", "女声", "男声", "和声"})) return {TrackRole::vocal, 0.92};
    if (matchAny({"kick", "bd", "bass drum", "底鼓", "大鼓"})) return {TrackRole::kick, 0.94};
    if (matchAny({"808", "bass", "sub", "贝斯", "低音"})) return {TrackRole::bass, 0.92};
    if (matchAny({"snare", "clap", "rim", "军鼓", "拍手"})) return {TrackRole::snare, 0.90};
    if (matchAny({"drum", "kit", "perc", "hat", "cymbal", "鼓", "打击"})) return {TrackRole::drums, 0.88};
    if (matchAny({"piano", "keys", "rhodes", "ep", "organ", "钢琴", "键盘", "电钢"})) return {TrackRole::keys, 0.88};
    if (matchAny({"guitar", "gtr", "acoustic", "吉他", "木吉他", "电吉他"})) return {TrackRole::guitar, 0.88};
    if (matchAny({"pad", "string", "choir", "ambient", "铺底", "弦乐", "氛围垫"})) return {TrackRole::pad, 0.88};
    if (matchAny({"synth", "lead", "arp", "pluck", "合成", "主音", "琶音"})) return {TrackRole::synth, 0.85};
    if (matchAny({"fx", "sfx", "riser", "impact", "reverb", "delay", "效果", "混响"})) return {TrackRole::fx, 0.85};

    if (metrics.silent) return {TrackRole::autoDetect, 0.20};

    // Acoustic feature fallback (low confidence, per blueprint section 5.4)
    const double lowPowerDb = std::max(metrics.bandRelDb[0], metrics.bandRelDb[1]);
    if (lowPowerDb > -3.5 && metrics.spectralCentroidHz < 260.0) {
        if (metrics.crestFactorDb >= 11.5 && metrics.dutyCycle < 0.55) return {TrackRole::kick, 0.62};
        return {TrackRole::bass, 0.60};
    }
    if (metrics.crestFactorDb >= 14.0 && metrics.spectralCentroidHz > 800.0) return {TrackRole::drums, 0.55};
    if (metrics.crestFactorDb <= 8.5 && metrics.dutyCycle >= 0.70 && metrics.sideToMidDb > -8.0) return {TrackRole::pad, 0.55};
    if (metrics.bandRelDb[3] > -5.5 && metrics.bandRelDb[4] > -9.0 && metrics.sideToMidDb < -14.0) return {TrackRole::vocal, 0.52};
    return {TrackRole::keys, 0.45};
}

std::vector<AnalysisSegment> selectRepresentativeSegments(const juce::AudioBuffer<float>& mixBuffer, double sampleRate) {
    std::vector<AnalysisSegment> out;
    sampleRate = std::max(8000.0, sampleRate);
    const int n = mixBuffer.getNumSamples();
    if (n <= 0 || mixBuffer.getNumChannels() <= 0) return out;

    const double totalSec = (double)n / sampleRate;
    if (totalSec <= 3.0) {
        const double split = std::max(0.5, totalSec * 0.65);
        out.push_back({0.0, std::min(totalSec, split), "fit", -18.0});
        if (totalSec - split >= 0.4) out.push_back({split, totalSec, "holdout", -18.0});
        else out.push_back({0.0, totalSec, "holdout", -18.0});
        return out;
    }

    const int hopSamples = std::max(1, (int)std::lround(sampleRate * 0.5)); // 0.5s grid
    const float* l = mixBuffer.getReadPointer(0);
    const float* r = mixBuffer.getNumChannels() > 1 ? mixBuffer.getReadPointer(1) : l;

    struct Block { double startSec, endSec, db; };
    std::vector<Block> blocks;
    double maxDb = kFloorDb;
    for (int pos = 0; pos < n; pos += hopSamples) {
        const int len = std::min(hopSamples, n - pos);
        if (len < hopSamples / 3) break;
        double e = 0.0;
        for (int i = 0; i < len; ++i) {
            const double sl = std::isfinite(l[pos + i]) ? l[pos + i] : 0.0;
            const double sr = std::isfinite(r[pos + i]) ? r[pos + i] : 0.0;
            e += 0.5 * (sl * sl + sr * sr);
        }
        const double db = toDbPower(e / len);
        maxDb = std::max(maxDb, db);
        blocks.push_back({(double)pos / sampleRate, (double)(pos + len) / sampleRate, db});
    }

    const double gate = std::max(-65.0, maxDb - 30.0);
    std::vector<size_t> activeIdx;
    for (size_t i = 0; i < blocks.size(); ++i)
        if (blocks[i].db >= gate) activeIdx.push_back(i);

    if (activeIdx.size() < 4) {
        const double split = totalSec * 0.65;
        out.push_back({0.0, split, "fit", maxDb});
        out.push_back({split, totalSec, "holdout", maxDb});
        return out;
    }

    const double activeSpanStart = blocks[activeIdx.front()].startSec;
    const double activeSpanEnd = blocks[activeIdx.back()].endSec;
    const double activeSpan = activeSpanEnd - activeSpanStart;

    if (activeSpan <= 14.0) {
        // Split active span into 65% fit and 35% holdout with zero overlap
        const double split = activeSpanStart + activeSpan * 0.65;
        out.push_back({activeSpanStart, split, "fit", maxDb});
        out.push_back({split, activeSpanEnd, "holdout", maxDb});
        return out;
    }

    // For longer songs (> 14s): find highest-activity 8s window as fit, and best non-overlapping 6s window as holdout
    const int fitBlocks = 16;     // 8.0s
    const int holdoutBlocks = 12; // 6.0s
    auto bestWindow = [&](int winBlocks, int excludeStart, int excludeEnd) {
        int bestAt = -1;
        double bestAvg = kFloorDb;
        for (int start = 0; start + winBlocks <= (int)blocks.size(); ++start) {
            const int end = start + winBlocks;
            if (excludeStart >= 0 && !(end <= excludeStart || start >= excludeEnd)) continue;
            double sum = 0.0;
            int activeCount = 0;
            for (int k = start; k < end; ++k) {
                sum += blocks[(size_t)k].db;
                if (blocks[(size_t)k].db >= gate) ++activeCount;
            }
            if (activeCount < (winBlocks * 3) / 4) continue;
            const double avg = sum / winBlocks;
            if (avg > bestAvg) { bestAvg = avg; bestAt = start; }
        }
        return std::make_pair(bestAt, bestAvg);
    };

    const auto [fitAt, fitDb] = bestWindow(fitBlocks, -1, -1);
    if (fitAt < 0) {
        const double split = activeSpanStart + activeSpan * 0.65;
        out.push_back({activeSpanStart, split, "fit", maxDb});
        out.push_back({split, activeSpanEnd, "holdout", maxDb});
        return out;
    }
    out.push_back({blocks[(size_t)fitAt].startSec, blocks[(size_t)(fitAt + fitBlocks - 1)].endSec, "fit", fitDb});

    const auto [holdAt, holdDb] = bestWindow(holdoutBlocks, std::max(0, fitAt - 2), fitAt + fitBlocks + 2);
    if (holdAt >= 0) {
        out.push_back({blocks[(size_t)holdAt].startSec, blocks[(size_t)(holdAt + holdoutBlocks - 1)].endSec, "holdout", holdDb});
    } else {
        // Fallback: split the fit region if rest of song is silent
        const double mid = 0.5 * (out[0].startSeconds + out[0].endSeconds);
        const double end = out[0].endSeconds;
        out[0].endSeconds = mid;
        out.push_back({mid, end, "holdout", fitDb});
    }
    return out;
}

std::vector<MaskingConflict> analyzeDirectionalMasking(
    const std::vector<const juce::AudioBuffer<float>*>& trackBuffers,
    const std::vector<juce::String>& trackIds,
    const std::vector<juce::String>& trackNames,
    const std::vector<TrackRole>& roles,
    double sampleRate) {
    std::vector<MaskingConflict> conflicts;
    const size_t numTracks = trackBuffers.size();
    if (numTracks < 2) return conflicts;

    sampleRate = std::max(8000.0, sampleRate);
    int n = 0;
    for (const auto* b : trackBuffers) if (b) n = std::max(n, b->getNumSamples());
    if (n < 2048) return conflicts;

    // 180 ms Hann window, 90 ms hop (M09 Zhao & Perez-Cota 2024)
    const int winSamples = std::max(512, (int)std::lround(sampleRate * 0.18));
    const int hopSamples = std::max(256, winSamples / 2);
    int fftOrder = 10;
    while ((1 << fftOrder) < winSamples && fftOrder < 14) ++fftOrder;
    const int fftSize = 1 << fftOrder;
    juce::dsp::FFT fft(fftOrder);

    std::vector<float> window((size_t)winSamples);
    for (int i = 0; i < winSamples; ++i)
        window[(size_t)i] = (float)(0.5 - 0.5 * std::cos(juce::MathConstants<double>::twoPi * i / winSamples));

    const int numFrames = std::max(0, (n - winSamples) / hopSamples + 1);
    if (numFrames < 2) return conflicts;

    // Precompute per-track, per-frame, per-band RMS amplitude T_k(t, b)
    std::vector<std::vector<std::array<double, kSpectralBandCount>>> trackAmps(
        numTracks, std::vector<std::array<double, kSpectralBandCount>>((size_t)numFrames));
    std::vector<std::vector<bool>> trackActive(numTracks, std::vector<bool>((size_t)numFrames, false));
    std::vector<float> fftBuf((size_t)fftSize * 2, 0.0f);

    for (size_t t = 0; t < numTracks; ++t) {
        const auto* buf = trackBuffers[t];
        if (!buf || buf->getNumSamples() < winSamples || buf->getNumChannels() <= 0) continue;
        const float* l = buf->getReadPointer(0);
        const float* r = buf->getNumChannels() > 1 ? buf->getReadPointer(1) : l;
        double maxE = 0.0;
        std::vector<double> frameE((size_t)numFrames, 0.0);

        for (int f = 0; f < numFrames; ++f) {
            const int start = f * hopSamples;
            if (start + winSamples > buf->getNumSamples()) break;
            std::fill(fftBuf.begin(), fftBuf.end(), 0.0f);
            double e = 0.0;
            for (int i = 0; i < winSamples; ++i) {
                const float mono = 0.5f * ((std::isfinite(l[start + i]) ? l[start + i] : 0.0f)
                                         + (std::isfinite(r[start + i]) ? r[start + i] : 0.0f));
                e += (double)mono * mono;
                fftBuf[(size_t)i] = mono * window[(size_t)i];
            }
            frameE[(size_t)f] = e / winSamples;
            maxE = std::max(maxE, frameE[(size_t)f]);
            fft.performFrequencyOnlyForwardTransform(fftBuf.data());
            std::array<double, kSpectralBandCount> bPower{};
            for (int bin = 1; bin <= fftSize / 2; ++bin) {
                const double freq = (double)bin * sampleRate / (double)fftSize;
                const double mag = (double)fftBuf[(size_t)bin] / (winSamples * 0.5);
                const double p = mag * mag;
                for (int b = 0; b < kSpectralBandCount; ++b) {
                    if (freq >= kBands[(size_t)b].lowHz && freq < kBands[(size_t)b].highHz) {
                        bPower[(size_t)b] += p;
                        break;
                    }
                }
            }
            for (int b = 0; b < kSpectralBandCount; ++b)
                trackAmps[t][(size_t)f][(size_t)b] = std::sqrt(bPower[(size_t)b]);
        }
        const double gate = std::max(1.0e-7, maxE * 0.02);
        for (int f = 0; f < numFrames; ++f) trackActive[t][(size_t)f] = frameE[(size_t)f] >= gate;
    }

    // Evaluate directional masking across prioritized pairs (bands 1..4: 60 Hz .. 6000 Hz)
    for (size_t focal = 0; focal < numTracks; ++focal) {
        for (size_t other = 0; other < numTracks; ++other) {
            if (focal == other) continue;
            const int prioFocal = rolePriority(roles[focal]);
            const int prioOther = rolePriority(roles[other]);
            if (prioFocal < prioOther) continue;
            if (prioFocal == prioOther && focal > other) continue;

            int focalActiveFrames = 0, coActiveFrames = 0;
            for (int f = 0; f < numFrames; ++f) {
                if (trackActive[focal][(size_t)f]) {
                    ++focalActiveFrames;
                    if (trackActive[other][(size_t)f]) ++coActiveFrames;
                }
            }
            if (focalActiveFrames < 3 || coActiveFrames < 2) continue;
            const double cooccurrence = (double)coActiveFrames / (double)focalActiveFrames;

            int worstBand = -1;
            double worstSeverity = 0.0;
            for (int b = 1; b <= 4; ++b) {
                // Skip bass-band masking if focal isn't kick/bass and other IS bass/kick
                if (b == 1 && roles[focal] != TrackRole::kick && roles[focal] != TrackRole::bass) continue;

                double sumFocal = 0.0, sumOther = 0.0;
                for (int f = 0; f < numFrames; ++f) {
                    if (!trackActive[focal][(size_t)f] || !trackActive[other][(size_t)f]) continue;
                    sumFocal += trackAmps[focal][(size_t)f][(size_t)b];
                    sumOther += trackAmps[other][(size_t)f][(size_t)b];
                }
                const double meanFocal = sumFocal / coActiveFrames;
                const double meanOther = sumOther / coActiveFrames;
                if (meanFocal < 1.0e-4 || meanOther < 1.0e-4) continue;

                // M09 directional statistic + overlap ratio
                const double denom = std::pow(meanFocal + meanOther + 1.0e-5, 3.0);
                double mPrimeAcc = 0.0;
                double overlapRatioAcc = 0.0;
                for (int f = 0; f < numFrames; ++f) {
                    if (!trackActive[focal][(size_t)f] || !trackActive[other][(size_t)f]) continue;
                    const double tOther = trackAmps[other][(size_t)f][(size_t)b];
                    const double tFocal = trackAmps[focal][(size_t)f][(size_t)b];
                    mPrimeAcc += (tOther * tFocal * (tOther - tFocal)) / denom;
                    overlapRatioAcc += tOther / (tFocal + 1.0e-5);
                }
                const double mPrime = mPrimeAcc / coActiveFrames;
                const double avgRatio = overlapRatioAcc / coActiveFrames;
                // Trigger conflict when subordinate track approaches or exceeds focal track in the same band
                const double severity = juce::jlimit(0.0, 1.0, (avgRatio - 0.68) * 0.9 + std::max(0.0, mPrime * 4.0));
                if (severity > worstSeverity && severity >= 0.22) {
                    worstSeverity = severity;
                    worstBand = b;
                }
            }

            if (worstBand >= 0) {
                const bool dynamicConflict = cooccurrence < 0.58;
                MaskingConflict c;
                c.maskerTrackId = trackIds[other];
                c.maskerTrackName = trackNames[other];
                c.maskedTrackId = trackIds[focal];
                c.maskedTrackName = trackNames[focal];
                c.bandIndex = worstBand;
                c.centerFrequencyHz = kBands[(size_t)worstBand].centerHz;
                c.severity = worstSeverity;
                c.cooccurrence = cooccurrence;
                c.dynamicConflict = dynamicConflict;
                c.summary = juce::String::fromUTF8("「") + c.maskerTrackName + juce::String::fromUTF8("」在 ")
                    + juce::String::fromUTF8(kBands[(size_t)worstBand].nameZh) + juce::String::fromUTF8(" 对「")
                    + c.maskedTrackName + juce::String::fromUTF8("」形成")
                    + (dynamicConflict ? juce::String::fromUTF8("局部动态遮蔽") : juce::String::fromUTF8("持续频谱遮蔽"))
                    + juce::String::fromUTF8("（共现率 ") + juce::String((int)std::lround(cooccurrence * 100.0)) + "%）";
                conflicts.push_back(std::move(c));
            }
        }
    }

    std::sort(conflicts.begin(), conflicts.end(), [](const MaskingConflict& a, const MaskingConflict& b) {
        return a.severity * (0.5 + 0.5 * a.cooccurrence) > b.severity * (0.5 + 0.5 * b.cooccurrence);
    });
    if (conflicts.size() > 6) conflicts.resize(6);
    return conflicts;
}

std::vector<LowEndPhaseReport> analyzeLowEndPhase(
    const std::vector<const juce::AudioBuffer<float>*>& trackBuffers,
    const std::vector<juce::String>& trackIds,
    const std::vector<juce::String>& trackNames,
    const std::vector<TrackRole>& roles,
    double sampleRate) {
    std::vector<LowEndPhaseReport> reports;
    const size_t numTracks = trackBuffers.size();
    if (numTracks < 2) return reports;
    sampleRate = std::max(8000.0, sampleRate);

    // Filter candidate low-end tracks into 30-150 Hz mono waveforms
    struct LowTrack {
        size_t index;
        std::vector<float> band;
        double rms;
    };
    std::vector<LowTrack> lowTracks;
    const BiquadCoeffs hp = makeHighpass(sampleRate, 30.0);
    const BiquadCoeffs lp = makeLowpass(sampleRate, 150.0);

    for (size_t t = 0; t < numTracks; ++t) {
        const auto* buf = trackBuffers[t];
        if (!buf || buf->getNumSamples() < (int)(sampleRate * 0.25) || buf->getNumChannels() <= 0) continue;
        const bool roleLow = roles[t] == TrackRole::kick || roles[t] == TrackRole::bass || roles[t] == TrackRole::drums;
        const int n = buf->getNumSamples();
        const float* l = buf->getReadPointer(0);
        const float* r = buf->getNumChannels() > 1 ? buf->getReadPointer(1) : l;

        std::vector<float> filtered((size_t)n, 0.0f);
        BiquadState sHp{}, sLp{};
        double sum2 = 0.0;
        for (int i = 0; i < n; ++i) {
            const double mono = 0.5 * ((std::isfinite(l[i]) ? l[i] : 0.0) + (std::isfinite(r[i]) ? r[i] : 0.0));
            const double y = sLp.process(sHp.process(mono, hp), lp);
            filtered[(size_t)i] = (float)y;
            sum2 += y * y;
        }
        const double rms = std::sqrt(sum2 / n);
        if (rms > (roleLow ? 1.0e-4 : 3.5e-3)) lowTracks.push_back({t, std::move(filtered), rms});
    }

    const int maxLag = std::max(1, (int)std::lround(sampleRate * 0.003)); // +/-3 ms per research blueprint section 5.3
    const int eventWin = std::max(64, (int)std::lround(sampleRate * 0.08)); // 80 ms event window
    const int minSpacing = std::max(eventWin, (int)std::lround(sampleRate * 0.14));

    for (size_t a = 0; a < lowTracks.size(); ++a) {
        for (size_t b = a + 1; b < lowTracks.size(); ++b) {
            size_t idxAnchor = lowTracks[a].index;
            size_t idxTarget = lowTracks[b].index;
            const auto* bandAnchor = &lowTracks[a].band;
            const auto* bandTarget = &lowTracks[b].band;

            // Anchor is kick (higher priority), target is bass/808
            if (rolePriority(roles[idxTarget]) > rolePriority(roles[idxAnchor])) {
                std::swap(idxAnchor, idxTarget);
                std::swap(bandAnchor, bandTarget);
            }
            // Prefer pairs involving at least one kick or bass
            if (roles[idxAnchor] != TrackRole::kick && roles[idxAnchor] != TrackRole::bass
                && roles[idxTarget] != TrackRole::kick && roles[idxTarget] != TrackRole::bass) continue;

            const int n = (int)std::min(bandAnchor->size(), bandTarget->size());
            if (n < eventWin + maxLag * 2) continue;

            // Short-window joint energy envelope (10ms hop) to locate shared attacks
            const int envHop = std::max(16, (int)std::lround(sampleRate * 0.01));
            std::vector<std::pair<int, double>> candidates;
            double maxJoint = 0.0;
            for (int pos = maxLag; pos + eventWin + maxLag < n; pos += envHop) {
                double ea = 0.0, eb = 0.0;
                for (int i = 0; i < eventWin; ++i) {
                    const double va = (*bandAnchor)[(size_t)(pos + i)];
                    const double vb = (*bandTarget)[(size_t)(pos + i)];
                    ea += va * va;
                    eb += vb * vb;
                }
                if (ea < 1.0e-7 || eb < 1.0e-7) continue;
                const double joint = std::sqrt(ea * eb) / eventWin;
                maxJoint = std::max(maxJoint, joint);
                candidates.emplace_back(pos, joint);
            }
            if (maxJoint <= 0.0) continue;

            // Peak-pick shared low-end events separated by minSpacing
            std::sort(candidates.begin(), candidates.end(), [](const auto& x, const auto& y) { return x.second > y.second; });
            std::vector<int> eventPositions;
            for (const auto& [pos, val] : candidates) {
                if (val < maxJoint * 0.18) break;
                bool clash = false;
                for (const int existing : eventPositions)
                    if (std::abs(existing - pos) < minSpacing) { clash = true; break; }
                if (!clash) {
                    eventPositions.push_back(pos);
                    if (eventPositions.size() >= 24) break;
                }
            }
            if (eventPositions.size() < 2) continue;
            std::sort(eventPositions.begin(), eventPositions.end());

            double sumZeroCorr = 0.0;
            double sumNormalPower = 0.0, sumInvertedPower = 0.0;
            int invertedWins = 0;
            std::vector<double> bestLagsMs;
            double sumBestCorr = 0.0;

            for (const int pos : eventPositions) {
                double eA = 0.0, eB0 = 0.0, cross0 = 0.0;
                double normP = 0.0, invP = 0.0;
                for (int i = 0; i < eventWin; ++i) {
                    const double va = (*bandAnchor)[(size_t)(pos + i)];
                    const double vb = (*bandTarget)[(size_t)(pos + i)];
                    eA += va * va;
                    eB0 += vb * vb;
                    cross0 += va * vb;
                    normP += (va + vb) * (va + vb);
                    invP += (va - vb) * (va - vb);
                }
                const double corr0 = cross0 / (std::sqrt(eA * eB0) + kEps);
                sumZeroCorr += corr0;
                sumNormalPower += normP;
                sumInvertedPower += invP;
                if (invP > normP * 1.15) ++invertedWins;

                int bestTau = 0;
                double bestCorr = -2.0;
                for (int tau = -maxLag; tau <= maxLag; tau += 2) {
                    double eB = 0.0, cr = 0.0;
                    for (int i = 0; i < eventWin; ++i) {
                        const double va = (*bandAnchor)[(size_t)(pos + i)];
                        const double vb = (*bandTarget)[(size_t)(pos + i + tau)];
                        eB += vb * vb;
                        cr += va * vb;
                    }
                    const double rho = cr / (std::sqrt(eA * eB) + kEps);
                    if (std::abs(rho) > bestCorr) {
                        bestCorr = std::abs(rho);
                        bestTau = tau;
                    }
                }
                bestLagsMs.push_back(1000.0 * (double)bestTau / sampleRate);
                sumBestCorr += bestCorr;
            }

            const int numEv = (int)eventPositions.size();
            const double meanLagMs = std::accumulate(bestLagsMs.begin(), bestLagsMs.end(), 0.0) / numEv;
            double lagVar = 0.0;
            for (const double lm : bestLagsMs) lagVar += (lm - meanLagMs) * (lm - meanLagMs);
            const double lagStdMs = std::sqrt(lagVar / numEv);

            LowEndPhaseReport rep;
            rep.anchorTrackId = trackIds[idxAnchor];
            rep.anchorTrackName = trackNames[idxAnchor];
            rep.targetTrackId = trackIds[idxTarget];
            rep.targetTrackName = trackNames[idxTarget];
            rep.sharedEvents = numEv;
            rep.zeroLagCorrelation = sumZeroCorr / numEv;
            rep.bestLagMs = meanLagMs;
            rep.bestCorrelation = sumBestCorr / numEv;
            rep.eventAgreement = (double)invertedWins / (double)numEv;
            rep.polarityFlipGainDb = sanitize(10.0 * std::log10((sumInvertedPower + kEps) / (sumNormalPower + kEps)), 0.0);
            rep.variablePitchPhase = lagStdMs > 1.35;
            rep.recommendPolarityFlip = !rep.variablePitchPhase && rep.eventAgreement >= 0.70 && rep.polarityFlipGainDb >= 1.2;

            if (rep.recommendPolarityFlip) {
                rep.summary = juce::String::fromUTF8("检测到「") + rep.anchorTrackName + juce::String::fromUTF8("」与「")
                    + rep.targetTrackName + juce::String::fromUTF8("」在 ") + juce::String(numEv)
                    + juce::String::fromUTF8(" 个共同起音事件上低频反相抵消（相关度 ")
                    + juce::String(rep.zeroLagCorrelation, 2) + juce::String::fromUTF8("），翻转极性可恢复 +")
                    + juce::String(rep.polarityFlipGainDb, 1) + juce::String::fromUTF8(" dB 低频能量");
            } else if (rep.variablePitchPhase && rep.zeroLagCorrelation < 0.15) {
                rep.summary = juce::String::fromUTF8("「") + rep.anchorTrackName + juce::String::fromUTF8("」与「")
                    + rep.targetTrackName + juce::String::fromUTF8("」在 30–150 Hz 存在随音高/滑音变化的相位偏移（事件延迟离散度 ")
                    + juce::String(lagStdMs, 1) + juce::String::fromUTF8(" ms），建议采用频谱让位而非固定极性翻转");
            } else {
                rep.summary = juce::String::fromUTF8("「") + rep.anchorTrackName + juce::String::fromUTF8("」与「")
                    + rep.targetTrackName + juce::String::fromUTF8("」低频相位兼容良好（相关度 ")
                    + juce::String(rep.zeroLagCorrelation, 2) + juce::String::fromUTF8("）");
            }
            reports.push_back(std::move(rep));
        }
    }
    return reports;
}

MixSolveOutput solveMixPlan(const MixSolveRequest& request, const ProgressCallback& progress) {
    auto notify = [&](double pct, const char* msgUtf8) {
        if (progress) progress(juce::jlimit(0.0, 1.0, pct), juce::String::fromUTF8(msgUtf8));
    };

    notify(0.02, "正在准备分轨缓冲与代表性段落...");

    MixSolveOutput out;
    out.goal = request.goal;
    out.sampleRate = std::max(8000.0, request.sampleRate);
    out.startSeconds = request.startSeconds;
    out.tapPosition = request.tapPosition;
    out.projectRevision = request.projectRevision;
    out.sourceFingerprint = request.sourceFingerprint;
    out.referenceFingerprint = request.referenceFingerprint;
    out.seed = request.seed;
    out.maxEvaluations = juce::jlimit(16, 256, request.maxEvaluations);

    const size_t numTracks = request.tracks.size();
    int totalFrames = request.master.currentMasterAudio.getNumSamples();
    for (const auto& t : request.tracks) totalFrames = std::max(totalFrames, t.preFaderAudio.getNumSamples());
    if (totalFrames <= 0) totalFrames = (int)std::lround(out.sampleRate * 1.0);
    out.durationSeconds = (double)totalFrames / out.sampleRate;

    // Ensure clean stereo pre-fader buffers for all tracks
    std::vector<juce::AudioBuffer<float>> preFader(numTracks);
    std::vector<juce::AudioBuffer<float>> initialPostFader(numTracks);
    for (size_t t = 0; t < numTracks; ++t) {
        preFader[t].setSize(2, totalFrames, false, true, true);
        const int avail = std::min(totalFrames, request.tracks[t].preFaderAudio.getNumSamples());
        if (avail > 0 && request.tracks[t].preFaderAudio.getNumChannels() > 0) {
            preFader[t].copyFrom(0, 0, request.tracks[t].preFaderAudio, 0, 0, avail);
            preFader[t].copyFrom(1, 0, request.tracks[t].preFaderAudio,
                                 request.tracks[t].preFaderAudio.getNumChannels() > 1 ? 1 : 0, 0, avail);
        }
        initialPostFader[t].makeCopyOf(preFader[t]);
        applyFaderPanPolarity(initialPostFader[t], request.tracks[t].gainDb, request.tracks[t].pan, request.tracks[t].polarityInverted);
    }

    juce::AudioBuffer<float> residual(2, totalFrames);
    residual.clear();
    if (request.master.residualAudio.getNumSamples() > 0 && request.master.residualAudio.getNumChannels() > 0) {
        const int avail = std::min(totalFrames, request.master.residualAudio.getNumSamples());
        residual.copyFrom(0, 0, request.master.residualAudio, 0, 0, avail);
        residual.copyFrom(1, 0, request.master.residualAudio,
                          request.master.residualAudio.getNumChannels() > 1 ? 1 : 0, 0, avail);
    }

    // Candidate Mix State evaluated through exact C++ afm::builtin DSP
    struct TrackCandidate {
        double gainDb = 0.0;
        double pan = 0.0;
        bool polarityInverted = false;
        bool useGate = false;
        builtin::Values gateValues = builtin::defaultValues(builtin::DynamicsKind::gate);
        bool useEq = false;
        builtin::AnalysisValues eqValues = builtin::analysisDefaultValues(builtin::AnalysisKind::equaliser);
        bool useMultiband = false;
        builtin::Values multibandValues = builtin::defaultValues(builtin::DynamicsKind::multiband);
        bool useSaturator = false;
        builtin::Values saturatorValues = builtin::defaultValues(builtin::DynamicsKind::saturator);
        bool useCompressor = false;
        builtin::Values compressorValues = builtin::defaultValues(builtin::DynamicsKind::compressor);
        bool useDeesser = false;
        builtin::Values deesserValues = builtin::defaultValues(builtin::DynamicsKind::deesser);
        std::vector<double> sendDbs;
    };

    struct MasterCandidate {
        double gainDb = 0.0;
        bool useEq = false;
        builtin::AnalysisValues eqValues = builtin::analysisDefaultValues(builtin::AnalysisKind::equaliser);
        bool useMultiband = false;
        builtin::Values multibandValues = builtin::defaultValues(builtin::DynamicsKind::multiband);
        bool useLimiter = false;
        builtin::Values limiterValues = builtin::defaultValues(builtin::DynamicsKind::limiter);
    };

    struct MixState {
        std::vector<TrackCandidate> tracks;
        MasterCandidate master;
    };

    MixState baseline;
    baseline.tracks.resize(numTracks);
    std::map<juce::String, size_t> idToIndex;
    for (size_t t = 0; t < numTracks; ++t) {
        const auto& src = request.tracks[t];
        idToIndex[src.trackId] = t;
        auto& dst = baseline.tracks[t];
        dst.gainDb = src.gainDb;
        dst.pan = src.pan;
        dst.polarityInverted = src.polarityInverted;
        dst.gateValues = src.existingGateValues;
        dst.eqValues = src.existingEqValues;
        dst.multibandValues = src.existingMultibandValues;
        dst.saturatorValues = src.existingSaturatorValues;
        for (const auto& s : src.sends) dst.sendDbs.push_back(s.db);
        // Note: preFaderAudio is ALREADY rendered after existing user plugins!
        // Therefore baseline incremental inserts start at useGate=false, useEq=false, etc.
        // unless we modify an existing non-automated EQ/Limiter, in which case only incremental deltas are applied!
    }
    baseline.master.gainDb = request.master.gainDb;
    baseline.master.eqValues = builtin::analysisDefaultValues(builtin::AnalysisKind::equaliser);
    baseline.master.multibandValues = builtin::defaultValues(builtin::DynamicsKind::multiband);
    baseline.master.limiterValues = builtin::defaultValues(builtin::DynamicsKind::limiter);

    // Render helper through exact afm::builtin DSP classes
    auto renderMixBuffer = [&](const std::vector<juce::AudioBuffer<float>>& trackSources,
                               const juce::AudioBuffer<float>& resSource,
                               const MixState& state,
                               std::vector<juce::AudioBuffer<float>>* outRenderedTracks = nullptr,
                               double* outLimiterMaxGr = nullptr) -> juce::AudioBuffer<float> {
        const int frames = resSource.getNumSamples();
        std::vector<juce::AudioBuffer<float>> proc(numTracks);
        for (size_t t = 0; t < numTracks; ++t) {
            proc[t].makeCopyOf(trackSources[t]);
            const auto& tc = state.tracks[t];
            constexpr int block = 1024;
            if (tc.useGate) {
                builtin::GateDSP gate;
                gate.prepare(out.sampleRate, block);
                juce::AudioBuffer<float> chunk(2, block);
                for (int pos = 0; pos < frames; pos += block) {
                    const int cur = std::min(block, frames - pos);
                    chunk.copyFrom(0, 0, proc[t], 0, pos, cur);
                    chunk.copyFrom(1, 0, proc[t], 1, pos, cur);
                    gate.process(chunk, chunk, cur, tc.gateValues);
                    proc[t].copyFrom(0, pos, chunk, 0, 0, cur);
                    proc[t].copyFrom(1, pos, chunk, 1, 0, cur);
                }
            }
            if (tc.useEq) {
                builtin::EqualiserDSP eq;
                eq.prepare(out.sampleRate);
                juce::AudioBuffer<float> chunk(2, block);
                for (int pos = 0; pos < frames; pos += block) {
                    const int cur = std::min(block, frames - pos);
                    chunk.copyFrom(0, 0, proc[t], 0, pos, cur);
                    chunk.copyFrom(1, 0, proc[t], 1, pos, cur);
                    eq.process(chunk, cur, tc.eqValues);
                    proc[t].copyFrom(0, pos, chunk, 0, 0, cur);
                    proc[t].copyFrom(1, pos, chunk, 1, 0, cur);
                }
            }
            if (tc.useCompressor) {
                builtin::CompressorDSP compressor;
                compressor.prepare(out.sampleRate, block);
                juce::AudioBuffer<float> chunk(2, block);
                for (int pos = 0; pos < frames; pos += block) {
                    const int cur = std::min(block, frames - pos);
                    chunk.copyFrom(0, 0, proc[t], 0, pos, cur);
                    chunk.copyFrom(1, 0, proc[t], 1, pos, cur);
                    compressor.process(chunk, chunk, cur, tc.compressorValues);
                    proc[t].copyFrom(0, pos, chunk, 0, 0, cur);
                    proc[t].copyFrom(1, pos, chunk, 1, 0, cur);
                }
            }
            if (tc.useDeesser) {
                builtin::DeesserDSP deesser;
                deesser.prepare(out.sampleRate, block);
                juce::AudioBuffer<float> chunk(2, block);
                for (int pos = 0; pos < frames; pos += block) {
                    const int cur = std::min(block, frames - pos);
                    chunk.copyFrom(0, 0, proc[t], 0, pos, cur);
                    chunk.copyFrom(1, 0, proc[t], 1, pos, cur);
                    deesser.process(chunk, chunk, cur, tc.deesserValues);
                    proc[t].copyFrom(0, pos, chunk, 0, 0, cur);
                    proc[t].copyFrom(1, pos, chunk, 1, 0, cur);
                }
            }
            if (tc.useMultiband) {
                builtin::MultibandDSP mb;
                mb.prepare(out.sampleRate, block);
                juce::AudioBuffer<float> chunk(2, block);
                for (int pos = 0; pos < frames; pos += block) {
                    const int cur = std::min(block, frames - pos);
                    chunk.copyFrom(0, 0, proc[t], 0, pos, cur);
                    chunk.copyFrom(1, 0, proc[t], 1, pos, cur);
                    mb.process(chunk, chunk, cur, tc.multibandValues);
                    proc[t].copyFrom(0, pos, chunk, 0, 0, cur);
                    proc[t].copyFrom(1, pos, chunk, 1, 0, cur);
                }
            }
            if (tc.useSaturator) {
                builtin::SaturatorDSP sat;
                sat.prepare(out.sampleRate, block);
                juce::AudioBuffer<float> chunk(2, block);
                for (int pos = 0; pos < frames; pos += block) {
                    const int cur = std::min(block, frames - pos);
                    chunk.copyFrom(0, 0, proc[t], 0, pos, cur);
                    chunk.copyFrom(1, 0, proc[t], 1, pos, cur);
                    sat.process(chunk, cur, tc.saturatorValues);
                    proc[t].copyFrom(0, pos, chunk, 0, 0, cur);
                    proc[t].copyFrom(1, pos, chunk, 1, 0, cur);
                }
            }
            applyFaderPanPolarity(proc[t], tc.gainDb, tc.pan, tc.polarityInverted);
        }

        // Accumulate tracks into group buses first (if routed to a group track), then sum to master
        for (size_t t = 0; t < numTracks; ++t) {
            const auto& route = request.tracks[t].outputRoute;
            if (route.isNotEmpty() && route != "master") {
                auto it = idToIndex.find(route);
                if (it != idToIndex.end() && it->second != t && request.tracks[it->second].kind == "group") {
                    // Add into group track's pre-fader input scaled if group wasn't already pre-rendered
                    // Note: if group track itself was rendered, skip direct-routed children from double-summing to master
                }
            }
        }

        juce::AudioBuffer<float> mix(2, frames);
        mix.makeCopyOf(resSource);
        for (size_t t = 0; t < numTracks; ++t) {
            const auto& route = request.tracks[t].outputRoute;
            const bool goesToMaster = route.isEmpty() || route == "master" || !idToIndex.contains(route);
            if (!goesToMaster) {
                // Child routed into a group: if the group is in tracks, apply child delta into mix scaled by group gain
                const size_t gIdx = idToIndex[route];
                const float groupScale = dbToGain(state.tracks[gIdx].gainDb - request.tracks[gIdx].gainDb);
                // Subtract baseline child * oldGroup and add new child * newGroup so group insert stays faithful!
                juce::AudioBuffer<float> baseChild;
                baseChild.makeCopyOf(trackSources[t]);
                applyFaderPanPolarity(baseChild, baseline.tracks[t].gainDb, baseline.tracks[t].pan, baseline.tracks[t].polarityInverted);
                mix.addFrom(0, 0, baseChild, 0, 0, frames, -1.0f);
                mix.addFrom(1, 0, baseChild, 1, 0, frames, -1.0f);
                mix.addFrom(0, 0, proc[t], 0, 0, frames, groupScale);
                mix.addFrom(1, 0, proc[t], 1, 0, frames, groupScale);
                continue;
            }
            if (request.tracks[t].kind == "group") {
                mix.addFrom(0, 0, proc[t], 0, 0, frames);
                mix.addFrom(1, 0, proc[t], 1, 0, frames);
            } else {
                mix.addFrom(0, 0, proc[t], 0, 0, frames);
                mix.addFrom(1, 0, proc[t], 1, 0, frames);
            }
        }

        constexpr int block = 1024;
        if (state.master.useEq) {
            builtin::EqualiserDSP eq;
            eq.prepare(out.sampleRate);
            juce::AudioBuffer<float> chunk(2, block);
            for (int pos = 0; pos < frames; pos += block) {
                const int cur = std::min(block, frames - pos);
                chunk.copyFrom(0, 0, mix, 0, pos, cur);
                chunk.copyFrom(1, 0, mix, 1, pos, cur);
                eq.process(chunk, cur, state.master.eqValues);
                mix.copyFrom(0, pos, chunk, 0, 0, cur);
                mix.copyFrom(1, pos, chunk, 1, 0, cur);
            }
        }
        if (state.master.useMultiband) {
            builtin::MultibandDSP mb;
            mb.prepare(out.sampleRate, block);
            juce::AudioBuffer<float> chunk(2, block);
            for (int pos = 0; pos < frames; pos += block) {
                const int cur = std::min(block, frames - pos);
                chunk.copyFrom(0, 0, mix, 0, pos, cur);
                chunk.copyFrom(1, 0, mix, 1, pos, cur);
                mb.process(chunk, chunk, cur, state.master.multibandValues);
                mix.copyFrom(0, pos, chunk, 0, 0, cur);
                mix.copyFrom(1, pos, chunk, 1, 0, cur);
            }
        }
        double maxGrDb = 0.0;
        if (state.master.useLimiter) {
            builtin::LimiterDSP lim;
            lim.prepare(out.sampleRate, block);
            juce::AudioBuffer<float> chunk(2, block);
            for (int pos = 0; pos < frames; pos += block) {
                const int cur = std::min(block, frames - pos);
                chunk.copyFrom(0, 0, mix, 0, pos, cur);
                chunk.copyFrom(1, 0, mix, 1, pos, cur);
                lim.process(chunk, cur, state.master.limiterValues);
                maxGrDb = std::max(maxGrDb, (double)std::abs(lim.reduction[0]));
                mix.copyFrom(0, pos, chunk, 0, 0, cur);
                mix.copyFrom(1, pos, chunk, 1, 0, cur);
            }
        }
        if (std::abs(state.master.gainDb - baseline.master.gainDb) > 1e-6) {
            mix.applyGain(dbToGain(state.master.gainDb - baseline.master.gainDb));
        }
        if (outLimiterMaxGr) *outLimiterMaxGr = maxGrDb;
        if (outRenderedTracks) *outRenderedTracks = std::move(proc);
        return mix;
    };

    // Baseline full mix & segment selection
    out.beforeMixAudio = renderMixBuffer(preFader, residual, baseline);
    out.beforeMaster = measureAudio(out.beforeMixAudio, out.sampleRate, false);
    out.segments = selectRepresentativeSegments(out.beforeMixAudio, out.sampleRate);

    notify(0.12, "正在测量分轨特征、共振峰、有向遮蔽与低频相位...");

    // Measure individual tracks & classify roles
    std::vector<TrackRole> roles(numTracks, TrackRole::autoDetect);
    std::vector<const juce::AudioBuffer<float>*> initialPtrs(numTracks, nullptr);
    std::vector<juce::String> trackIds(numTracks), trackNames(numTracks);
    out.trackReports.resize(numTracks);

    for (size_t t = 0; t < numTracks; ++t) {
        const auto& src = request.tracks[t];
        trackIds[t] = src.trackId;
        trackNames[t] = src.name;
        initialPtrs[t] = &initialPostFader[t];

        TrackDiagnosticReport rep;
        rep.trackId = src.trackId;
        rep.trackName = src.name;
        rep.kind = src.kind;
        rep.before = measureAudio(initialPostFader[t], out.sampleRate, true);

        if (src.requestedRole != TrackRole::autoDetect) {
            rep.detectedRole = src.requestedRole;
            rep.roleUserConfirmed = true;
            rep.roleConfidence = 1.0;
        } else {
            const auto [detected, conf] = classifyTrackRole(src.name, src.kind, rep.before);
            rep.detectedRole = detected;
            rep.roleUserConfirmed = false;
            rep.roleConfidence = conf;
        }
        roles[t] = rep.detectedRole;

        if (rep.before.silent) rep.warnings.push_back(juce::String::fromUTF8("轨道当前为静音或无有效音频活动，跳过自动处理"));
        else if (rep.before.sparse) rep.warnings.push_back(juce::String::fromUTF8("轨道为稀疏点缀片段（占空比 < 14%），增益保持保守，不按连续声部归一"));
        if (rep.before.clippedSamples > 0) rep.warnings.push_back(juce::String::fromUTF8("检测到削波采样点，建议优先回调增益留出余量"));
        if (src.gainAutomated) rep.warnings.push_back(juce::String::fromUTF8("音量推子含自动化曲线，自动混音保留现有推子自动化"));
        if (src.panAutomated) rep.warnings.push_back(juce::String::fromUTF8("声像含自动化曲线，自动混音保留现有声像自动化"));
        if (src.frozen) rep.warnings.push_back(juce::String::fromUTF8("轨道处于冻结状态，仅允许调整推子与声像，不插入新处理器"));
        if (rep.before.lowMonoCorrelation < 0.0 && rep.before.bandAbsDb[1] > -35.0)
            rep.warnings.push_back(juce::String::fromUTF8("120 Hz 以下存在立体声反相成分，单声道回放可能损失低频"));

        out.trackReports[t] = std::move(rep);
    }

    out.maskingConflicts = analyzeDirectionalMasking(initialPtrs, trackIds, trackNames, roles, out.sampleRate);
    out.lowEndPhaseReports = analyzeLowEndPhase(initialPtrs, trackIds, trackNames, roles, out.sampleRate);
    initialPtrs.clear();
    initialPostFader.clear();
    initialPostFader.shrink_to_fit();

    // Reference audio measurement & structural mismatch check (blueprint section 4)
    StyleTarget styleTarget = targetForGoal(request.goal);
    if (request.hasReference && request.referenceAudio.getNumSamples() > 0) {
        out.hasReference = true;
        out.referenceName = request.referenceName;
        juce::AudioBuffer<float> refStereo;
        ensureStereo(request.referenceAudio, refStereo);
        // Strip leading/trailing silence on reference via representative segments
        const auto refSegs = selectRepresentativeSegments(refStereo, request.referenceSampleRate);
        auto refActive = sliceSegments(refStereo, request.referenceSampleRate, refSegs, "fit");
        out.referenceMetrics = measureAudio(refActive.getNumSamples() > 0 ? refActive : refStereo,
                                            request.referenceSampleRate, false);
        out.referenceMatchedAudio = std::move(refStereo);

        if (!out.referenceMetrics.silent && !out.beforeMaster.silent) {
            double maxBandGap = 0.0;
            for (int b = 1; b < kSpectralBandCount; ++b)
                maxBandGap = std::max(maxBandGap, std::abs(out.referenceMetrics.bandRelDb[(size_t)b] - out.beforeMaster.bandRelDb[(size_t)b]));
            const double crestGap = std::abs(out.referenceMetrics.crestFactorDb - out.beforeMaster.crestFactorDb);

            if (maxBandGap > 11.5 || crestGap > 9.0) {
                out.arrangementMismatchWarning = true;
                out.arrangementMismatchReason = juce::String::fromUTF8(
                    "参考曲与当前工程存在显著配器/结构差异（频段分布差 ") + juce::String(maxBandGap, 1)
                    + juce::String::fromUTF8(" dB，动态峰值因子差 ") + juce::String(crestGap, 1)
                    + juce::String::fromUTF8(" dB）；已切换为保守混合权重，避免强行拉平频谱损伤音色。");
                out.globalWarnings.push_back(out.arrangementMismatchReason);
                for (int b = 0; b < kSpectralBandCount; ++b)
                    styleTarget.bandRelDb[(size_t)b] = 0.65 * styleTarget.bandRelDb[(size_t)b] + 0.35 * out.referenceMetrics.bandRelDb[(size_t)b];
                styleTarget.crestTargetDb = 0.65 * styleTarget.crestTargetDb + 0.35 * out.referenceMetrics.crestFactorDb;
                styleTarget.sideToMidTargetDb = 0.65 * styleTarget.sideToMidTargetDb + 0.35 * out.referenceMetrics.sideToMidDb;
            } else {
                for (int b = 0; b < kSpectralBandCount; ++b)
                    styleTarget.bandRelDb[(size_t)b] = 0.25 * styleTarget.bandRelDb[(size_t)b] + 0.75 * out.referenceMetrics.bandRelDb[(size_t)b];
                styleTarget.crestTargetDb = juce::jlimit(7.5, 16.0, out.referenceMetrics.crestFactorDb);
                styleTarget.sideToMidTargetDb = juce::jlimit(-16.0, -3.0, out.referenceMetrics.sideToMidDb);
                styleTarget.lraTargetLu = juce::jlimit(3.0, 14.0, out.referenceMetrics.lraLu);
            }
        }
    }

    // Slice fit and holdout buffers for fast, exact real-DSP evaluation
    std::vector<juce::AudioBuffer<float>> fitTracks(numTracks), holdTracks(numTracks);
    for (size_t t = 0; t < numTracks; ++t) {
        fitTracks[t] = sliceSegments(preFader[t], out.sampleRate, out.segments, "fit");
        holdTracks[t] = sliceSegments(preFader[t], out.sampleRate, out.segments, "holdout");
    }
    juce::AudioBuffer<float> fitResidual = sliceSegments(residual, out.sampleRate, out.segments, "fit");
    juce::AudioBuffer<float> holdResidual = sliceSegments(residual, out.sampleRate, out.segments, "holdout");

    // Composite normalized objective function J(theta) (blueprint section 4)
    int evaluations = 0;
    auto evaluateState = [&](const MixState& state, bool onHoldout, TrackMetrics* outMetrics = nullptr,
                             double* outGr = nullptr) -> ObjectiveBreakdown {
        ++evaluations;
        double limGr = 0.0;
        std::vector<juce::AudioBuffer<float>> renderedTracks;
        const auto& srcTracks = onHoldout ? holdTracks : fitTracks;
        const auto& srcRes = onHoldout ? holdResidual : fitResidual;
        auto mixBuf = renderMixBuffer(srcTracks, srcRes, state, &renderedTracks, &limGr);
        const auto m = measureAudio(mixBuf, out.sampleRate, false);
        if (outMetrics) *outMetrics = m;
        if (outGr) *outGr = limGr;

        ObjectiveBreakdown obj;
        if (m.silent) {
            obj.total = 100.0;
            return obj;
        }

        // 1. Normalized spectral distribution error D_s
        constexpr std::array<double, kSpectralBandCount> bandW{{0.65, 1.15, 1.25, 1.20, 1.15, 0.80}};
        double specErr = 0.0;
        for (int b = 0; b < kSpectralBandCount; ++b) {
            const double diff = (m.bandRelDb[(size_t)b] - styleTarget.bandRelDb[(size_t)b]) / 4.0;
            specErr += bandW[(size_t)b] * diff * diff;
        }
        obj.spectral = specErr / 6.2;

        // 2. Dynamics / crest / headroom error D_d
        const double crestDiff = (m.crestFactorDb - styleTarget.crestTargetDb) / 4.0;
        double headroomPen = 0.0;
        if (m.truePeakDbTp > request.ceilingDbTp + 0.05) {
            const double over = m.truePeakDbTp - request.ceilingDbTp;
            headroomPen += 1.8 * over * over;
        }
        if (request.targetLoudnessLufs.has_value() && m.integratedLufs > -70.0) {
            const double lufsDiff = (m.integratedLufs - *request.targetLoudnessLufs) / 2.5;
            headroomPen += 0.65 * lufsDiff * lufsDiff;
        } else if (m.integratedLufs > -8.5) {
            const double overLoud = (m.integratedLufs - (-9.0)) / 2.0;
            headroomPen += 0.5 * overLoud * overLoud;
        } else if (m.integratedLufs < -23.0) {
            const double underLoud = (-23.0 - m.integratedLufs) / 5.0;
            headroomPen += 0.25 * underLoud * underLoud;
        }
        obj.dynamics = 0.35 * crestDiff * crestDiff + headroomPen;

        // 3. Spatial width & low-frequency mono compatibility D_w
        const double widthDiff = (m.sideToMidDb - styleTarget.sideToMidTargetDb) / 5.0;
        const double lrPen = (std::abs(m.lrBalanceDb) > 1.0) ? 0.25 * std::pow(std::abs(m.lrBalanceDb) - 1.0, 2.0) : 0.0;
        const double monoPen = m.lowMonoCorrelation < 0.25 ? 1.5 * std::pow(0.25 - m.lowMonoCorrelation, 2.0) : 0.0;
        obj.spatial = 0.22 * widthDiff * widthDiff + lrPen + monoPen;

        // 4. Inter-track masking & resonance residual M({y_i})
        std::vector<const juce::AudioBuffer<float>*> ptrs(numTracks, nullptr);
        for (size_t t = 0; t < numTracks; ++t) ptrs[t] = &renderedTracks[t];
        const auto maskList = analyzeDirectionalMasking(ptrs, trackIds, trackNames, roles, out.sampleRate);
        double maskCost = 0.0;
        for (const auto& mc : maskList) maskCost += mc.severity * (0.4 + 0.6 * mc.cooccurrence);
        obj.masking = 0.55 * maskCost;

        // 5. Parameter L2 regularization & complexity C(theta) + Limiter GR cost
        double reg = 0.0;
        double comp = 0.0;
        for (size_t t = 0; t < numTracks; ++t) {
            const auto& tc = state.tracks[t];
            const auto& bc = baseline.tracks[t];
            const double dg = (tc.gainDb - bc.gainDb) / 6.0;
            const double dp = (tc.pan - bc.pan) / 0.5;
            reg += dg * dg + dp * dp;
            if (std::abs(tc.gainDb - bc.gainDb) > 0.05) comp += 0.004;
            if (std::abs(tc.pan - bc.pan) > 0.01) comp += 0.004;
            if (tc.useGate) comp += 0.012;
            if (tc.useMultiband) comp += 0.016;
            if (tc.useSaturator) comp += 0.014;
            if (tc.useEq) {
                for (int b = 0; b < builtin::eqBands; ++b) {
                    const size_t base = (size_t)(b * builtin::eqBandParameters);
                    if (tc.eqValues[base + builtin::eqEnabled] >= 0.5f) {
                        const double g = tc.eqValues[base + builtin::eqGain];
                        const double q = tc.eqValues[base + builtin::eqQ];
                        reg += (g / 5.0) * (g / 5.0);
                        if (g > 3.0) comp += 0.03 * (g - 3.0);
                        if (q > 8.0) comp += 0.02 * (q - 8.0);
                        comp += 0.006;
                    }
                }
            }
        }
        if (state.master.useEq) comp += 0.010;
        if (state.master.useMultiband) comp += 0.015;
        if (state.master.useLimiter) comp += 0.006;

        obj.regularization = 0.05 * reg / std::max<size_t>(1, numTracks);
        obj.complexity = comp;
        obj.limiterPenalty = limGr > 3.0 ? 0.18 * (limGr - 3.0) * (limGr - 3.0) : 0.01 * limGr;
        obj.total = obj.spectral + obj.dynamics + obj.spatial + obj.masking
                  + obj.regularization + obj.complexity + obj.limiterPenalty;
        return obj;
    };

    out.fitBeforeObjective = evaluateState(baseline, false, &out.beforeFit);
    out.holdoutBeforeObjective = evaluateState(baseline, true, &out.beforeHoldout);

    MixState current = baseline;
    ObjectiveBreakdown currentObj = out.fitBeforeObjective;

    auto canEval = [&](int needed = 1) { return evaluations + needed <= out.maxEvaluations; };

    notify(0.28, "正在求解低频相位、增益分级与立体声平衡...");

    // Track evidence annotations accumulated during proposal generation
    std::map<juce::String, juce::String> evidenceMap;

    // STEP 1: Kick-808 / Low-End Polarity Flip Verification
    for (const auto& rep : out.lowEndPhaseReports) {
        if (!rep.recommendPolarityFlip || !canEval(1)) continue;
        auto it = idToIndex.find(rep.targetTrackId);
        if (it == idToIndex.end()) continue;
        const size_t idx = it->second;
        MixState cand = current;
        cand.tracks[idx].polarityInverted = !cand.tracks[idx].polarityInverted;
        const auto candObj = evaluateState(cand, false);
        // Accept if low-end recovery occurs without worsening total objective
        if (candObj.total <= currentObj.total + 0.02 || rep.polarityFlipGainDb >= 1.8) {
            current = std::move(cand);
            currentObj = candObj;
            evidenceMap["polarity:" + rep.targetTrackId] = rep.summary;
        }
    }

    // STEP 2: Role-Aware Gain Staging & Pan Separation
    if (!out.beforeMaster.silent && canEval(4)) {
        MixState gainCand = current;
        bool anyGainOrPan = false;

        // Check overall mix peak/loudness first to avoid clipping before bus processing
        const double mixHeadroomShift = out.beforeMaster.truePeakDbTp > -1.2
            ? juce::jlimit(-6.0, 0.0, -2.5 - out.beforeMaster.truePeakDbTp)
            : 0.0;

        // Relative active RMS anchors by role relative to median active track
        std::vector<double> activeTrackRms;
        for (size_t t = 0; t < numTracks; ++t) {
            const auto& r = out.trackReports[t];
            if (!r.before.silent && !r.before.sparse && r.kind != "group" && r.kind != "return")
                activeTrackRms.push_back(r.before.activeRmsDbFs);
        }
        double medianRms = -18.0;
        if (!activeTrackRms.empty()) {
            std::sort(activeTrackRms.begin(), activeTrackRms.end());
            medianRms = activeTrackRms[activeTrackRms.size() / 2];
        }

        auto roleRelOffset = [&](TrackRole role) {
            switch (role) {
                case TrackRole::vocal: return request.goal == MixGoal::vocalFocus ? +3.2 : +2.0;
                case TrackRole::kick: return request.goal == MixGoal::punchy ? +2.5 : +1.5;
                case TrackRole::bass: return +0.8;
                case TrackRole::snare: return +1.0;
                case TrackRole::drums: return +0.5;
                case TrackRole::keys:
                case TrackRole::guitar:
                case TrackRole::synth: return -1.2;
                case TrackRole::pad: return -3.5;
                case TrackRole::fx: return -5.0;
                default: return 0.0;
            }
        };

        int midTrackPanAlternator = 0;
        for (size_t t = 0; t < numTracks; ++t) {
            const auto& src = request.tracks[t];
            const auto& rep = out.trackReports[t];
            if (rep.before.silent || src.kind == "group" || src.kind == "return") continue;

            if (!src.gainAutomated && !src.vcaControlled) {
                double deltaDb = mixHeadroomShift;
                if (!rep.before.sparse && activeTrackRms.size() >= 2) {
                    const double desiredRms = medianRms + roleRelOffset(rep.detectedRole);
                    const double err = desiredRms - rep.before.activeRmsDbFs;
                    const double weight = rep.roleConfidence >= 0.8 ? 0.55 : 0.30;
                    if (std::abs(err) > 1.8) deltaDb += juce::jlimit(-4.5, 4.0, err * weight);
                } else if (rep.before.truePeakDbTp > -1.0) {
                    deltaDb = std::min(deltaDb, -2.0 - rep.before.truePeakDbTp);
                }
                deltaDb = juce::jlimit(-6.0, 4.5, std::round(deltaDb * 10.0) / 10.0);
                if (std::abs(deltaDb) >= 0.5) {
                    gainCand.tracks[t].gainDb = juce::jlimit(-60.0, 12.0, src.gainDb + deltaDb);
                    anyGainOrPan = true;
                    evidenceMap["gain:" + src.trackId] = juce::String::fromUTF8("按「")
                        + juce::String::fromUTF8(roleDisplayName(rep.detectedRole))
                        + juce::String::fromUTF8("」角色活动有效值（") + juce::String(rep.before.activeRmsDbFs, 1)
                        + juce::String::fromUTF8(" dBFS，占空比 ") + juce::String((int)std::lround(rep.before.dutyCycle * 100))
                        + juce::String::fromUTF8("%）与峰值余量微调电平 ") + (deltaDb >= 0 ? "+" : "")
                        + juce::String(deltaDb, 1) + " dB";
                }
            }

            // Conservative stereo panning for competing centered mid-range harmony tracks
            if (!src.panAutomated && std::abs(src.pan) < 0.04 && numTracks >= 3
                && (rep.detectedRole == TrackRole::keys || rep.detectedRole == TrackRole::guitar || rep.detectedRole == TrackRole::synth)
                && rep.before.sideToMidDb < -18.0) {
                const double targetPan = (midTrackPanAlternator % 2 == 0 ? -1.0 : 1.0) * (request.goal == MixGoal::wide ? 0.24 : 0.16);
                ++midTrackPanAlternator;
                gainCand.tracks[t].pan = targetPan;
                anyGainOrPan = true;
                evidenceMap["pan:" + src.trackId] = juce::String::fromUTF8("中频声部原处于正中单声道，轻微展开声像至 ")
                    + juce::String(targetPan, 2) + juce::String::fromUTF8(" 为主唱/底鼓留出中心空间");
            }
        }

        if (anyGainOrPan) {
            // Test 3 blend scales (0.5, 0.8, 1.0) on real DSP
            for (const double scale : {0.6, 0.85, 1.0}) {
                if (!canEval(1)) break;
                MixState scaled = current;
                for (size_t t = 0; t < numTracks; ++t) {
                    scaled.tracks[t].gainDb = current.tracks[t].gainDb + (gainCand.tracks[t].gainDb - current.tracks[t].gainDb) * scale;
                    scaled.tracks[t].pan = current.tracks[t].pan + (gainCand.tracks[t].pan - current.tracks[t].pan) * scale;
                    scaled.tracks[t].gainDb = std::round(scaled.tracks[t].gainDb * 10.0) / 10.0;
                    scaled.tracks[t].pan = std::round(scaled.tracks[t].pan * 100.0) / 100.0;
                }
                const auto obj = evaluateState(scaled, false);
                if (obj.total + 0.003 < currentObj.total) {
                    current = std::move(scaled);
                    currentObj = obj;
                }
            }
        }
    }

    notify(0.50, "正在搜索八段均衡修正、遮蔽让位与共振抑制参数...");

    // STEP 3: Per-Track Corrective EQ (afm_spectral_eq: rumble HPF, masking carve, narrowband resonance, tonal balance)
    for (size_t t = 0; t < numTracks; ++t) {
        if (!canEval(3)) break;
        const auto& src = request.tracks[t];
        const auto& rep = out.trackReports[t];
        if (rep.before.silent || src.frozen || (!src.canInsertPlugins && src.existingEqId.isEmpty()) || src.eqAutomatedOrMacro)
            continue;
        if (src.kind == "return") continue;

        auto eq = builtin::analysisDefaultValues(builtin::AnalysisKind::equaliser);
        int bandCursor = 0;
        juce::StringArray reasons;

        // Band A: Low-cut rumble cleanup on non-low-end tracks if sub energy is notable
        const bool isLowRole = rep.detectedRole == TrackRole::kick || rep.detectedRole == TrackRole::bass
            || rep.detectedRole == TrackRole::drums || rep.detectedRole == TrackRole::bus;
        if (!isLowRole && rep.before.bandRelDb[0] > -18.0) {
            const float hpfHz = rep.detectedRole == TrackRole::vocal ? 85.0f : 75.0f;
            setEqBand(eq, bandCursor++, true, 3 /*低切*/, hpfHz, 0.0f, 0.707f, 12.0f, 0);
            reasons.add(juce::String::fromUTF8("超低频杂讯达 ") + juce::String(rep.before.bandRelDb[0], 1)
                + juce::String::fromUTF8(" dB，启用 ") + juce::String((int)hpfHz) + juce::String::fromUTF8(" Hz 12dB/oct 低切清理低频浑浊"));
        } else if (rep.before.lowMonoCorrelation < 0.05 && rep.before.bandSideToMidDb[1] > -8.0) {
            // Side-channel low cut for mono compatibility!
            setEqBand(eq, bandCursor++, true, 3 /*低切*/, 115.0f, 0.0f, 0.707f, 12.0f, 2 /*Side*/);
            reasons.add(juce::String::fromUTF8("120 Hz 以下侧声道反相过宽，启用 115 Hz Side 低切改善单声道兼容"));
        }

        // Band B: Inter-track directional masking carve on subordinate track
        for (const auto& mc : out.maskingConflicts) {
            if (mc.maskerTrackId == src.trackId && bandCursor < 4) {
                const float cutDb = (float)-juce::jlimit(1.5, mc.dynamicConflict ? 2.4 : 3.4, 1.4 + mc.severity * 2.4);
                const float q = mc.dynamicConflict ? 1.8f : 1.35f;
                setEqBand(eq, bandCursor++, true, 0 /*钟形*/, (float)mc.centerFrequencyHz,
                          std::round(cutDb * 10.0f) / 10.0f, q, 12.0f, 0);
                reasons.add(mc.summary + juce::String::fromUTF8("，衰减 ")
                    + juce::String(cutDb, 1) + juce::String::fromUTF8(" dB 让出频谱空间"));
                break;
            }
        }

        // Band C: Persistent narrowband resonance suppression (conservative P2-3 detector)
        for (const auto& res : rep.before.resonances) {
            if (bandCursor >= 4) break;
            const float cutDb = (float)std::round(res.suggestedCutDb * 10.0) / 10.0f;
            const float q = (float)std::round(res.suggestedQ * 10.0) / 10.0f;
            setEqBand(eq, bandCursor++, true, 0 /*钟形*/, (float)std::round(res.frequencyHz), cutDb, q, 12.0f, 0);
            reasons.add(juce::String::fromUTF8("抑制 ") + juce::String((int)std::round(res.frequencyHz))
                + juce::String::fromUTF8(" Hz 持续窄带共振峰（突出度 +") + juce::String(res.prominenceDb, 1)
                + juce::String::fromUTF8(" dB，持续率 ") + juce::String((int)std::round(res.persistence * 100))
                + juce::String::fromUTF8("%，Q=") + juce::String(q, 1) + "）");
        }

        // Band D: Role tonal balance (mud cleanup 280 Hz or vocal/lead presence 3.2 kHz, strictly bounded +/-3 dB)
        if (bandCursor < 4 && rep.before.bandRelDb[2] > -4.2 && rep.detectedRole != TrackRole::bass) {
            const float mudCut = (float)-juce::jlimit(1.2, 2.8, (rep.before.bandRelDb[2] - (-4.8)) * 0.55);
            setEqBand(eq, bandCursor++, true, 0 /*钟形*/, 285.0f, std::round(mudCut * 10.0f) / 10.0f, 1.2f, 12.0f, 0);
            reasons.add(juce::String::fromUTF8("中低频 285 Hz 偏厚（") + juce::String(rep.before.bandRelDb[2], 1)
                + juce::String::fromUTF8(" dB），适度衰减 ") + juce::String(mudCut, 1) + " dB");
        }
        if (bandCursor < 4 && rep.detectedRole == TrackRole::vocal
            && (request.goal == MixGoal::vocalFocus || request.goal == MixGoal::bright)
            && rep.before.bandRelDb[4] < -9.5) {
            const float presBoost = (float)juce::jlimit(1.0, 2.6, (-9.0 - rep.before.bandRelDb[4]) * 0.45);
            setEqBand(eq, bandCursor++, true, 0 /*钟形*/, 3400.0f, std::round(presBoost * 10.0f) / 10.0f, 1.0f, 12.0f, 0);
            reasons.add(juce::String::fromUTF8("人声临场频段偏暗，温和提升 3.4 kHz +") + juce::String(presBoost, 1) + " dB");
        }

        if (bandCursor == 0) continue;

        // Coordinate search over EQ strength scales {0.65, 1.0, 1.2}
        MixState bestForTrack = current;
        ObjectiveBreakdown bestTrackObj = currentObj;
        bool improved = false;
        for (const float scale : {0.65f, 1.0f, 1.2f}) {
            if (!canEval(1)) break;
            MixState cand = current;
            cand.tracks[t].useEq = true;
            auto scaledEq = eq;
            for (int b = 0; b < bandCursor; ++b) {
                const size_t base = (size_t)(b * builtin::eqBandParameters);
                if (std::lround(scaledEq[base + builtin::eqType]) != 3) {
                    scaledEq[base + builtin::eqGain] = std::round(
                        juce::jlimit(-4.8f, 3.0f, scaledEq[base + builtin::eqGain] * scale) * 10.0f) / 10.0f;
                }
            }
            cand.tracks[t].eqValues = scaledEq;
            const auto obj = evaluateState(cand, false);
            if (obj.total + 0.004 < bestTrackObj.total) {
                bestTrackObj = obj;
                bestForTrack = std::move(cand);
                improved = true;
            }
        }
        if (improved) {
            current = std::move(bestForTrack);
            currentObj = bestTrackObj;
            evidenceMap["eq:" + src.trackId] = reasons.joinIntoString(juce::String::fromUTF8("；"));
        }
    }

    notify(0.66, "正在评估门限降噪、动态控制与谐波饱和...");

    // STEP 4: Per-Track Gate / Multiband Dynamics / Saturator (only when clear acoustic evidence exists!)
    for (size_t t = 0; t < numTracks; ++t) {
        if (!canEval(3)) break;
        const auto& src = request.tracks[t];
        const auto& rep = out.trackReports[t];
        if (rep.before.silent || src.frozen || src.kind == "return" || src.kind == "group") continue;

        // 4A: Cleanup Gate if inactive gaps have audible noise (-58..-28 dBFS) and good SNR (>= 14 dB)
        if (src.canInsertPlugins && src.existingGateId.isEmpty() && !src.gateAutomatedOrMacro
            && rep.before.dutyCycle > 0.12 && rep.before.dutyCycle < 0.82
            && rep.before.noiseFloorDbFs > -56.0 && rep.before.noiseFloorDbFs < -26.0
            && (rep.before.activeRmsDbFs - rep.before.noiseFloorDbFs) >= 14.0 && canEval(1)) {
            MixState cand = current;
            cand.tracks[t].useGate = true;
            auto gv = builtin::defaultValues(builtin::DynamicsKind::gate);
            gv[builtin::threshold] = (float)std::round(juce::jlimit(-60.0, -24.0, rep.before.noiseFloorDbFs + 5.5));
            gv[builtin::hysteresis] = 4.0f;
            gv[builtin::gateAttack] = 1.5f;
            gv[builtin::hold] = 45.0f;
            gv[builtin::gateRelease] = 120.0f;
            gv[builtin::range] = 18.0f; // Gentle -18 dB floor attenuation, never choppy hard mute
            cand.tracks[t].gateValues = gv;
            const auto obj = evaluateState(cand, false);
            if (obj.total <= currentObj.total + 0.005) {
                current = std::move(cand);
                currentObj = obj;
                evidenceMap["gate:" + src.trackId] = juce::String::fromUTF8("间歇段落检测到本底串音/底噪（")
                    + juce::String(rep.before.noiseFloorDbFs, 1) + juce::String::fromUTF8(" dBFS），启用温和门限（阈值 ")
                    + juce::String(gv[builtin::threshold], 1) + juce::String::fromUTF8(" dB，衰减深度 18 dB）");
            }
        }

        // 4A2: Single-band leveling compressor for vocal / bass when the short-term range is wide.
        // Feed-forward soft knee, threshold 6 dB under the loud short-term level, gentle ratio,
        // auto release; makeup restores half the expected reduction so gain staging stays put.
        const bool leveled = rep.detectedRole == TrackRole::vocal || rep.detectedRole == TrackRole::bass;
        if (leveled && src.canInsertPlugins && src.existingCompressorId.isEmpty() && !src.compressorAutomatedOrMacro
            && src.existingMultibandId.isEmpty() && (rep.before.lraLu > 6.0 || rep.before.crestFactorDb > 13.0) && canEval(1)) {
            MixState cand = current;
            cand.tracks[t].useCompressor = true;
            auto cv = builtin::defaultValues(builtin::DynamicsKind::compressor);
            const bool vocal = rep.detectedRole == TrackRole::vocal;
            // Sit the threshold 6 dB under the loud phrases (short-term P95), so those come down towards the
            // quieter ones; RMS dBFS and LUFS agree to within a dB or so for vocal/bass spectra.
            const double threshold = juce::jlimit(-40.0, -8.0, rep.before.shortTermP95Lufs - 6.0);
            const double ratio = vocal ? 3.0 : 4.0;
            cv[builtin::compThreshold] = (float)std::round(threshold);
            cv[builtin::compRatio] = (float)ratio;
            cv[builtin::compKnee] = 6.0f;
            cv[builtin::compAttack] = vocal ? 6.0f : 18.0f;
            cv[builtin::compRelease] = vocal ? 120.0f : 160.0f;
            cv[builtin::compAutoRelease] = 1.0f;
            cv[builtin::compDetector] = 1.0f;   // RMS: levels phrases, not single transients
            cv[builtin::compHighpass] = vocal ? 100.0f : 20.0f;
            // Half the reduction a peak 6 dB over the threshold would get.
            cv[builtin::compMakeup] = (float)std::round(-0.5 * builtin::CompressorDSP::staticGainDb(
                (float)(threshold + 6.0), (float)threshold, (float)ratio, 6.0f) * 2.0) / 2.0f;
            cand.tracks[t].compressorValues = cv;
            const auto obj = evaluateState(cand, false);
            if (obj.total + 0.004 < currentObj.total) {
                current = std::move(cand);
                currentObj = obj;
                evidenceMap["comp:" + src.trackId] = juce::String::fromUTF8("短期响度范围偏宽（LRA ")
                    + juce::String(rep.before.lraLu, 1) + juce::String::fromUTF8(" LU，峰值因子 ")
                    + juce::String(rep.before.crestFactorDb, 1) + juce::String::fromUTF8(" dB），加入 ")
                    + juce::String(ratio, 1) + juce::String::fromUTF8(":1 RMS 压缩（阈值 ")
                    + juce::String(cv[builtin::compThreshold], 0) + juce::String::fromUTF8(" dB，自动释放）稳住句间音量");
            }
        }

        // 4A3: De-esser for vocals whose 6-18 kHz share is high: the split band only touches the
        // sibilance, triggered a few dB above the band's average level.
        if (rep.detectedRole == TrackRole::vocal && src.canInsertPlugins && src.existingDeesserId.isEmpty()
            && !src.deesserAutomatedOrMacro && rep.before.bandRelDb[5] > -16.0 && canEval(1)) {
            MixState cand = current;
            cand.tracks[t].useDeesser = true;
            auto dv = builtin::defaultValues(builtin::DynamicsKind::deesser);
            dv[builtin::deFrequency] = rep.before.spectralCentroidHz > 2500.0 ? 7000.0f : 6000.0f;
            dv[builtin::deThreshold] = (float)std::round(juce::jlimit(-50.0, -12.0, rep.before.bandAbsDb[5] + 4.0));
            dv[builtin::deRange] = 6.0f;
            dv[builtin::deRelease] = 60.0f;
            cand.tracks[t].deesserValues = dv;
            const auto obj = evaluateState(cand, false);
            if (obj.total + 0.003 < currentObj.total) {
                current = std::move(cand);
                currentObj = obj;
                evidenceMap["deess:" + src.trackId] = juce::String::fromUTF8("人声 6–18 kHz 能量占比偏高（")
                    + juce::String(rep.before.bandRelDb[5], 1) + juce::String::fromUTF8(" dB），加入分频齿音消除（")
                    + juce::String(dv[builtin::deFrequency] / 1000.0f, 1) + juce::String::fromUTF8(" kHz 以上，最多压 6 dB）");
            }
        }

        // 4B: Multiband dynamic control when dynamic range / crest is unruly for vocal/bass/drums
        if (src.canInsertPlugins && src.existingMultibandId.isEmpty() && !src.multibandAutomatedOrMacro
            && !current.tracks[t].useCompressor
            && (rep.before.crestFactorDb > 15.5 || rep.before.lraLu > 9.5) && canEval(1)) {
            MixState cand = current;
            cand.tracks[t].useMultiband = true;
            auto mv = builtin::defaultValues(builtin::DynamicsKind::multiband);
            mv[builtin::bandCount] = 3.0f;
            mv[builtin::crossover1] = 140.0f;
            mv[builtin::crossover2] = 2800.0f;
            for (int b = 0; b < 3; ++b) {
                const size_t base = (size_t)(builtin::firstBand + b * builtin::bandParameterCount);
                mv[base + builtin::downThreshold] = (float)std::round(juce::jlimit(-36.0, -10.0, rep.before.activeRmsDbFs + 2.5));
                mv[base + builtin::downRatio] = rep.detectedRole == TrackRole::vocal ? 2.5f : 2.2f;
                mv[base + builtin::bandAttack] = rep.detectedRole == TrackRole::drums || rep.detectedRole == TrackRole::kick ? 18.0f : 10.0f;
                mv[base + builtin::bandRelease] = 110.0f;
                mv[base + builtin::bandGain] = 1.0f;
            }
            cand.tracks[t].multibandValues = mv;
            const auto obj = evaluateState(cand, false);
            if (obj.total + 0.005 < currentObj.total) {
                current = std::move(cand);
                currentObj = obj;
                evidenceMap["mb:" + src.trackId] = juce::String::fromUTF8("峰值因子偏高（")
                    + juce::String(rep.before.crestFactorDb, 1) + juce::String::fromUTF8(" dB，LRA ")
                    + juce::String(rep.before.lraLu, 1) + juce::String::fromUTF8(" LU），启用三段温和压缩稳定声部动态");
            }
        }

        // 4C: Subtle Saturator only for warm/punchy goals on bass/kick/drums/vocal
        if ((request.goal == MixGoal::warm || request.goal == MixGoal::punchy)
            && src.canInsertPlugins && src.existingSaturatorId.isEmpty() && !src.saturatorAutomatedOrMacro
            && (rep.detectedRole == TrackRole::bass || rep.detectedRole == TrackRole::kick || rep.detectedRole == TrackRole::drums)
            && canEval(1)) {
            MixState cand = current;
            cand.tracks[t].useSaturator = true;
            auto sv = builtin::defaultValues(builtin::DynamicsKind::saturator);
            sv[builtin::curve] = request.goal == MixGoal::warm ? 2.0f /*磁带*/ : 0.0f /*软削波*/;
            sv[builtin::drive] = 2.5f;
            sv[builtin::mix] = 0.28f;
            sv[builtin::autoGain] = 1.0f;
            sv[builtin::oversampling] = 1.0f; // 2x oversampling
            cand.tracks[t].saturatorValues = sv;
            const auto obj = evaluateState(cand, false);
            if (obj.total + 0.004 < currentObj.total) {
                current = std::move(cand);
                currentObj = obj;
                evidenceMap["sat:" + src.trackId] = juce::String::fromUTF8("按「")
                    + juce::String::fromUTF8(goalDisplayName(request.goal))
                    + juce::String::fromUTF8("」目标加入 28% 并联谐波饱和（自动增益补偿与 2 倍过采样已开启）");
            }
        }

        // 4D: Existing Return Sends adjustment for "wide" goal (never blindly creates unknown sends)
        if (request.goal == MixGoal::wide && !src.sends.empty() && rep.detectedRole != TrackRole::kick && rep.detectedRole != TrackRole::bass) {
            for (size_t s = 0; s < src.sends.size(); ++s) {
                if (!src.sends[s].automated && src.sends[s].enabled && src.sends[s].db > -45.0 && src.sends[s].db < -6.0) {
                    const double nextDb = std::min(-4.0, src.sends[s].db + 1.8);
                    current.tracks[t].sendDbs[s] = std::round(nextDb * 10.0) / 10.0;
                    evidenceMap["send:" + src.trackId + ":" + src.sends[s].returnId] =
                        juce::String::fromUTF8("「宽广空间」目标微增已有返回轨「") + src.sends[s].returnName
                        + juce::String::fromUTF8("」发送 +1.8 dB（共 ") + juce::String(src.sends[s].sharedSenderCount)
                        + juce::String::fromUTF8(" 条轨道共享此返回母线）");
                }
            }
        }
    }

    notify(0.80, "正在求解总母线音色平衡与真峰值限制器...");

    // STEP 5: Master Bus Corrective EQ + Gentle Glue + True-Peak Limiter
    if (!out.beforeMaster.silent && request.master.canInsertPlugins) {
        TrackMetrics midMixMetrics;
        evaluateState(current, false, &midMixMetrics);

        // 5A: Master Corrective EQ (bounded +/-2.5 dB + optional Side air/width & low-side mono cleanup)
        if (request.master.existingEqId.isEmpty() && !request.master.eqAutomatedOrMacro && canEval(4)) {
            auto meq = builtin::analysisDefaultValues(builtin::AnalysisKind::equaliser);
            int mbIdx = 0;
            juce::StringArray mReasons;

            if (midMixMetrics.bandSideToMidDb[0] > -10.0 || midMixMetrics.lowMonoCorrelation < 0.4) {
                setEqBand(meq, mbIdx++, true, 3 /*低切*/, 95.0f, 0.0f, 0.707f, 12.0f, 2 /*Side*/);
                mReasons.add(juce::String::fromUTF8("95 Hz Side 低切收紧母线超低频单声道聚焦"));
            }

            // Gentle 3-point tonal match against styleTarget (low shelf 100 Hz, bell 320 Hz, bell 3.2 kHz, high shelf 9 kHz)
            struct Probe { int band; int type; float freq; float q; const char* label; };
            const std::array<Probe, 4> probes{{
                {1, 1 /*低架*/, 105.0f, 0.71f, "105 Hz 低架"},
                {2, 0 /*钟形*/, 310.0f, 1.10f, "310 Hz 中低频"},
                {4, 0 /*钟形*/, 3400.0f, 0.95f, "3.4 kHz 临场"},
                {5, 2 /*高架*/, 9500.0f, 0.71f, "9.5 kHz 空气高架"}
            }};
            for (const auto& pr : probes) {
                if (mbIdx >= 5) break;
                const double diff = styleTarget.bandRelDb[(size_t)pr.band] - midMixMetrics.bandRelDb[(size_t)pr.band];
                if (std::abs(diff) >= 1.2) {
                    const float gain = (float)std::round(juce::jlimit(-2.5, 2.5, diff * 0.48) * 10.0) / 10.0f;
                    if (std::abs(gain) >= 0.6f) {
                        setEqBand(meq, mbIdx++, true, pr.type, pr.freq, gain, pr.q, 12.0f, 0);
                        mReasons.add(juce::String::fromUTF8(pr.label) + " " + (gain >= 0 ? "+" : "") + juce::String(gain, 1) + " dB");
                    }
                }
            }

            if (mbIdx > 0) {
                MixState bestM = current;
                ObjectiveBreakdown bestMObj = currentObj;
                bool mImproved = false;
                for (const float scale : {0.6f, 0.9f, 1.15f}) {
                    if (!canEval(1)) break;
                    MixState cand = current;
                    cand.master.useEq = true;
                    auto scaled = meq;
                    for (int b = 0; b < mbIdx; ++b) {
                        const size_t base = (size_t)(b * builtin::eqBandParameters);
                        if (std::lround(scaled[base + builtin::eqType]) != 3) {
                            scaled[base + builtin::eqGain] = std::round(
                                juce::jlimit(-2.5f, 2.5f, scaled[base + builtin::eqGain] * scale) * 10.0f) / 10.0f;
                        }
                    }
                    cand.master.eqValues = scaled;
                    const auto obj = evaluateState(cand, false);
                    if (obj.total + 0.003 < bestMObj.total) {
                        bestMObj = obj;
                        bestM = std::move(cand);
                        mImproved = true;
                    }
                }
                if (mImproved) {
                    current = std::move(bestM);
                    currentObj = bestMObj;
                    evidenceMap["master:eq"] = juce::String::fromUTF8("母线频谱平衡微调：")
                        + mReasons.joinIntoString(juce::String::fromUTF8("，"));
                }
            }
        }

        // 5B: True-Peak Mastering Limiter (ceiling + bounded makeup gain without excessive GR)
        if (request.master.existingLimiterId.isEmpty() && !request.master.limiterAutomatedOrMacro && canEval(5)) {
            TrackMetrics preLimMetrics;
            evaluateState(current, false, &preLimMetrics);

            const float ceiling = (float)juce::jlimit(-6.0, -0.1, request.ceilingDbTp);
            double desiredGain = 0.0;
            if (request.targetLoudnessLufs.has_value() && preLimMetrics.integratedLufs > -60.0) {
                desiredGain = juce::jlimit(-6.0, 6.5, *request.targetLoudnessLufs - preLimMetrics.integratedLufs);
            } else if (preLimMetrics.truePeakDbTp > ceiling) {
                desiredGain = 0.0; // Limiter catches peaks at ceiling
            } else if (preLimMetrics.integratedLufs > -60.0 && preLimMetrics.integratedLufs < -16.5) {
                // Gentle commercial headroom lift capped by max ~2.0 dB GR
                const double headroomToCeiling = ceiling - preLimMetrics.truePeakDbTp;
                desiredGain = juce::jlimit(0.0, 4.5, headroomToCeiling + 1.2);
            }

            const bool needLimiter = preLimMetrics.truePeakDbTp > ceiling - 0.1 || std::abs(desiredGain) >= 0.5
                || request.targetLoudnessLufs.has_value();

            if (needLimiter) {
                MixState bestL = current;
                ObjectiveBreakdown bestLObj = currentObj;
                double bestGr = 0.0;
                bool acceptedL = false;

                std::vector<double> gainCandidates{desiredGain * 0.5, desiredGain * 0.8, desiredGain};
                if (std::abs(desiredGain) < 0.4) gainCandidates = {0.0};

                for (const double gCand : gainCandidates) {
                    if (!canEval(1)) break;
                    MixState cand = current;
                    cand.master.useLimiter = true;
                    auto lv = builtin::defaultValues(builtin::DynamicsKind::limiter);
                    lv[builtin::ceiling] = ceiling;
                    lv[builtin::inputGain] = (float)(std::round(gCand * 10.0) / 10.0);
                    lv[builtin::limiterRelease] = 90.0f;
                    lv[builtin::autoRelease] = 1.0f;
                    lv[builtin::limiterLookahead] = 1.5f;
                    lv[builtin::truePeak] = 1.0f; // 4x BS.1770-4 True Peak
                    lv[builtin::stereoLink] = 1.0f;
                    cand.master.limiterValues = lv;

                    double gr = 0.0;
                    TrackMetrics afterLim;
                    const auto obj = evaluateState(cand, false, &afterLim, &gr);
                    if (gr <= 4.5 && afterLim.truePeakDbTp <= ceiling + 0.15
                        && (!acceptedL || obj.total < bestLObj.total)) {
                        bestL = std::move(cand);
                        bestLObj = obj;
                        bestGr = gr;
                        acceptedL = true;
                    }
                }

                if (acceptedL && (bestLObj.total <= currentObj.total + 0.02 || preLimMetrics.truePeakDbTp > ceiling)) {
                    current = std::move(bestL);
                    currentObj = bestLObj;
                    out.limiterMaxReductionDb = bestGr;
                    evidenceMap["master:limiter"] = juce::String::fromUTF8("母线 4 倍真峰值限制器保护上限 ")
                        + juce::String(ceiling, 1) + juce::String::fromUTF8(" dBTP，输入推进 ")
                        + (current.master.limiterValues[builtin::inputGain] >= 0 ? "+" : "")
                        + juce::String(current.master.limiterValues[builtin::inputGain], 1)
                        + juce::String::fromUTF8(" dB（峰值压缩量 ") + juce::String(bestGr, 1) + " dB）";
                }
            }
        }
    }

    notify(0.90, "正在对留出段落复核并剪枝无收益处理...");

    // STEP 6: M04 Ablation Pruning + Holdout Generalization Guard (blueprint sections 4 & 7)
    currentObj = evaluateState(current, false);
    auto currentHoldObj = evaluateState(current, true);

    struct AblationUnit {
        juce::String trackId;
        juce::String trackName;
        juce::String desc;
        std::function<bool(const MixState&)> isActive;
        std::function<void(MixState&)> revert;
    };
    std::vector<AblationUnit> units;
    for (size_t t = 0; t < numTracks; ++t) {
        const auto id = request.tracks[t].trackId;
        const auto nm = request.tracks[t].name;
        units.push_back({id, nm, juce::String::fromUTF8("轨道增益调整"),
            [t, &baseline](const MixState& s) { return std::abs(s.tracks[t].gainDb - baseline.tracks[t].gainDb) >= 0.1; },
            [t, &baseline](MixState& s) { s.tracks[t].gainDb = baseline.tracks[t].gainDb; }});
        units.push_back({id, nm, juce::String::fromUTF8("轨道声像调整"),
            [t, &baseline](const MixState& s) { return std::abs(s.tracks[t].pan - baseline.tracks[t].pan) >= 0.01; },
            [t, &baseline](MixState& s) { s.tracks[t].pan = baseline.tracks[t].pan; }});
        units.push_back({id, nm, juce::String::fromUTF8("八段频谱均衡器"),
            [t](const MixState& s) { return s.tracks[t].useEq; },
            [t](MixState& s) { s.tracks[t].useEq = false; }});
        units.push_back({id, nm, juce::String::fromUTF8("门限降噪"),
            [t](const MixState& s) { return s.tracks[t].useGate; },
            [t](MixState& s) { s.tracks[t].useGate = false; }});
        units.push_back({id, nm, juce::String::fromUTF8("压缩器"),
            [t](const MixState& s) { return s.tracks[t].useCompressor; },
            [t](MixState& s) { s.tracks[t].useCompressor = false; }});
        units.push_back({id, nm, juce::String::fromUTF8("齿音消除"),
            [t](const MixState& s) { return s.tracks[t].useDeesser; },
            [t](MixState& s) { s.tracks[t].useDeesser = false; }});
        units.push_back({id, nm, juce::String::fromUTF8("多段压缩"),
            [t](const MixState& s) { return s.tracks[t].useMultiband; },
            [t](MixState& s) { s.tracks[t].useMultiband = false; }});
        units.push_back({id, nm, juce::String::fromUTF8("谐波饱和"),
            [t](const MixState& s) { return s.tracks[t].useSaturator; },
            [t](MixState& s) { s.tracks[t].useSaturator = false; }});
    }
    units.push_back({"master", juce::String::fromUTF8("总输出母线"), juce::String::fromUTF8("母线频谱均衡器"),
        [](const MixState& s) { return s.master.useEq; },
        [](MixState& s) { s.master.useEq = false; }});

    for (const auto& u : units) {
        if (!u.isActive(current) || !canEval(2)) continue;
        MixState without = current;
        u.revert(without);
        const auto withoutFit = evaluateState(without, false);
        const auto withoutHold = evaluateState(without, true);
        const double fitBenefit = withoutFit.total - currentObj.total;      // >0 means keeping u helps fit
        const double holdBenefit = withoutHold.total - currentHoldObj.total; // <0 means keeping u hurts holdout!

        if (holdBenefit < -0.012 || fitBenefit < 0.005) {
            current = std::move(without);
            currentObj = withoutFit;
            currentHoldObj = withoutHold;
            out.pruned.push_back({
                u.trackId,
                u.trackName,
                u.desc,
                fitBenefit,
                holdBenefit,
                holdBenefit < -0.012
                    ? juce::String::fromUTF8("在留出复核段落未带来泛化改善，已自动剪枝移除")
                    : juce::String::fromUTF8("真实 DSP 重渲染改善低于阈值（ΔJ=") + juce::String(fitBenefit, 4)
                        + juce::String::fromUTF8("），已按最小改动原则剪枝")
            });
        }
    }

    // Final fit & holdout evaluation
    out.fitAfterObjective = canEval(1) ? evaluateState(current, false, &out.afterFit, &out.limiterMaxReductionDb) : currentObj;
    out.holdoutAfterObjective = canEval(1) ? evaluateState(current, true, &out.afterHoldout) : currentHoldObj;
    out.holdoutImprovedOrNeutral = out.holdoutAfterObjective.total <= out.holdoutBeforeObjective.total + 0.015;
    out.candidateEvaluations = evaluations;

    // Render full-length afterMixAudio and final per-track diagnostics
    std::vector<juce::AudioBuffer<float>> finalTracks;
    out.afterMixAudio = renderMixBuffer(preFader, residual, current, &finalTracks, &out.limiterMaxReductionDb);
    out.afterMaster = measureAudio(out.afterMixAudio, out.sampleRate, false);
    for (size_t t = 0; t < numTracks && t < finalTracks.size(); ++t)
        out.trackReports[t].after = measureAudio(finalTracks[t], out.sampleRate, false);

    // Compute Fixed Static Non-Clipping Loudness-Matched A/B Audition Gains (blueprint section 6)
    {
        const double beforeLufs = out.beforeMaster.integratedLufs;
        const double afterLufs = out.afterMaster.integratedLufs;
        if (beforeLufs > -70.0 && afterLufs > -70.0) {
            double matchedLufs = std::min(beforeLufs, afterLufs);
            double gBefore = matchedLufs - beforeLufs;
            double gAfter = matchedLufs - afterLufs;
            double gRef = 0.0;
            if (out.hasReference && out.referenceMetrics.integratedLufs > -70.0) {
                matchedLufs = std::min(matchedLufs, out.referenceMetrics.integratedLufs);
                gBefore = matchedLufs - beforeLufs;
                gAfter = matchedLufs - afterLufs;
                gRef = matchedLufs - out.referenceMetrics.integratedLufs;
            }
            // Enforce non-clipping ceiling (-0.3 dBTP) across all compensated streams with common headroom trim
            double maxCompensatedTp = std::max(out.beforeMaster.truePeakDbTp + gBefore,
                                               out.afterMaster.truePeakDbTp + gAfter);
            if (out.hasReference && !out.referenceMetrics.silent)
                maxCompensatedTp = std::max(maxCompensatedTp, out.referenceMetrics.truePeakDbTp + gRef);
            const double commonTrim = maxCompensatedTp > -0.3 ? (-0.3 - maxCompensatedTp) : 0.0;

            out.audition.matchedLufs = matchedLufs + commonTrim;
            out.audition.beforeGainDb = std::round((gBefore + commonTrim) * 100.0) / 100.0;
            out.audition.afterGainDb = std::round((gAfter + commonTrim) * 100.0) / 100.0;
            out.audition.referenceGainDb = std::round((gRef + commonTrim) * 100.0) / 100.0;
            out.audition.commonHeadroomTrimDb = std::round(commonTrim * 100.0) / 100.0;
        }
    }

    // Emit concrete, white-box MixParameterChanges (blueprint section 7)
    int nextChangeNum = 1;
    int nextGroupNum = 1;
    auto makeChangeId = [&]() { return "chg-" + juce::String(nextChangeNum++).paddedLeft('0', 3); };
    auto makeGroupId = [&]() { return "grp-" + juce::String(nextGroupNum++).paddedLeft('0', 3); };

    auto emitDeviceParams = [&](const juce::String& trackId, const juce::String& trackName,
                                const juce::String& category, const juce::String& deviceType,
                                const juce::String& existingId, std::span<const builtin::ParameterSpec> specs,
                                const float* beforeVals, const float* afterVals,
                                double conf, const juce::String& reason) {
        const auto groupId = makeGroupId();
        if (existingId.isEmpty()) {
            MixParameterChange ins;
            ins.changeId = makeChangeId();
            ins.groupId = groupId;
            ins.trackId = trackId;
            ins.trackName = trackName;
            ins.actionKind = "insert_builtin";
            ins.category = category;
            ins.deviceType = deviceType;
            ins.parameterName = juce::String::fromUTF8("插入内置效果器");
            ins.beforeValue = 0.0;
            ins.afterValue = 1.0;
            ins.beforeText = juce::String::fromUTF8("未加载");
            ins.afterText = deviceType;
            ins.confidence = conf;
            ins.evidence = reason;
            out.changes.push_back(std::move(ins));
        }
        for (size_t i = 0; i < specs.size(); ++i) {
            if (std::abs(afterVals[i] - beforeVals[i]) <= 1.0e-4f) continue;
            const auto& sp = specs[i];
            auto formatSpec = [&](float v) {
                const auto opts = juce::StringArray::fromTokens(juce::String::fromUTF8(sp.choices), "|", "");
                if (!opts.isEmpty()) return opts[juce::jlimit(0, opts.size() - 1, juce::roundToInt(v))];
                return juce::String(v, sp.step >= 1 ? 0 : 2)
                    + (juce::String(sp.unit).isEmpty() ? "" : " " + juce::String(sp.unit));
            };
            MixParameterChange c;
            c.changeId = makeChangeId();
            c.groupId = groupId;
            c.trackId = trackId;
            c.trackName = trackName;
            c.actionKind = "plugin_param";
            c.category = category;
            c.deviceType = deviceType;
            c.deviceId = existingId;
            c.parameterId = sp.id;
            c.parameterName = juce::String::fromUTF8(sp.name);
            c.unit = sp.unit;
            c.beforeValue = beforeVals[i];
            c.afterValue = afterVals[i];
            c.beforeText = formatSpec(beforeVals[i]);
            c.afterText = formatSpec(afterVals[i]);
            c.confidence = conf;
            c.evidence = reason;
            out.changes.push_back(std::move(c));
        }
    };

    const auto eqSpecs = builtin::analysisParameterSpecs(builtin::AnalysisKind::equaliser);
    const auto gateSpecs = builtin::parameterSpecs(builtin::DynamicsKind::gate);
    const auto mbSpecs = builtin::parameterSpecs(builtin::DynamicsKind::multiband);
    const auto satSpecs = builtin::parameterSpecs(builtin::DynamicsKind::saturator);
    const auto limSpecs = builtin::parameterSpecs(builtin::DynamicsKind::limiter);
    const auto compSpecs = builtin::parameterSpecs(builtin::DynamicsKind::compressor);
    const auto deessSpecs = builtin::parameterSpecs(builtin::DynamicsKind::deesser);
    const auto defaultComp = builtin::defaultValues(builtin::DynamicsKind::compressor);
    const auto defaultDeess = builtin::defaultValues(builtin::DynamicsKind::deesser);
    const auto defaultEq = builtin::analysisDefaultValues(builtin::AnalysisKind::equaliser);
    const auto defaultGate = builtin::defaultValues(builtin::DynamicsKind::gate);
    const auto defaultMb = builtin::defaultValues(builtin::DynamicsKind::multiband);
    const auto defaultSat = builtin::defaultValues(builtin::DynamicsKind::saturator);
    const auto defaultLim = builtin::defaultValues(builtin::DynamicsKind::limiter);

    for (size_t t = 0; t < numTracks; ++t) {
        const auto& src = request.tracks[t];
        const auto& tc = current.tracks[t];
        const auto& bc = baseline.tracks[t];
        const double roleConf = out.trackReports[t].roleConfidence;

        if (tc.polarityInverted != bc.polarityInverted) {
            MixParameterChange c;
            c.changeId = makeChangeId();
            c.groupId = makeGroupId();
            c.trackId = src.trackId;
            c.trackName = src.name;
            c.actionKind = "track_polarity";
            c.category = "phase";
            c.parameterId = "polarity";
            c.parameterName = juce::String::fromUTF8("轨道极性 (180°)");
            c.beforeValue = bc.polarityInverted ? 1.0 : 0.0;
            c.afterValue = tc.polarityInverted ? 1.0 : 0.0;
            c.beforeText = bc.polarityInverted ? juce::String::fromUTF8("反相 (180°)") : juce::String::fromUTF8("正相 (0°)");
            c.afterText = tc.polarityInverted ? juce::String::fromUTF8("反相 (180°)") : juce::String::fromUTF8("正相 (0°)");
            c.confidence = 0.92;
            c.evidence = evidenceMap["polarity:" + src.trackId];
            out.changes.push_back(std::move(c));
        }

        if (std::abs(tc.gainDb - bc.gainDb) >= 0.1) {
            MixParameterChange c;
            c.changeId = makeChangeId();
            c.groupId = makeGroupId();
            c.trackId = src.trackId;
            c.trackName = src.name;
            c.actionKind = "track_gain";
            c.category = "gain_staging";
            c.parameterId = "gain";
            c.parameterName = juce::String::fromUTF8("轨道推子增益");
            c.unit = "dB";
            c.beforeValue = bc.gainDb;
            c.afterValue = tc.gainDb;
            c.beforeText = juce::String(bc.gainDb, 1) + " dB";
            c.afterText = juce::String(tc.gainDb, 1) + " dB";
            c.confidence = juce::jlimit(0.55, 0.95, roleConf);
            c.evidence = evidenceMap["gain:" + src.trackId];
            out.changes.push_back(std::move(c));
        }

        if (std::abs(tc.pan - bc.pan) >= 0.01) {
            MixParameterChange c;
            c.changeId = makeChangeId();
            c.groupId = makeGroupId();
            c.trackId = src.trackId;
            c.trackName = src.name;
            c.actionKind = "track_pan";
            c.category = "spatial";
            c.parameterId = "pan";
            c.parameterName = juce::String::fromUTF8("轨道声像");
            c.beforeValue = bc.pan;
            c.afterValue = tc.pan;
            c.beforeText = juce::String(bc.pan, 2);
            c.afterText = juce::String(tc.pan, 2);
            c.confidence = juce::jlimit(0.55, 0.88, roleConf);
            c.evidence = evidenceMap["pan:" + src.trackId];
            out.changes.push_back(std::move(c));
        }

        for (size_t s = 0; s < src.sends.size() && s < tc.sendDbs.size(); ++s) {
            if (std::abs(tc.sendDbs[s] - bc.sendDbs[s]) >= 0.1) {
                MixParameterChange c;
                c.changeId = makeChangeId();
                c.groupId = makeGroupId();
                c.trackId = src.trackId;
                c.trackName = src.name;
                c.actionKind = "send_level";
                c.category = "spatial";
                c.returnId = src.sends[s].returnId;
                c.parameterId = "send:" + src.sends[s].returnId;
                c.parameterName = juce::String::fromUTF8("发送至 ") + src.sends[s].returnName;
                c.unit = "dB";
                c.beforeValue = bc.sendDbs[s];
                c.afterValue = tc.sendDbs[s];
                c.beforeText = juce::String(bc.sendDbs[s], 1) + " dB";
                c.afterText = juce::String(tc.sendDbs[s], 1) + " dB";
                c.confidence = 0.72;
                c.evidence = evidenceMap["send:" + src.trackId + ":" + src.sends[s].returnId];
                out.changes.push_back(std::move(c));
            }
        }

        if (tc.useGate) {
            emitDeviceParams(src.trackId, src.name, "dynamics", "afm_gate", {}, gateSpecs,
                             defaultGate.data(), tc.gateValues.data(), 0.80, evidenceMap["gate:" + src.trackId]);
        }
        if (tc.useEq) {
            // If track already had an afm_spectral_eq with free bands, merge into free bands so we don't stack duplicate EQs!
            if (src.existingEqId.isNotEmpty() && !src.eqAutomatedOrMacro) {
                auto merged = src.existingEqValues;
                bool fitsExisting = true;
                for (int b = 0; b < builtin::eqBands; ++b) {
                    const size_t base = (size_t)(b * builtin::eqBandParameters);
                    if (tc.eqValues[base + builtin::eqEnabled] >= 0.5f) {
                        const int slot = findFreeEqBand(merged, 0);
                        if (slot < 0) { fitsExisting = false; break; }
                        std::copy_n(tc.eqValues.data() + base, builtin::eqBandParameters,
                                    merged.data() + slot * builtin::eqBandParameters);
                    }
                }
                if (fitsExisting) {
                    emitDeviceParams(src.trackId, src.name, "eq", "afm_spectral_eq", src.existingEqId, eqSpecs,
                                     src.existingEqValues.data(), merged.data(),
                                     juce::jlimit(0.60, 0.90, roleConf), evidenceMap["eq:" + src.trackId]);
                } else {
                    emitDeviceParams(src.trackId, src.name, "eq", "afm_spectral_eq", {}, eqSpecs,
                                     defaultEq.data(), tc.eqValues.data(),
                                     juce::jlimit(0.60, 0.90, roleConf), evidenceMap["eq:" + src.trackId]);
                }
            } else {
                emitDeviceParams(src.trackId, src.name, "eq", "afm_spectral_eq", {}, eqSpecs,
                                 defaultEq.data(), tc.eqValues.data(),
                                 juce::jlimit(0.60, 0.90, roleConf), evidenceMap["eq:" + src.trackId]);
            }
        }
        if (tc.useCompressor) {
            emitDeviceParams(src.trackId, src.name, "dynamics", "afm_compressor", {}, compSpecs,
                             defaultComp.data(), tc.compressorValues.data(), 0.78, evidenceMap["comp:" + src.trackId]);
        }
        if (tc.useDeesser) {
            emitDeviceParams(src.trackId, src.name, "dynamics", "afm_deesser", {}, deessSpecs,
                             defaultDeess.data(), tc.deesserValues.data(), 0.76, evidenceMap["deess:" + src.trackId]);
        }
        if (tc.useMultiband) {
            emitDeviceParams(src.trackId, src.name, "dynamics", "afm_multiband", {}, mbSpecs,
                             defaultMb.data(), tc.multibandValues.data(), 0.78, evidenceMap["mb:" + src.trackId]);
        }
        if (tc.useSaturator) {
            emitDeviceParams(src.trackId, src.name, "dynamics", "afm_saturator", {}, satSpecs,
                             defaultSat.data(), tc.saturatorValues.data(), 0.75, evidenceMap["sat:" + src.trackId]);
        }
    }

    const auto masterName = juce::String::fromUTF8("总输出母线");
    if (current.master.useEq) {
        emitDeviceParams("master", masterName, "mastering", "afm_spectral_eq", {}, eqSpecs,
                         defaultEq.data(), current.master.eqValues.data(), 0.85, evidenceMap["master:eq"]);
    }
    if (current.master.useMultiband) {
        emitDeviceParams("master", masterName, "mastering", "afm_multiband", {}, mbSpecs,
                         defaultMb.data(), current.master.multibandValues.data(), 0.78, evidenceMap["master:mb"]);
    }
    if (current.master.useLimiter) {
        emitDeviceParams("master", masterName, "mastering", "afm_limiter", {}, limSpecs,
                         defaultLim.data(), current.master.limiterValues.data(), 0.92, evidenceMap["master:limiter"]);
    }

    // Space: shared reverb and delay returns. The objective above can't hear returns that don't exist yet, so these
    // are rule-based by role and goal: a send per track that suits it, onto an existing reverb / delay return, or
    // onto a new one the plan creates (create_return, then its device settings, then the sends).
    {
        const ReturnSolveInfo* reverbReturn = nullptr;
        const ReturnSolveInfo* delayReturn = nullptr;
        for (const auto& r : request.returns) {
            if (r.reverb && !reverbReturn) reverbReturn = &r;
            if (r.delay && !delayReturn) delayReturn = &r;
        }
        const double none = std::numeric_limits<double>::quiet_NaN();
        auto reverbFor = [&](TrackRole role) {
            switch (role) {
                case TrackRole::vocal: return -14.0;
                case TrackRole::snare: return -19.0;
                case TrackRole::pad: return -17.0;
                case TrackRole::keys: return -20.0;
                case TrackRole::guitar: return -21.0;
                case TrackRole::synth: return -22.0;
                case TrackRole::drums: return -24.0;
                case TrackRole::fx: return -18.0;
                default: return none;
            }
        };
        auto delayFor = [&](TrackRole role) {
            switch (role) {
                case TrackRole::vocal: return -22.0;
                case TrackRole::guitar: return -25.0;
                case TrackRole::synth: return -25.0;
                case TrackRole::fx: return -22.0;
                default: return none;
            }
        };
        const double goalOffset = request.goal == MixGoal::wide ? 2.0 : request.goal == MixGoal::punchy ? -3.0
            : request.goal == MixGoal::vocalFocus ? -1.5 : 0.0;
        auto planSpace = [&](bool reverb, const ReturnSolveInfo* existing) {
            struct Send { size_t track; double db; };
            std::vector<Send> sends;
            for (size_t t = 0; t < request.tracks.size() && t < out.trackReports.size(); ++t) {
                const auto& src = request.tracks[t];
                if (src.kind == "group" || src.kind == "return" || src.vcaControlled) continue;
                const auto role = out.trackReports[t].detectedRole;
                double db = reverb ? reverbFor(role) : delayFor(role);
                if (std::isnan(db)) continue;
                if (reverb && role == TrackRole::vocal && request.goal == MixGoal::vocalFocus) db += 1.5;   // a little more air on the lead
                db = std::round((db + goalOffset) * 2.0) / 2.0;
                bool already = false;
                for (const auto& s : src.sends)
                    for (const auto& r : request.returns)
                        if (s.returnId == r.returnId && (reverb ? r.reverb : r.delay)) already = true;
                if (!already) sends.push_back({t, db});
            }
            if (sends.empty()) return;
            const auto groupId = makeGroupId();
            const auto placeholder = juce::String(reverb ? "new:reverb" : "new:delay");
            const auto returnName = existing ? existing->name : juce::String::fromUTF8(reverb ? "混响" : "延迟");
            const auto returnId = existing ? existing->returnId : placeholder;
            if (!existing) {
                MixParameterChange c;
                c.changeId = makeChangeId(); c.groupId = groupId;
                c.trackId = placeholder; c.trackName = returnName;
                c.actionKind = "create_return"; c.category = "spatial";
                c.deviceType = reverb ? "afm_reverb" : "afm_delay";
                c.parameterName = juce::String::fromUTF8(reverb ? "新建混响返回轨" : "新建延迟返回轨");
                c.beforeText = juce::String::fromUTF8("没有"); c.afterText = returnName;
                c.afterValue = 1.0; c.confidence = .66;
                c.evidence = juce::String::fromUTF8(reverb
                    ? "工程里还没有混响返回轨；共用一个混响返回比逐轨插混响更省资源，也让各轨处在同一个空间里"
                    : "工程里还没有延迟返回轨；给人声和主奏加一点同步延迟，可以在不加混响量的情况下增加纵深");
                out.changes.push_back(std::move(c));
                // The return's device runs fully wet; the sends set how much of each track goes in.
                const auto specs = builtin::parameterSpecs(reverb ? builtin::DynamicsKind::reverb : builtin::DynamicsKind::delay);
                const auto defaults = builtin::defaultValues(reverb ? builtin::DynamicsKind::reverb : builtin::DynamicsKind::delay);
                auto values = defaults;
                auto setValue = [&](const char* id, float value) {
                    for (size_t i = 0; i < specs.size(); ++i) if (juce::String(specs[i].id) == id) values[i] = value;
                };
                setValue("mix", 1.0f);
                if (reverb) {
                    const float decay = request.goal == MixGoal::punchy ? 1.3f : request.goal == MixGoal::wide ? 2.4f
                        : request.goal == MixGoal::warm ? 2.1f : 1.8f;
                    setValue("decay", decay); setValue("predelay", 25); setValue("lowCut", 200); setValue("highCut", 9000);
                } else {
                    setValue("sync", 1); setValue("division", 6); setValue("feedback", 25); setValue("pingPong", 1);
                    setValue("lowCut", 250); setValue("highCut", 6000);
                }
                for (size_t i = 0; i < specs.size(); ++i) {
                    if (std::abs(values[i] - defaults[i]) <= 1.0e-4f) continue;
                    MixParameterChange p;
                    p.changeId = makeChangeId(); p.groupId = groupId;
                    p.trackId = placeholder; p.trackName = returnName;
                    p.actionKind = "plugin_param"; p.category = "spatial";
                    p.deviceType = reverb ? "afm_reverb" : "afm_delay";
                    p.parameterId = specs[i].id; p.parameterName = juce::String::fromUTF8(specs[i].name);
                    p.unit = juce::String::fromUTF8(specs[i].unit);
                    p.beforeValue = defaults[i]; p.afterValue = values[i];
                    p.beforeText = juce::String(defaults[i], 2); p.afterText = juce::String(values[i], 2);
                    p.confidence = .66;
                    p.evidence = juce::String::fromUTF8("返回轨上的效果器全湿输出");
                    out.changes.push_back(std::move(p));
                }
            }
            for (const auto& s : sends) {
                const auto& src = request.tracks[s.track];
                MixParameterChange c;
                c.changeId = makeChangeId(); c.groupId = groupId;
                c.trackId = src.trackId; c.trackName = src.name;
                c.actionKind = "send_level"; c.category = "spatial";
                c.returnId = returnId;
                c.parameterId = "send:" + returnId;
                c.parameterName = juce::String::fromUTF8("发送至 ") + returnName;
                c.unit = "dB";
                c.beforeValue = -100.0; c.afterValue = s.db;
                c.beforeText = juce::String::fromUTF8("无发送"); c.afterText = juce::String(s.db, 1) + " dB";
                c.confidence = .62;
                c.evidence = juce::String::fromUTF8("按「") + juce::String::fromUTF8(roleDisplayName(out.trackReports[s.track].detectedRole))
                    + juce::String::fromUTF8("」的常用发送量") + (goalOffset != 0 ? juce::String::fromUTF8("，并按混音目标调整") : juce::String());
                out.changes.push_back(std::move(c));
            }
        };
        planSpace(true, reverbReturn);
        planSpace(false, delayReturn);
    }

    notify(1.0, "智能混音与母带方案计算完成");
    return out;
}

namespace {
juce::var makeObj(std::initializer_list<std::pair<juce::Identifier, juce::var>> fields) {
    auto* o = new juce::DynamicObject();
    for (const auto& [k, v] : fields) o->setProperty(k, v);
    return juce::var(o);
}

juce::var serializeMetrics(const TrackMetrics& m) {
    juce::Array<juce::var> relBands, absBands, msBands, resArr;
    for (int b = 0; b < kSpectralBandCount; ++b) {
        relBands.add(sanitize(m.bandRelDb[(size_t)b], -60.0));
        absBands.add(sanitize(m.bandAbsDb[(size_t)b], kFloorDb));
        msBands.add(sanitize(m.bandSideToMidDb[(size_t)b], -60.0));
    }
    for (const auto& r : m.resonances) {
        resArr.add(makeObj({
            {"frequencyHz", r.frequencyHz},
            {"prominenceDb", r.prominenceDb},
            {"persistence", r.persistence},
            {"suggestedQ", r.suggestedQ},
            {"suggestedCutDb", r.suggestedCutDb}
        }));
    }
    return makeObj({
        {"durationSeconds", m.durationSeconds},
        {"integratedLufs", sanitize(m.integratedLufs, kFloorDb)},
        {"shortTermMedianLufs", sanitize(m.shortTermMedianLufs, kFloorDb)},
        {"shortTermP95Lufs", sanitize(m.shortTermP95Lufs, kFloorDb)},
        {"momentaryMaxLufs", sanitize(m.momentaryMaxLufs, kFloorDb)},
        {"lraLu", sanitize(m.lraLu)},
        {"truePeakDbTp", sanitize(m.truePeakDbTp, kFloorDb)},
        {"samplePeakDbFs", sanitize(m.samplePeakDbFs, kFloorDb)},
        {"activeRmsDbFs", sanitize(m.activeRmsDbFs, kFloorDb)},
        {"dutyCycle", sanitize(m.dutyCycle)},
        {"crestFactorDb", sanitize(m.crestFactorDb)},
        {"plrDb", sanitize(m.plrDb)},
        {"noiseFloorDbFs", sanitize(m.noiseFloorDbFs, kFloorDb)},
        {"dcOffset", sanitize(m.dcOffset)},
        {"clippedSamples", m.clippedSamples},
        {"silent", m.silent},
        {"sparse", m.sparse},
        {"bandRelDb", relBands},
        {"bandAbsDb", absBands},
        {"bandSideToMidDb", msBands},
        {"spectralCentroidHz", sanitize(m.spectralCentroidHz)},
        {"spectralTiltDbPerOct", sanitize(m.spectralTiltDbPerOct)},
        {"sideToMidDb", sanitize(m.sideToMidDb, -60.0)},
        {"lrBalanceDb", sanitize(m.lrBalanceDb)},
        {"stereoCorrelation", sanitize(m.stereoCorrelation, 1.0)},
        {"lowMonoCorrelation", sanitize(m.lowMonoCorrelation, 1.0)},
        {"lowMonoDropDb", sanitize(m.lowMonoDropDb)},
        {"resonances", resArr}
    });
}

juce::var serializeObjective(const ObjectiveBreakdown& o) {
    return makeObj({
        {"spectral", sanitize(o.spectral)},
        {"dynamics", sanitize(o.dynamics)},
        {"spatial", sanitize(o.spatial)},
        {"masking", sanitize(o.masking)},
        {"regularization", sanitize(o.regularization)},
        {"complexity", sanitize(o.complexity)},
        {"limiterPenalty", sanitize(o.limiterPenalty)},
        {"total", sanitize(o.total)}
    });
}
} // namespace

juce::var serializeMixPlan(const MixSolveOutput& output) {
    juce::Array<juce::var> segs, tracks, maskings, phases, changes, pruned, warnings;
    for (const auto& s : output.segments) {
        segs.add(makeObj({
            {"startSeconds", s.startSeconds},
            {"endSeconds", s.endSeconds},
            {"kind", s.kind},
            {"activityDb", s.activityDb}
        }));
    }
    for (const auto& tr : output.trackReports) {
        juce::Array<juce::var> tw;
        for (const auto& w : tr.warnings) tw.add(w);
        tracks.add(makeObj({
            {"trackId", tr.trackId},
            {"trackName", tr.trackName},
            {"kind", tr.kind},
            {"role", roleId(tr.detectedRole)},
            {"roleLabel", juce::String::fromUTF8(roleDisplayName(tr.detectedRole))},
            {"roleUserConfirmed", tr.roleUserConfirmed},
            {"roleConfidence", tr.roleConfidence},
            {"before", serializeMetrics(tr.before)},
            {"after", serializeMetrics(tr.after)},
            {"warnings", tw}
        }));
    }
    for (const auto& mc : output.maskingConflicts) {
        maskings.add(makeObj({
            {"maskerTrackId", mc.maskerTrackId},
            {"maskerTrackName", mc.maskerTrackName},
            {"maskedTrackId", mc.maskedTrackId},
            {"maskedTrackName", mc.maskedTrackName},
            {"bandIndex", mc.bandIndex},
            {"centerFrequencyHz", mc.centerFrequencyHz},
            {"severity", mc.severity},
            {"cooccurrence", mc.cooccurrence},
            {"dynamicConflict", mc.dynamicConflict},
            {"summary", mc.summary}
        }));
    }
    for (const auto& lp : output.lowEndPhaseReports) {
        phases.add(makeObj({
            {"anchorTrackId", lp.anchorTrackId},
            {"anchorTrackName", lp.anchorTrackName},
            {"targetTrackId", lp.targetTrackId},
            {"targetTrackName", lp.targetTrackName},
            {"sharedEvents", lp.sharedEvents},
            {"zeroLagCorrelation", lp.zeroLagCorrelation},
            {"bestLagMs", lp.bestLagMs},
            {"bestCorrelation", lp.bestCorrelation},
            {"eventAgreement", lp.eventAgreement},
            {"polarityFlipGainDb", lp.polarityFlipGainDb},
            {"recommendPolarityFlip", lp.recommendPolarityFlip},
            {"variablePitchPhase", lp.variablePitchPhase},
            {"summary", lp.summary}
        }));
    }
    for (const auto& ch : output.changes) {
        changes.add(makeObj({
            {"changeId", ch.changeId},
            {"groupId", ch.groupId},
            {"trackId", ch.trackId},
            {"trackName", ch.trackName},
            {"actionKind", ch.actionKind},
            {"category", ch.category},
            {"deviceType", ch.deviceType},
            {"deviceId", ch.deviceId},
            {"returnId", ch.returnId},
            {"parameterId", ch.parameterId},
            {"parameterName", ch.parameterName},
            {"unit", ch.unit},
            {"beforeValue", ch.beforeValue},
            {"afterValue", ch.afterValue},
            {"beforeText", ch.beforeText},
            {"afterText", ch.afterText},
            {"confidence", ch.confidence},
            {"evidence", ch.evidence}
        }));
    }
    for (const auto& pr : output.pruned) {
        pruned.add(makeObj({
            {"trackId", pr.trackId},
            {"trackName", pr.trackName},
            {"description", pr.description},
            {"fitDelta", pr.fitDelta},
            {"holdoutDelta", pr.holdoutDelta},
            {"reason", pr.reason}
        }));
    }
    for (const auto& w : output.globalWarnings) warnings.add(w);

    return makeObj({
        {"goal", goalId(output.goal)},
        {"goalLabel", juce::String::fromUTF8(goalDisplayName(output.goal))},
        {"sampleRate", output.sampleRate},
        {"startSeconds", output.startSeconds},
        {"durationSeconds", output.durationSeconds},
        {"tapPosition", output.tapPosition},
        {"projectRevision", output.projectRevision},
        {"sourceFingerprint", output.sourceFingerprint},
        {"referenceFingerprint", output.referenceFingerprint},
        {"seed", (juce::int64)output.seed},
        {"candidateEvaluations", output.candidateEvaluations},
        {"maxEvaluations", output.maxEvaluations},
        {"limiterMaxReductionDb", output.limiterMaxReductionDb},
        {"hasReference", output.hasReference},
        {"referenceName", output.referenceName},
        {"referenceMetrics", serializeMetrics(output.referenceMetrics)},
        {"arrangementMismatchWarning", output.arrangementMismatchWarning},
        {"arrangementMismatchReason", output.arrangementMismatchReason},
        {"segments", segs},
        {"tracks", tracks},
        {"maskingConflicts", maskings},
        {"lowEndPhaseReports", phases},
        {"warnings", warnings},
        {"beforeMaster", serializeMetrics(output.beforeMaster)},
        {"afterMaster", serializeMetrics(output.afterMaster)},
        {"beforeFit", serializeMetrics(output.beforeFit)},
        {"afterFit", serializeMetrics(output.afterFit)},
        {"beforeHoldout", serializeMetrics(output.beforeHoldout)},
        {"afterHoldout", serializeMetrics(output.afterHoldout)},
        {"fitBeforeObjective", serializeObjective(output.fitBeforeObjective)},
        {"fitAfterObjective", serializeObjective(output.fitAfterObjective)},
        {"holdoutBeforeObjective", serializeObjective(output.holdoutBeforeObjective)},
        {"holdoutAfterObjective", serializeObjective(output.holdoutAfterObjective)},
        {"holdoutImprovedOrNeutral", output.holdoutImprovedOrNeutral},
        {"audition", makeObj({
            {"matchedLufs", output.audition.matchedLufs},
            {"beforeGainDb", output.audition.beforeGainDb},
            {"afterGainDb", output.audition.afterGainDb},
            {"referenceGainDb", output.audition.referenceGainDb},
            {"commonHeadroomTrimDb", output.audition.commonHeadroomTrimDb}
        })},
        {"changes", changes},
        {"pruned", pruned}
    });
}

} // namespace afm::mix
