#include "SynthDSP.h"
#include "SamplerDSP.h"
#include <complex>
#include <stdexcept>
#include <deque>
#include <string>

namespace afm::synth {
using namespace juce;
namespace {
constexpr double pi = MathConstants<double>::pi;
constexpr const char* tableChoices = "基础形状|脉宽|模拟锯齿|谐波扫描|方波扫描|元音|风琴|调频|硬同步|数字|自定义";
constexpr const char* warpChoices = "无|同步|弯曲+|弯曲-|脉宽挤压|镜像|量化|调频|环形调制";
constexpr const char* routeChoices = "滤波1|滤波2|两个滤波|直出";
constexpr const char* filterChoices = "低通12|低通24|高通12|高通24|带通|陷波|峰值|梯形低通|梳状+|梳状-|元音";
constexpr const char* lfoShapeChoices = "正弦|三角|锯齿上升|锯齿下降|方波|采样保持|平滑随机|自定义";
// Appended entries keep stored indices meaning the same: dotted and triplet halves, dotted 1/16, 1/32 triplet, 1/64.
constexpr const char* lfoDivisionChoices = "8小节|4小节|2小节|1小节|1/2|1/4附点|1/4|1/4三连|1/8附点|1/8|1/8三连|1/16|1/16三连|1/32"
    "|1/2附点|1/2三连|1/16附点|1/32三连|1/64";
constexpr double lfoDivisionBeats[]{32, 16, 8, 4, 2, 1.5, 1, 2.0 / 3, .75, .5, 1.0 / 3, .25, 1.0 / 6, .125, 3, 4.0 / 3, .375, 1.0 / 12, .0625};
constexpr int lfoDivisionCount = (int)std::size(lfoDivisionBeats);
constexpr const char* arpRateChoices = "1/1|1/2|1/4|1/4三连|1/8|1/8三连|1/16|1/16三连|1/32|1/4附点|1/8附点|1/16附点";
constexpr double arpRateBeats[]{4, 2, 1, 2.0 / 3, .5, 1.0 / 3, .25, 1.0 / 6, .125, 1.5, .75, .375};
constexpr const char* arpModeChoices = "上行|下行|上下|下上|按弹奏|随机|和弦";
enum ArpMode { arpUp, arpDown, arpUpDown, arpDownUp, arpPlayed, arpRandom, arpChord };
constexpr const char* delayDivisionChoices = "1/1|1/2|1/4附点|1/4|1/4三连|1/8附点|1/8|1/8三连|1/16|1/16三连|1/32";
constexpr double delayDivisionBeats[]{4, 2, 1.5, 1, 2.0 / 3, .75, .5, 1.0 / 3, .25, 1.0 / 6, .125};
constexpr const char* sourceChoices = "无|包络1|包络2|包络3|LFO1|LFO2|LFO3|LFO4|力度|音符|弯音|调制轮|触后|随机|宏1|宏2|宏3|宏4|MPE 滑动"
    "|包络4|LFO5|LFO6|宏5|宏6|宏7|宏8";
enum Warp { warpNone, warpSync, warpBendPlus, warpBendMinus, warpSqueeze, warpMirror, warpQuantize, warpFm, warpRing };
enum Route { routeFilter1, routeFilter2, routeBoth, routeDirect };
enum FilterKind { fLp12, fLp24, fHp12, fHp24, fBandpass, fNotch, fPeak, fLadder, fCombPlus, fCombMinus, fFormant };
enum Table { tBasic, tPwm, tAnalogSaw, tHarmonics, tSquareSweep, tVowel, tOrgan, tFm, tSync, tDigital };

std::string targetChoices() {
    std::string text = "无|全局音高";
    for (const char* letter : {"A", "B", "C"})
        for (const char* name : {"音高", "波表位置", "扭曲量", "失谐", "混合", "声像", "音量"})
            text += std::string("|") + letter + " " + name;
    for (const char* name : {"次振荡器音量", "噪声音量", "滤波1 截止", "滤波1 共振", "滤波1 驱动", "滤波1 混合",
             "滤波2 截止", "滤波2 共振", "滤波2 驱动", "滤波2 混合", "LFO1 速率", "LFO2 速率", "LFO3 速率", "LFO4 速率",
             "失真驱动", "失真混合", "合唱混合", "移相混合", "延迟混合", "延迟反馈", "混响混合", "音量", "声像",
             "均衡中频增益", "压缩深度", "A 扭曲2量", "B 扭曲2量", "C 扭曲2量", "LFO5 速率", "LFO6 速率"})
        text += std::string("|") + name;
    return text;
}

struct SpecTable {
    std::deque<std::string> text;
    std::vector<ParameterSpec> specs;
    Settings defaults{};
    const char* keep(std::string value) { text.push_back(std::move(value)); return text.back().c_str(); }
    void number(const std::string& id, const std::string& name, float lo, float hi, float initial, const char* unit = "", float step = 0) {
        specs.push_back({keep(id), keep(name), lo, hi, initial, step, unit, ""});
    }
    void choice(const std::string& id, const std::string& name, const char* choices, float initial) {
        const auto count = StringArray::fromTokens(String::fromUTF8(choices), "|", "").size();
        specs.push_back({keep(id), keep(name), 0, (float)(count - 1), initial, 1, "", choices});
    }
    void toggle(const std::string& id, const std::string& name, bool on) { choice(id, name, "关|开", on ? 1.0f : 0.0f); }
};

void build(SpecTable& t) {
    t.number("master", "主音量", -48, 12, -6, "dB");
    t.number("polyphony", "复音数", 1, (float)maxPolyphony, 16, "", 1);
    t.choice("voiceMode", "发声模式", "复音|单音|连奏", 0);
    t.number("glide", "滑音时间", 0, 5000, 0, "ms");
    t.number("bendRange", "弯音范围", 0, 24, 2, "st", 1);
    t.number("velocity", "力度灵敏度", 0, 1, .5f);
    t.number("transpose", "移调", -24, 24, 0, "st", 1);
    t.choice("filterRouting", "滤波连接", "并联|串联", 0);
    t.toggle("mpe", "MPE", false);
    t.number("mpeBendRange", "MPE 弯音范围", 0, 96, 48, "st", 1);
    // 高品质: the voices (oscillators, warps, filters) run at twice the sample rate.
    t.choice("quality", "音质", "标准|高品质 2x", 0);
    // Glide curve: -1 fast start (exponential approach), 0 linear in pitch, +1 slow start. 仅连奏: glide only from a held key.
    t.number("glideCurve", "滑音曲线", -1, 1, 0);
    t.choice("glideMode", "滑音方式", "总是|仅连奏", 0);
    // Velocity / key curves shape the 力度 and 音符 modulation sources and the velocity-to-level response:
    // 0 linear, + bends towards the top (soft notes weaker), - towards the bottom.
    t.number("velocityCurve", "力度曲线", -1, 1, 0);
    t.number("noteCurve", "音符曲线", -1, 1, 0);
    t.toggle("arp.on", "琶音器开关", false);
    t.choice("arp.mode", "琶音模式", arpModeChoices, 0);
    t.choice("arp.rate", "琶音速率", arpRateChoices, 6);
    t.number("arp.octaves", "琶音八度", 1, 4, 1, "oct", 1);
    t.number("arp.gate", "琶音时值", .05f, 1, .5f);
    t.number("arp.swing", "琶音摇摆", 0, .75f, 0);
    t.toggle("arp.latch", "琶音保持", false);
    for (int i = 0; i < oscillators; ++i) {
        const std::string letter(1, (char)('a' + i)), p = letter + ".", n = std::string("振荡器") + (char)('A' + i) + " ";
        t.toggle(p + "on", n + "开关", i == 0);
        t.choice(p + "table", n + "波表", tableChoices, 0);
        t.number(p + "position", n + "波表位置", 0, 1, 2.0f / 3);
        t.choice(p + "warp", n + "扭曲模式", warpChoices, 0);
        t.number(p + "warpAmount", n + "扭曲量", 0, 1, 0);
        t.number(p + "octave", n + "八度", -4, 4, 0, "oct", 1);
        t.number(p + "semi", n + "半音", -12, 12, 0, "st", 1);
        t.number(p + "fine", n + "微调", -100, 100, 0, "ct");
        t.number(p + "unison", n + "齐奏声部", 1, (float)maxUnison, 1, "", 1);
        t.number(p + "detune", n + "齐奏失谐", 0, 1, .25f);
        t.number(p + "blend", n + "齐奏混合", 0, 1, .75f);
        t.number(p + "width", n + "齐奏宽度", 0, 1, 1);
        t.number(p + "phase", n + "起始相位", 0, 360, 0, "°");
        t.number(p + "randomPhase", n + "随机相位", 0, 1, 1);
        t.number(p + "level", n + "音量", 0, 1, .75f);
        t.number(p + "pan", n + "声像", -1, 1, 0);
        t.choice(p + "route", n + "输出", routeChoices, 0);
        // Source of the FM / ring-mod warps. 默认: A <- B, B and C <- A (each falls back to its own sine when the source is off).
        t.choice(p + "fmSource", n + "调频来源", "默认|A|B|C|次振荡器|噪声", 0);
        // Second warp stage, applied after the first (phase warps chain; quantize and ring act on the output).
        t.choice(p + "warp2", n + "扭曲模式2", warpChoices, 0);
        t.number(p + "warp2Amount", n + "扭曲量2", 0, 1, 0);
    }
    t.toggle("sub.on", "次振荡器开关", false);
    t.choice("sub.shape", "次振荡器波形", "正弦|三角|锯齿|方波", 0);
    t.number("sub.octave", "次振荡器八度", -2, 0, -1, "oct", 1);
    t.number("sub.level", "次振荡器音量", 0, 1, .5f);
    t.number("sub.pan", "次振荡器声像", -1, 1, 0);
    t.choice("sub.route", "次振荡器输出", routeChoices, 0);
    t.toggle("noise.on", "噪声开关", false);
    t.choice("noise.type", "噪声类型", "白噪声|粉噪声|噼啪", 0);
    t.number("noise.color", "噪声音色", -1, 1, 0);
    t.number("noise.level", "噪声音量", 0, 1, .25f);
    t.number("noise.pan", "噪声声像", -1, 1, 0);
    t.choice("noise.route", "噪声输出", routeChoices, 0);
    for (int i = 0; i < filters; ++i) {
        const auto p = "f" + std::to_string(i + 1) + ".", n = "滤波" + std::to_string(i + 1) + " ";
        t.toggle(p + "on", n + "开关", i == 0);
        t.choice(p + "type", n + "类型", filterChoices, i == 0 ? (float)fLp24 : (float)fHp12);
        t.number(p + "cutoff", n + "截止频率", 20, 20000, i == 0 ? 20000.0f : 20.0f, "Hz");
        t.number(p + "resonance", n + "共振", 0, 1, .1f);
        t.number(p + "drive", n + "驱动", 0, 36, 0, "dB");
        t.number(p + "keytrack", n + "键位跟踪", 0, 1, 0);
        t.number(p + "envAmount", n + "包络2深度", -96, 96, 0, "st");
        t.number(p + "mix", n + "混合", 0, 1, 1);
        // Audio-rate cutoff modulation: +/-1 = +/-4 octaves at full source level.
        t.number(p + "fm", n + "音频调制", -1, 1, 0);
        t.choice(p + "fmSource", n + "音频调制来源", "A|B|C|次振荡器|噪声", 0);
    }
    for (int i = 0; i < envelopes; ++i) {
        const auto p = "env" + std::to_string(i + 1) + ".", n = "包络" + std::to_string(i + 1) + (i == 0 ? "（音量）" : " ");
        t.number(p + "attack", n + "起音", 0, 20000, 2, "ms");
        t.number(p + "hold", n + "保持", 0, 5000, 0, "ms");
        t.number(p + "decay", n + "衰减", 1, 20000, i == 0 ? 300.0f : 500.0f, "ms");
        t.number(p + "sustain", n + "延音", 0, 1, i == 0 ? 1.0f : 0.0f);
        t.number(p + "release", n + "释放", 1, 20000, i == 0 ? 150.0f : 300.0f, "ms");
        t.number(p + "curve", n + "曲线", 0, 1, .5f);
    }
    for (int i = 0; i < lfos; ++i) {
        const auto p = "lfo" + std::to_string(i + 1) + ".", n = "LFO" + std::to_string(i + 1) + " ";
        t.choice(p + "shape", n + "波形", lfoShapeChoices, 0);
        t.number(p + "rate", n + "速率", .01f, 50, 2, "Hz");
        t.toggle(p + "sync", n + "节拍同步", false);
        t.choice(p + "division", n + "节拍", lfoDivisionChoices, 6);
        t.choice(p + "mode", n + "触发", "自由|重触发|单次", 1);
        t.number(p + "phase", n + "相位", 0, 360, 0, "°");
        t.number(p + "fade", n + "淡入", 0, 10000, 0, "ms");
        t.number(p + "delay", n + "延迟", 0, 10000, 0, "ms");
        t.number(p + "smooth", n + "平滑", 0, 1, 0);
    }
    for (int i = 0; i < macros; ++i) t.number("macro" + std::to_string(i + 1), "宏" + std::to_string(i + 1), 0, 1, 0);
    const char* targets = t.keep(targetChoices());
    for (int i = 0; i < slots; ++i) {
        const auto p = "m" + std::to_string(i + 1) + ".", n = "调制" + std::to_string(i + 1) + " ";
        t.choice(p + "source", n + "来源", sourceChoices, 0);
        t.choice(p + "via", n + "辅助来源", sourceChoices, 0);
        t.choice(p + "target", n + "目标", targets, 0);
        t.number(p + "amount", n + "深度", -1, 1, 0);
    }
    t.toggle("dist.on", "失真开关", false);
    t.choice("dist.type", "失真类型", "软削波|硬削波|折叠|电子管|位深压缩|降采样", 0);
    t.number("dist.drive", "失真驱动", 0, 36, 12, "dB");
    t.number("dist.mix", "失真混合", 0, 1, 1);
    t.toggle("chorus.on", "合唱开关", false);
    t.number("chorus.rate", "合唱速率", .05f, 5, .8f, "Hz");
    t.number("chorus.depth", "合唱深度", 0, 1, .5f);
    t.number("chorus.mix", "合唱混合", 0, 1, .5f);
    t.toggle("phaser.on", "移相开关", false);
    t.number("phaser.rate", "移相速率", .02f, 10, .5f, "Hz");
    t.number("phaser.depth", "移相深度", 0, 1, .6f);
    t.number("phaser.feedback", "移相反馈", 0, .95f, .5f);
    t.number("phaser.mix", "移相混合", 0, 1, .5f);
    t.toggle("delay.on", "延迟开关", false);
    t.toggle("delay.sync", "延迟同步", true);
    t.number("delay.time", "延迟时间", 1, 2000, 375, "ms");
    t.choice("delay.division", "延迟节拍", delayDivisionChoices, 5);
    t.number("delay.feedback", "延迟反馈", 0, .95f, .35f);
    t.toggle("delay.pingPong", "乒乓延迟", true);
    t.number("delay.tone", "延迟音色", 500, 20000, 6000, "Hz");
    t.number("delay.mix", "延迟混合", 0, 1, .25f);
    t.toggle("reverb.on", "混响开关", false);
    t.number("reverb.size", "混响大小", 0, 1, .6f);
    t.number("reverb.decay", "混响衰减", .1f, 20, 2.5f, "s");
    t.number("reverb.damping", "混响阻尼", 0, 1, .5f);
    t.number("reverb.mix", "混响混合", 0, 1, .25f);
    t.toggle("eq.on", "均衡开关", false);
    t.number("eq.lowFreq", "均衡低频频率", 20, 1000, 120, "Hz");
    t.number("eq.lowGain", "均衡低频增益", -18, 18, 0, "dB");
    t.number("eq.midFreq", "均衡中频频率", 100, 10000, 1000, "Hz");
    t.number("eq.midGain", "均衡中频增益", -18, 18, 0, "dB");
    t.number("eq.midQ", "均衡中频 Q", .3f, 8, .9f);
    t.number("eq.highFreq", "均衡高频频率", 1000, 20000, 6000, "Hz");
    t.number("eq.highGain", "均衡高频增益", -18, 18, 0, "dB");
    // OTT-style 3-band upward + downward compressor (crossovers 120 Hz / 2.5 kHz).
    t.toggle("comp.on", "多段压缩开关", false);
    t.number("comp.depth", "多段压缩深度", 0, 1, .7f);
    t.number("comp.time", "多段压缩时间", .1f, 10, 1, "x");
    t.number("comp.upward", "多段压缩上压", 0, 1, .7f);
    t.number("comp.downward", "多段压缩下压", 0, 1, 1);
    t.number("comp.gain", "多段压缩输出", -12, 12, 0, "dB");
    jassert((int)t.specs.size() == parameterCount);
    for (size_t i = 0; i < t.specs.size() && i < t.defaults.size(); ++i) t.defaults[i] = t.specs[i].initial;
}

const SpecTable& specTable() {
    static const std::unique_ptr<SpecTable> table = [] {
        auto t = std::make_unique<SpecTable>();
        build(*t);
        return t;
    }();
    return *table;
}

// ---------------- shared helpers ----------------
inline float fastTanh(float x) noexcept {
    if (x > 3) return 1;
    if (x < -3) return -1;
    const auto x2 = x * x;
    return x * (27 + x2) / (27 + 9 * x2);
}
inline float clamp01(float x) noexcept { return jlimit(0.0f, 1.0f, x); }
inline float dbToGain(float db) noexcept { return std::pow(10.0f, db * .05f); }
struct PanGains { float left = 1, right = 1; };
inline PanGains panGains(float pan) noexcept {
    const auto angle = (jlimit(-1.0f, 1.0f, pan) + 1) * (float)pi * .25f;
    return {std::cos(angle) * MathConstants<float>::sqrt2, std::sin(angle) * MathConstants<float>::sqrt2};
}
struct Random {
    uint32_t state = 0x9e3779b9u;
    uint32_t next() noexcept { state ^= state << 13; state ^= state >> 17; state ^= state << 5; return state; }
    float unit() noexcept { return (next() >> 8) * (1.0f / 16777216.0f); }
    float bipolar() noexcept { return unit() * 2 - 1; }
};
float lfoShapeValue(int shape, float phase, float held, float previous) noexcept {
    switch (shape) {
        case 0: return std::sin(MathConstants<float>::twoPi * phase);
        case 1: return phase < .25f ? 4 * phase : phase < .75f ? 2 - 4 * phase : 4 * phase - 4;
        case 2: return 2 * phase - 1;
        case 3: return 1 - 2 * phase;
        case 4: return phase < .5f ? 1.0f : -1.0f;
        case 5: return held;
        default: {
            const auto t = .5f - .5f * std::cos(MathConstants<float>::pi * phase);
            return previous + (held - previous) * t;
        }
    }
}
float warpPhase(int warp, float amount, float phase, bool& silent) noexcept {
    switch (warp) {
        case warpSync: { const auto x = phase * (1 + amount * 7); return x - std::floor(x); }
        case warpBendPlus: case warpBendMinus: {
            const auto x = 2 * phase - 1, k = 1 + amount * 4;
            const auto magnitude = std::pow(std::abs(x), warp == warpBendPlus ? 1 / k : k);
            return clamp01(((x < 0 ? -magnitude : magnitude) + 1) * .5f) * .99999f;
        }
        case warpSqueeze: {
            const auto width = 1 - amount * .95f;
            if (phase >= width) { silent = true; return 0; }
            return phase / width;
        }
        case warpMirror: {
            const auto folded = phase < .5f ? 2 * phase : 2 - 2 * phase;
            return std::min(.99999f, phase + (folded - phase) * amount);
        }
        default: return phase;
    }
}

// ---------------- wavetable generation ----------------
float basicShape(int shape, double p) {
    switch (shape) {
        case 0: return (float)std::sin(2 * pi * p);
        case 1: return (float)(p < .25 ? 4 * p : p < .75 ? 2 - 4 * p : 4 * p - 4);
        case 2: return (float)(p < .5 ? 2 * p : 2 * p - 2);
        default: return p < .5 ? 1.0f : -1.0f;
    }
}
struct Vowel { float f[3], g[3]; };
constexpr Vowel vowels[]{{{730, 1090, 2440}, {1, .5f, .25f}}, {{530, 1840, 2480}, {1, .45f, .3f}},
    {{270, 2290, 3010}, {1, .25f, .2f}}, {{570, 840, 2410}, {1, .6f, .15f}}, {{300, 870, 2240}, {1, .35f, .1f}}};
constexpr float organBars[][7]{{8, 0, 0, 0, 0, 0, 0}, {8, 8, 0, 0, 0, 0, 0}, {8, 8, 8, 0, 0, 0, 0},
    {8, 6, 8, 4, 0, 0, 0}, {8, 8, 8, 8, 0, 0, 8}, {8, 8, 8, 8, 8, 8, 8}};
constexpr int organHarmonics[]{1, 2, 3, 4, 5, 6, 8};

// Fills either a time-domain cycle (returns true) or sine-phase harmonic amplitudes.
bool describeFrame(int table, double x, std::vector<float>& cycle, std::vector<float>& amplitude) {
    const auto n = (int)cycle.size();
    std::fill(amplitude.begin(), amplitude.end(), 0.0f);
    const auto harmonics = (int)amplitude.size() - 1;
    switch (table) {
        case tBasic: {
            const auto s = x * 3;
            const auto k = std::min(2, (int)s);
            const auto t = (float)(s - k);
            for (int i = 0; i < n; ++i) {
                const auto p = (double)i / n;
                cycle[(size_t)i] = basicShape(k, p) * (1 - t) + basicShape(k + 1, p) * t;
            }
            return true;
        }
        case tPwm: {
            const auto width = .5 - x * .47;
            for (int i = 0; i < n; ++i) cycle[(size_t)i] = (double)i / n < width ? 1.0f : -1.0f;
            return true;
        }
        case tAnalogSaw: {
            const auto corner = 1.5 * std::pow(400.0, x);
            for (int h = 1; h <= harmonics; ++h) amplitude[(size_t)h] = (float)(1.0 / h / std::sqrt(1 + std::pow(h / corner, 4)));
            return false;
        }
        case tHarmonics: {
            const auto count = 1 + x * 47;
            for (int h = 1; h <= harmonics && h <= (int)count + 1; ++h)
                amplitude[(size_t)h] = h <= (int)count ? 1.0f : (float)(count - (int)count);
            return false;
        }
        case tSquareSweep: {
            const auto highest = std::pow(1023.0, x);
            for (int h = 1; h <= harmonics; h += 2) {
                if (h > highest + 2) break;
                const auto fade = jlimit(0.0, 1.0, (highest + 2 - h) / 2);
                amplitude[(size_t)h] = (float)(fade / h);
            }
            return false;
        }
        case tVowel: {
            const auto s = x * 4;
            const auto k = std::min(3, (int)s);
            const auto t = (float)(s - k);
            for (int h = 1; h <= std::min(harmonics, 64); ++h) {
                const auto frequency = 130.0f * h;
                float envelope = .015f;
                for (int f = 0; f < 3; ++f) {
                    const auto centre = std::exp(std::log(vowels[k].f[f]) * (1 - t) + std::log(vowels[k + 1].f[f]) * t);
                    const auto gain = vowels[k].g[f] * (1 - t) + vowels[k + 1].g[f] * t;
                    const auto bandwidth = 60 + .06f * centre;
                    const auto d = (frequency - centre) / (bandwidth * .5f);
                    envelope += gain / (1 + d * d);
                }
                amplitude[(size_t)h] = envelope / std::sqrt((float)h);
            }
            return false;
        }
        case tOrgan: {
            const auto s = x * 5;
            const auto k = std::min(4, (int)s);
            const auto t = (float)(s - k);
            for (int b = 0; b < 7; ++b) {
                const auto bar = organBars[k][b] * (1 - t) + organBars[k + 1][b] * t;
                if (bar > .01f) amplitude[(size_t)organHarmonics[b]] += std::pow(10.0f, -3 * (8 - bar) / 20) * std::min(1.0f, bar);
            }
            return false;
        }
        case tFm: {
            const auto index = x * 8;
            for (int i = 0; i < n; ++i) {
                const auto p = 2 * pi * i / n;
                cycle[(size_t)i] = (float)std::sin(p + index * std::sin(p));
            }
            return true;
        }
        case tSync: {
            const auto ratio = 1 + x * 7;
            for (int i = 0; i < n; ++i) {
                const auto v = (double)i / n * ratio;
                cycle[(size_t)i] = (float)(2 * (v - std::floor(v)) - 1);
            }
            return true;
        }
        default: {
            for (int h = 1; h <= std::min(harmonics, 96); ++h) {
                const auto s = std::sin(h * (.5 + 2.5 * x) + x * 3);
                amplitude[(size_t)h] = (float)(s * s / std::pow(h, .7));
            }
            return false;
        }
    }
}
}

namespace {
// Band-limits one frame given its full complex spectrum into tableLevels mip levels
// (tableSize + 1 samples each, guard sample last), peak-normalised at level 0.
void expandFrame(const dsp::FFT& fft, std::vector<std::complex<float>>& spectrum, float* levels) {
    std::vector<std::complex<float>> work(tableSize), output(tableSize);
    spectrum[0] = {};
    spectrum[(size_t)tableSize / 2] = {};
    float scale = 1;
    for (int level = 0; level < tableLevels; ++level) {
        const auto keep = std::min(tableSize / 2 - 1, 1024 >> level);
        for (int i = 0; i < tableSize; ++i) {
            const auto h = i <= tableSize / 2 ? i : tableSize - i;
            work[(size_t)i] = h <= keep ? spectrum[(size_t)i] : std::complex<float>{};
        }
        fft.perform(work.data(), output.data(), true);
        auto* destination = levels + (size_t)level * (tableSize + 1);
        if (level == 0) {
            float peakValue = 0;
            for (int i = 0; i < tableSize; ++i) peakValue = std::max(peakValue, std::abs(output[(size_t)i].real()));
            scale = peakValue > 1.0e-9f ? 1 / peakValue : 0;
        }
        for (int i = 0; i < tableSize; ++i) destination[i] = output[(size_t)i].real() * scale;
        destination[tableSize] = destination[0];
    }
}

void cycleSpectrum(const dsp::FFT& fft, const float* cycle, std::vector<std::complex<float>>& spectrum) {
    std::vector<std::complex<float>> work(tableSize);
    for (int i = 0; i < tableSize; ++i) work[(size_t)i] = cycle[i];
    fft.perform(work.data(), spectrum.data(), false);
}

// Resamples a cycle of any length to tableSize with periodic cubic interpolation, mean removed.
std::vector<float> resampleCycle(const std::vector<float>& source) {
    std::vector<float> out((size_t)tableSize);
    const auto n = (int)source.size();
    const auto at = [&](int k) { return source[(size_t)(((k % n) + n) % n)]; };
    for (int i = 0; i < tableSize; ++i) {
        const auto x = (double)i * n / tableSize;
        const auto k = (int)std::floor(x);
        const auto t = (float)(x - k);
        const auto y0 = at(k - 1), y1 = at(k), y2 = at(k + 1), y3 = at(k + 2);
        const auto c1 = .5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2 * y2 - .5f * y3, c3 = .5f * (y3 - y0) + 1.5f * (y1 - y2);
        out[(size_t)i] = ((c3 * t + c2) * t + c1) * t + y1;
    }
    double mean = 0;
    for (const auto v : out) mean += v;
    mean /= tableSize;
    for (auto& v : out) v -= (float)mean;
    return out;
}
}

std::shared_ptr<const UserWavetable> UserWavetable::fromCycles(const std::vector<std::vector<float>>& cycles, std::string name) {
    if (cycles.empty() || cycles.size() > 256) throw std::invalid_argument("Use 1 to 256 single cycles");
    std::vector<std::vector<float>> keys;
    for (const auto& cycle : cycles) {
        if (cycle.size() < 16 || cycle.size() > 65536) throw std::invalid_argument("Each cycle needs 16 to 65536 samples");
        for (const auto v : cycle) if (!std::isfinite(v)) throw std::invalid_argument("Cycle samples must be finite");
        keys.push_back(resampleCycle(cycle));
    }
    auto table = std::make_shared<UserWavetable>();
    table->label = std::move(name);
    table->data.assign((size_t)tableFrames * tableLevels * (tableSize + 1), 0.0f);
    dsp::FFT fft(11);
    std::vector<std::complex<float>> spectrum(tableSize);
    std::vector<float> cycle((size_t)tableSize);
    for (int f = 0; f < tableFrames; ++f) {
        const auto position = keys.size() == 1 ? 0.0 : (double)f / (tableFrames - 1) * (double)(keys.size() - 1);
        const auto k = std::min((int)keys.size() - 1, (int)position);
        const auto t = (float)(position - k);
        const auto& a = keys[(size_t)k];
        const auto& b = keys[(size_t)std::min((int)keys.size() - 1, k + 1)];
        for (int i = 0; i < tableSize; ++i) cycle[(size_t)i] = a[(size_t)i] + t * (b[(size_t)i] - a[(size_t)i]);
        cycleSpectrum(fft, cycle.data(), spectrum);
        expandFrame(fft, spectrum, table->data.data() + (size_t)f * tableLevels * (tableSize + 1));
    }
    return table;
}

std::shared_ptr<const UserWavetable> UserWavetable::fromHarmonics(const std::vector<std::vector<float>>& amplitudes,
                                                                  const std::vector<std::vector<float>>& phases, std::string name) {
    if (amplitudes.empty() || amplitudes.size() > 256) throw std::invalid_argument("Use 1 to 256 harmonic keyframes");
    if (!phases.empty() && phases.size() != amplitudes.size()) throw std::invalid_argument("Give phases for every keyframe or none");
    std::vector<std::vector<float>> cycles;
    for (size_t k = 0; k < amplitudes.size(); ++k) {
        const auto& amp = amplitudes[k];
        if (amp.empty() || amp.size() > (size_t)tableSize / 2 - 1) throw std::invalid_argument("Use 1 to 1023 harmonic amplitudes per keyframe");
        if (!phases.empty() && phases[k].size() != amp.size()) throw std::invalid_argument("Each phase list must match its amplitudes");
        std::vector<float> cycle((size_t)tableSize, 0.0f);
        for (size_t h = 0; h < amp.size(); ++h) {
            if (!std::isfinite(amp[h]) || (!phases.empty() && !std::isfinite(phases[k][h]))) throw std::invalid_argument("Harmonics must be finite");
            if (amp[h] == 0) continue;
            const auto phase = phases.empty() ? 0.0 : (double)phases[k][h];
            for (int i = 0; i < tableSize; ++i)
                cycle[(size_t)i] += amp[h] * (float)std::sin(2 * pi * (double)(h + 1) * i / tableSize + phase);
        }
        cycles.push_back(std::move(cycle));
    }
    return fromCycles(cycles, std::move(name));
}

std::shared_ptr<const UserWavetable> UserWavetable::fromAudio(const float* mono, int frames, double rate, Import mode,
                                                              int windowSamples, double frequency, std::string name, AudioReport* report) {
    if (!mono || frames < 64 || rate < 8000) throw std::invalid_argument("Use at least 64 frames of audio");
    float peakValue = 0;
    for (int i = 0; i < frames; ++i) peakValue = std::max(peakValue, std::abs(mono[i]));
    if (!(peakValue > 1.0e-5f)) throw std::invalid_argument("The audio is silent");
    int first = 0, last = frames - 1;
    const auto floor = peakValue * .003f;  // -50 dB re peak
    while (first < last && std::abs(mono[first]) < floor) ++first;
    while (last > first && std::abs(mono[last]) < floor) --last;
    AudioReport local;
    auto& out = report ? *report : local;
    if (mode == Import::pitched) {
        if (frequency <= 0) {
            AudioBuffer<float> buffer(1, last - first + 1);
            buffer.copyFrom(0, 0, mono + first, buffer.getNumSamples());
            const auto root = builtin::detectSampleRoot(buffer, rate);
            frequency = root.frequency;
            out.confidence = root.confidence;
        } else out.confidence = 1;
        out.frequency = frequency;
        const auto period = frequency > 0 ? rate / frequency : 0.0;
        if (period >= 16 && period * 2 < last - first) {
            std::vector<std::vector<float>> cycles;
            const auto span = (double)(last - first) - 2 * period;
            const auto at = [&](double x) {
                const auto k = (int)std::floor(x);
                const auto t = (float)(x - k);
                const auto get = [&](int i) { return mono[jlimit(0, frames - 1, i)]; };
                const auto y0 = get(k - 1), y1 = get(k), y2 = get(k + 1), y3 = get(k + 2);
                const auto c1 = .5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2 * y2 - .5f * y3, c3 = .5f * (y3 - y0) + 1.5f * (y1 - y2);
                return ((c3 * t + c2) * t + c1) * t + y1;
            };
            for (int f = 0; f < tableFrames; ++f) {
                auto start = first + span * f / (tableFrames - 1);
                // Align each cycle to the next rising zero crossing so frames stay in phase.
                for (int step = 0; step < (int)period; ++step) {
                    const auto x = std::floor(start) + step;
                    if (at(x) <= 0 && at(x + 1) > 0) { start = x + at(x) / (at(x) - at(x + 1)); break; }
                }
                std::vector<float> cycle((size_t)tableSize);
                for (int i = 0; i < tableSize; ++i) cycle[(size_t)i] = at(start + period * i / tableSize);
                cycles.push_back(std::move(cycle));
            }
            out.windowSamples = (int)std::lround(period);
            return fromCycles(cycles, std::move(name));
        }
        out.fellBack = true;  // no usable pitch: fall back to fixed windows
    }
    const auto window = jlimit(16, 65536, windowSamples > 0 ? windowSamples : tableSize);
    const auto count = std::max(1, (last - first + 1) / window);
    std::vector<std::vector<float>> cycles;
    const auto picks = std::min(count, tableFrames);
    for (int f = 0; f < picks; ++f) {
        const auto index = picks == 1 ? 0 : (int)std::lround((double)f * (count - 1) / (picks - 1));
        const auto begin = first + index * window;
        std::vector<float> cycle((size_t)window);
        for (int i = 0; i < window; ++i) cycle[(size_t)i] = begin + i <= last ? mono[begin + i] : 0.0f;
        cycles.push_back(std::move(cycle));
    }
    out.windowSamples = window;
    return fromCycles(cycles, std::move(name));
}

std::vector<int16_t> UserWavetable::encode() const {
    std::vector<int16_t> result((size_t)tableFrames * tableSize);
    for (int f = 0; f < tableFrames; ++f) {
        const auto* level0 = frame(f, 0);
        for (int i = 0; i < tableSize; ++i)
            result[(size_t)f * tableSize + (size_t)i] = (int16_t)jlimit(-32767, 32767, (int)std::lround(level0[i] * 32767.0f));
    }
    return result;
}

std::shared_ptr<const UserWavetable> UserWavetable::decode(const int16_t* samples, size_t count, std::string name) {
    if (!samples || count != (size_t)tableFrames * tableSize) throw std::invalid_argument("Stored wavetable has the wrong size");
    std::vector<std::vector<float>> cycles((size_t)tableFrames, std::vector<float>((size_t)tableSize));
    for (int f = 0; f < tableFrames; ++f)
        for (int i = 0; i < tableSize; ++i) cycles[(size_t)f][(size_t)i] = samples[(size_t)f * tableSize + (size_t)i] / 32767.0f;
    return fromCycles(cycles, std::move(name));
}

float UserWavetable::read(float position, int level, float phase) const noexcept {
    const auto framePosition = clamp01(position) * (tableFrames - 1);
    const auto f0 = std::min(tableFrames - 2, (int)framePosition);
    const auto between = framePosition - f0;
    const auto index = phase * tableSize;
    const auto i = jlimit(0, tableSize - 1, (int)index);
    const auto fraction = index - i;
    const auto* a = frame(f0, level);
    const auto* b = frame(f0 + 1, level);
    const auto va = a[i] + fraction * (a[i + 1] - a[i]);
    const auto vb = b[i] + fraction * (b[i + 1] - b[i]);
    return va + between * (vb - va);
}

std::shared_ptr<const LfoCurve> LfoCurve::fromPoints(std::vector<CurvePoint> points) {
    if (points.size() < 2 || points.size() > (size_t)maxPoints) throw std::invalid_argument("Use 2 to 128 curve points");
    for (size_t i = 0; i < points.size(); ++i) {
        const auto& p = points[i];
        if (!(p.x >= 0 && p.x <= 1) || !(p.y >= -1 && p.y <= 1) || !(p.bend >= -1 && p.bend <= 1))
            throw std::invalid_argument("Curve points need x 0..1, y -1..1 and bend -1..1");
        if (i > 0 && p.x < points[i - 1].x) throw std::invalid_argument("Curve point x values must not decrease");
    }
    auto curve = std::make_shared<LfoCurve>();
    curve->breakpoints = std::move(points);
    const auto& b = curve->breakpoints;
    for (int i = 0; i <= resolution; ++i) {
        const auto x = (float)i / resolution;
        float y;
        if (x <= b.front().x) y = b.front().y;
        else if (x >= b.back().x) y = b.back().y;
        else {
            // Last segment whose start is at or before x (a repeated x is a step: the later point wins).
            size_t k = 0;
            while (k + 1 < b.size() && b[k + 1].x <= x) ++k;
            const auto& p0 = b[k];
            const auto& p1 = b[std::min(k + 1, b.size() - 1)];
            const auto span = p1.x - p0.x;
            auto t = span > 0 ? (x - p0.x) / span : 1.0f;
            const auto bend = p0.bend;
            if (bend > 0) t = std::pow(t, 1 + bend * 4);
            else if (bend < 0) t = 1 - std::pow(1 - t, 1 - bend * 4);
            y = p0.y + (p1.y - p0.y) * t;
        }
        curve->table[(size_t)i] = y;
    }
    return curve;
}

std::shared_ptr<const LfoCurve> LfoCurve::fromSteps(const std::vector<float>& steps, float glide) {
    if (steps.empty() || steps.size() > 64) throw std::invalid_argument("Use 1 to 64 steps");
    if (!(glide >= 0 && glide <= 1)) throw std::invalid_argument("glide must be 0..1");
    std::vector<CurvePoint> points;
    const auto n = (float)steps.size();
    for (size_t i = 0; i < steps.size(); ++i) {
        const auto y = steps[i];
        if (!(y >= -1 && y <= 1)) throw std::invalid_argument("Step values must be -1..1");
        const auto start = (float)i / n, end = (float)(i + 1) / n;
        points.push_back({start, y, 0});
        if (i + 1 < steps.size()) points.push_back({end - glide / n * .999f, y, 0});
        else points.push_back({1, y, 0});
    }
    return fromPoints(std::move(points));
}

std::shared_ptr<const Tuning> Tuning::equal(int divisions, double period, int rootNote, double rootFrequency) {
    if (divisions < 1 || divisions > 1024) throw std::invalid_argument("Use 1 to 1024 equal divisions");
    if (!(period > 1 && period <= 16)) throw std::invalid_argument("The period ratio must be above 1 and at most 16");
    std::string text = "! equal\n" + std::to_string(divisions) + "-EDO\n" + std::to_string(divisions) + "\n";
    for (int k = 1; k <= divisions; ++k) text += std::to_string(1200.0 * std::log2(period) * k / divisions) + "\n";
    auto tuning = std::const_pointer_cast<Tuning>(fromScala(text, rootNote, rootFrequency));
    tuning->label = period == 2 ? std::to_string(divisions) + "-EDO" : std::to_string(divisions) + " 等分";
    return tuning;
}

std::shared_ptr<const Tuning> Tuning::fromScala(const std::string& text, int rootNote, double rootFrequency) {
    if (rootNote < 0 || rootNote > 127) throw std::invalid_argument("rootNote must be 0..127");
    if (!(rootFrequency >= 1 && rootFrequency <= 20000)) throw std::invalid_argument("rootFrequency must be 1..20000 Hz");
    std::vector<std::string> lines;
    for (const auto& raw : StringArray::fromLines(String::fromUTF8(text.c_str()))) {
        const auto line = raw.trim();
        if (line.startsWithChar('!')) continue;
        lines.push_back(line.toStdString());
    }
    if (lines.size() < 2) throw std::invalid_argument("A Scala file needs a description, a degree count and the degrees");
    const auto count = String(lines[1]).trim().getIntValue();
    if (count < 1 || count > 1024 || (int)lines.size() < 2 + count) throw std::invalid_argument("The degree count does not match the listed degrees");
    std::vector<double> ratios;
    for (int k = 0; k < count; ++k) {
        const auto token = String(lines[(size_t)(2 + k)]).trim().upToFirstOccurrenceOf(" ", false, false).trim();
        double ratio;
        if (token.containsChar('.')) ratio = std::exp2(token.getDoubleValue() / 1200.0);
        else if (token.containsChar('/')) {
            const auto a = token.upToFirstOccurrenceOf("/", false, false).getDoubleValue();
            const auto b = token.fromFirstOccurrenceOf("/", false, false).getDoubleValue();
            ratio = b > 0 ? a / b : 0;
        } else ratio = token.getDoubleValue();
        if (!(ratio > 0) || !std::isfinite(ratio)) throw std::invalid_argument("Degree " + std::to_string(k + 1) + " is not a positive ratio or cents value");
        ratios.push_back(ratio);
    }
    const auto period = ratios.back();
    if (!(period > 1)) throw std::invalid_argument("The last degree (the period) must be above 1/1");
    auto tuning = std::make_shared<Tuning>();
    tuning->label = lines[0].empty() ? "Scala" : lines[0].substr(0, 64);
    tuning->count = count;
    for (int note = 0; note < 128; ++note) {
        const auto offset = note - rootNote;
        const auto octave = (int)std::floor((double)offset / count);
        const auto degree = offset - octave * count;
        const auto ratio = (degree == 0 ? 1.0 : ratios[(size_t)degree - 1]) * std::pow(period, octave);
        tuning->notes[(size_t)note] = 69 + 12 * std::log2(rootFrequency * ratio / 440.0);
    }
    return tuning;
}

std::span<const ParameterSpec> parameterSpecs() { return specTable().specs; }
const Settings& defaultSettings() { return specTable().defaults; }
int parameterIndex(std::string_view id) {
    const auto& specs = specTable().specs;
    for (size_t i = 0; i < specs.size(); ++i) if (id == specs[i].id) return (int)i;
    return -1;
}

const char* Wavetables::name(int table) {
    static const auto names = StringArray::fromTokens(String::fromUTF8(tableChoices), "|", "");
    return names[jlimit(0, customTable, table)].toRawUTF8();
}

const Wavetables& Wavetables::get() {
    static const Wavetables tables;
    return tables;
}

Wavetables::Wavetables() : data((size_t)tableCount * tableFrames * tableLevels * (tableSize + 1)) {
    dsp::FFT fft(11);
    static_assert(tableSize == 2048);
    std::vector<std::complex<float>> spectrum(tableSize);
    std::vector<float> cycle(tableSize), amplitude(tableSize / 2);
    for (int table = 0; table < tableCount; ++table) for (int f = 0; f < tableFrames; ++f) {
        const auto x = (double)f / (tableFrames - 1);
        if (describeFrame(table, x, cycle, amplitude)) {
            cycleSpectrum(fft, cycle.data(), spectrum);
        } else {
            std::fill(spectrum.begin(), spectrum.end(), std::complex<float>{});
            for (int h = 1; h < tableSize / 2; ++h) {
                // x(t) = a sin(2 pi h t / N) -> X[h] = -i a N / 2, X[N - h] = +i a N / 2.
                spectrum[(size_t)h] = {0, -amplitude[(size_t)h] * tableSize * .5f};
                spectrum[(size_t)(tableSize - h)] = {0, amplitude[(size_t)h] * tableSize * .5f};
            }
        }
        expandFrame(fft, spectrum, data.data() + ((size_t)table * tableFrames + (size_t)f) * tableLevels * (tableSize + 1));
    }
}

float Wavetables::read(int table, float position, int level, float phase) const noexcept {
    const auto framePosition = clamp01(position) * (tableFrames - 1);
    const auto first = std::min(tableFrames - 2, (int)framePosition);
    const auto between = framePosition - first;
    const auto index = phase * tableSize;
    const auto i = jlimit(0, tableSize - 1, (int)index);
    const auto fraction = index - i;
    const auto* a = frame(table, first, level);
    const auto* b = frame(table, first + 1, level);
    const auto va = a[i] + fraction * (a[i + 1] - a[i]);
    const auto vb = b[i] + fraction * (b[i + 1] - b[i]);
    return va + between * (vb - va);
}

int mipLevel(double increment, double rate) noexcept {
    const auto frequency = std::max(1.0e-6, std::abs(increment) * rate);
    // Allow aliases only above ~18 kHz: harmonics up to max(0.45 fs, fs - 18 kHz).
    const auto highest = std::max(.45 * rate, rate - 18000.0) / frequency;
    if (highest >= 1024) return 0;
    if (highest < 1) return tableLevels - 1;
    return jlimit(0, tableLevels - 1, (int)std::ceil(std::log2(1024.0 / highest)));
}

std::vector<float> oscillatorShape(const Settings& s, int index, int points, const UserWavetable* user) {
    const auto& tables = Wavetables::get();
    auto table = jlimit(0, customTable, roundToInt(s[(size_t)osc(index, oscTable)]));
    if (table == customTable && !user) table = 0;
    const auto position = s[(size_t)osc(index, oscPosition)];
    const auto warp = roundToInt(s[(size_t)osc(index, oscWarp)]), warp2 = roundToInt(s[(size_t)osc(index, oscWarp2)]);
    const auto amount = s[(size_t)osc(index, oscWarpAmount)], amount2 = s[(size_t)osc(index, oscWarp2Amount)];
    std::vector<float> result((size_t)std::max(2, points));
    for (size_t i = 0; i < result.size(); ++i) {
        const auto phase = (float)i / (float)result.size();
        bool silent = false;
        const auto own = std::sin(MathConstants<float>::twoPi * phase);
        auto p = phase;
        const auto phaseWarp = [&](int w, float a) {
            if (w == warpFm) { p += a * std::sin(MathConstants<float>::twoPi * p); p -= std::floor(p); }
            else p = warpPhase(w, a, p, silent);
        };
        phaseWarp(warp, amount);
        if (!silent && warp2 != warpNone) phaseWarp(warp2, amount2);
        auto v = silent ? 0.0f : table == customTable ? user->read(position, 2, p) : tables.read(table, position, 2, p);
        for (const auto [w, a] : {std::pair{warp, amount}, std::pair{warp2, amount2}}) {
            if (w == warpQuantize && a > .001f) {
                const auto levels = std::exp2(1 + (1 - a) * 7);
                v = std::round(v * levels) / levels;
            }
            if (w == warpRing) v *= 1 + (own - 1) * a;
        }
        result[i] = v;
    }
    return result;
}

ScopeTrace scopeTrace(const float* recent, int count, double sampleRate, int points) {
    ScopeTrace result;
    if (!recent || count < 256 || points < 2 || !(sampleRate > 0)) return result;
    float level = 0;
    for (int i = 0; i < count; ++i) level = std::max(level, std::abs(recent[i]));
    if (!std::isfinite(level) || level < 1.0e-4f) return result;
    // Pitch: decimate to about 12 kHz (box average) and look for the first clear dip of the cumulative-mean-normalised
    // difference function, refined with a parabola. Lags cover roughly 47 Hz to 3 kHz.
    const int decimate = std::max(1, (int)std::lround(sampleRate / 12000.0));
    // About 43 ms at any rate (2048 samples at 48 kHz): two periods down to ~47 Hz.
    const int length = std::min(count, (int)std::lround(sampleRate * .0427)) / decimate;
    const float* newest = recent + count - length * decimate;
    std::vector<float> x((size_t)length);
    for (int i = 0; i < length; ++i) {
        float sum = 0;
        for (int k = 0; k < decimate; ++k) sum += newest[i * decimate + k];
        x[(size_t)i] = sum / (float)decimate;
    }
    const int maxLag = length / 2, window = length - maxLag;
    std::vector<double> d((size_t)maxLag + 1, 0.0), normalised((size_t)maxLag + 1, 1.0);
    double running = 0;
    for (int lag = 1; lag <= maxLag; ++lag) {
        double sum = 0;
        for (int j = 0; j < window; ++j) { const double diff = x[(size_t)j] - x[(size_t)(j + lag)]; sum += diff * diff; }
        d[(size_t)lag] = sum; running += sum;
        normalised[(size_t)lag] = running > 0 ? sum * lag / running : 1.0;
    }
    int best = 0;
    const int minLag = std::max(2, (int)(sampleRate / decimate / 3000.0));
    for (int lag = minLag; lag < maxLag; ++lag)
        if (normalised[(size_t)lag] < .15) {
            while (lag + 1 < maxLag && normalised[(size_t)lag + 1] < normalised[(size_t)lag]) ++lag;
            best = lag;
            break;
        }
    double period = 0;
    if (best > 0) {
        const auto a = normalised[(size_t)best - 1], b = normalised[(size_t)best], c = normalised[(size_t)best + 1];
        const auto curve = a - 2 * b + c;
        const auto shift = curve > 1.0e-12 ? jlimit(-.5, .5, (a - c) / (2 * curve)) : 0.0;
        period = (best + shift) * decimate;
        result.hz = (float)(sampleRate / period);
    }
    // Two cycles (at least 2 ms so very high notes still read as a wave), or a fixed 20 ms view without a pitch.
    const double span = jlimit(sampleRate * .002, count * .6, period > 0 ? period * 2 : sampleRate * .02);
    const int latest = count - 2 - (int)std::ceil(span);
    const int search = period > 0 ? (int)std::ceil(period) + 2 : (int)(sampleRate * .01);
    double start = std::max(0, latest);
    float steepest = 0;
    for (int i = std::max(1, latest - search); i <= latest; ++i)
        if (recent[i - 1] < 0 && recent[i] >= 0 && recent[i] - recent[i - 1] > steepest) {
            steepest = recent[i] - recent[i - 1];
            start = (i - 1) + (double)-recent[i - 1] / (double)(recent[i] - recent[i - 1]);
        }
    result.values.resize((size_t)points);
    for (int k = 0; k < points; ++k) {
        const auto position = start + span * k / (points - 1);
        const auto index = std::min(count - 2, (int)position);
        const auto fraction = (float)(position - index);
        result.values[(size_t)k] = recent[index] + (recent[index + 1] - recent[index]) * fraction;
    }
    return result;
}

// ======================================================================
//                               engine
// ======================================================================
namespace {
struct EnvState {
    enum Stage { idle, attack, hold, decay, sustain, release };
    Stage stage = idle;
    float level = 0;
    int holdLeft = 0;
    int stageSamples = 0;  // samples spent in the current stage (display telemetry)
};
struct EnvelopeShape {
    float attackCoef = 0, attackBase = 1, decayCoef = 0, decayBase = 0, releaseCoef = 0, releaseBase = 0, sustain = 1;
    int hold = 0;
    void configure(const Settings& s, int index, double rate) noexcept {
        const auto curve = s[(size_t)env(index, envCurve)];
        const auto ratioA = std::exp(std::log(100.0f) * (1 - curve) + std::log(.3f) * curve);
        const auto ratioD = std::exp(std::log(100.0f) * (1 - curve) + std::log(.0005f) * curve);
        const auto attackSamples = (float)(s[(size_t)env(index, envAttack)] * .001 * rate);
        const auto decaySamples = (float)(s[(size_t)env(index, envDecay)] * .001 * rate);
        const auto releaseSamples = (float)(s[(size_t)env(index, envRelease)] * .001 * rate);
        const auto coefficient = [](float count, float ratio) {
            return count < 1 ? 0.0f : std::exp(-std::log((1 + ratio) / ratio) / count);
        };
        attackCoef = coefficient(attackSamples, ratioA);
        attackBase = (1 + ratioA) * (1 - attackCoef);
        sustain = s[(size_t)env(index, envSustain)];
        decayCoef = coefficient(decaySamples, ratioD);
        decayBase = (sustain - ratioD) * (1 - decayCoef);
        releaseCoef = coefficient(releaseSamples, ratioD);
        releaseBase = -ratioD * (1 - releaseCoef);
        hold = (int)(s[(size_t)env(index, envHold)] * .001 * rate);
    }
    float step(EnvState& e) const noexcept {
        const auto before = e.stage;
        stepStage(e);
        e.stageSamples = e.stage == before ? e.stageSamples + 1 : 0;
        return e.level;
    }
    void stepStage(EnvState& e) const noexcept {
        switch (e.stage) {
            case EnvState::attack:
                e.level = attackBase + e.level * attackCoef;
                if (e.level >= 1) { e.level = 1; e.holdLeft = hold; e.stage = hold > 0 ? EnvState::hold : EnvState::decay; }
                break;
            case EnvState::hold: if (--e.holdLeft <= 0) e.stage = EnvState::decay; break;
            case EnvState::decay:
                e.level = decayBase + e.level * decayCoef;
                if (e.level <= sustain) { e.level = sustain; e.stage = EnvState::sustain; }
                break;
            case EnvState::sustain: e.level = sustain; break;
            case EnvState::release:
                e.level = releaseBase + e.level * releaseCoef;
                if (e.level <= 0) { e.level = 0; e.stage = EnvState::idle; }
                break;
            case EnvState::idle: e.level = 0; break;
        }
    }
};

struct Svf {
    float ic1 = 0, ic2 = 0;
    // Returns {low, band, high} for the given coefficients.
    inline void process(float x, float a1, float a2, float a3, float& low, float& band) noexcept {
        const auto v3 = x - ic2;
        const auto v1 = a1 * ic1 + a2 * v3;
        const auto v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2 * v1 - ic1;
        ic2 = 2 * v2 - ic2;
        low = v2; band = v1;
    }
};
/** RBJ-cookbook biquad (transposed direct form II), stereo state. */
struct Biquad {
    enum Kind { lowShelf, peak, highShelf };
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    std::array<float, 2> z1{}, z2{};
    void set(Kind kind, double frequency, double q, double gainDb, double rate) noexcept {
        const auto A = std::pow(10.0, gainDb / 40), w = 2 * pi * std::min(frequency, .45 * rate) / rate;
        const auto cw = std::cos(w), sw = std::sin(w);
        double n0, n1, n2, d0, d1, d2;
        if (kind == peak) {
            const auto alpha = sw / (2 * q);
            n0 = 1 + alpha * A; n1 = -2 * cw; n2 = 1 - alpha * A; d0 = 1 + alpha / A; d1 = -2 * cw; d2 = 1 - alpha / A;
        } else {
            const auto root = 2 * std::sqrt(A) * sw / 2 * std::sqrt(2.0);  // 2 sqrt(A) alpha with shelf slope 1
            const auto sign = kind == lowShelf ? 1.0 : -1.0;
            n0 = A * ((A + 1) - sign * (A - 1) * cw + root);
            n1 = sign * 2 * A * ((A - 1) - sign * (A + 1) * cw);
            n2 = A * ((A + 1) - sign * (A - 1) * cw - root);
            d0 = (A + 1) + sign * (A - 1) * cw + root;
            d1 = -sign * 2 * ((A - 1) + sign * (A + 1) * cw);
            d2 = (A + 1) + sign * (A - 1) * cw - root;
        }
        b0 = (float)(n0 / d0); b1 = (float)(n1 / d0); b2 = (float)(n2 / d0); a1 = (float)(d1 / d0); a2 = (float)(d2 / d0);
    }
    inline float process(float x, int c) noexcept {
        const auto y = b0 * x + z1[(size_t)c];
        z1[(size_t)c] = b1 * x - a1 * y + z2[(size_t)c];
        z2[(size_t)c] = b2 * x - a2 * y;
        return y;
    }
    void reset() noexcept { z1 = {}; z2 = {}; }
};

/** Linkwitz-Riley 4th-order 3-band split (two cascaded Butterworth SVFs per slope); the low band passes the
 *  upper crossover's allpass so low + mid + high is an allpass of the input (flat magnitude). */
struct Crossover3 {
    std::array<Svf, 9> stage{};
    static constexpr float k = MathConstants<float>::sqrt2;
    static void coefficients(float g, float& a1, float& a2, float& a3) noexcept { a1 = 1 / (1 + g * (g + k)); a2 = g * a1; a3 = g * a2; }
    inline void process(float x, const float* c1, const float* c2, float& low, float& mid, float& high) noexcept {
        float lo = 0, band = 0;
        stage[0].process(x, c1[0], c1[1], c1[2], lo, band);
        float lo2 = 0; stage[1].process(lo, c1[0], c1[1], c1[2], lo2, band);
        stage[2].process(x, c1[0], c1[1], c1[2], lo, band);
        const auto hi = x - k * band - lo;
        stage[3].process(hi, c1[0], c1[1], c1[2], lo, band);
        const auto rest = hi - k * band - lo;
        stage[4].process(lo2, c2[0], c2[1], c2[2], lo, band);
        low = lo2 - 2 * k * band;  // allpass at the upper crossover
        stage[5].process(rest, c2[0], c2[1], c2[2], lo, band);
        float m2 = 0; stage[6].process(lo, c2[0], c2[1], c2[2], m2, band);
        mid = m2;
        stage[7].process(rest, c2[0], c2[1], c2[2], lo, band);
        const auto h1 = rest - k * band - lo;
        stage[8].process(h1, c2[0], c2[1], c2[2], lo, band);
        high = h1 - k * band - lo;
    }
};

/** Halfband FIR decimator for the 2x voice section: 95 taps, Kaiser beta 9 (~-90 dB stop band above
 *  ~27 kHz at 96 kHz in, pass band flat to ~21 kHz). */
struct Decimator {
    static constexpr int taps = 95, centre = taps / 2;
    std::array<float, centre / 2 + 1> odd{};  // h[centre +- (2j+1)]
    std::array<std::vector<float>, 2> history;
    static double bessel0(double x) noexcept {
        double sum = 1, term = 1;
        for (int k = 1; k < 40; ++k) { term *= (x / (2 * k)) * (x / (2 * k)); sum += term; }
        return sum;
    }
    void prepare(int maximumOut) {
        constexpr double beta = 9;
        for (int j = 0; j < (int)odd.size(); ++j) {
            const auto d = 2 * j + 1;
            if (d > centre) { odd[(size_t)j] = 0; continue; }
            const auto r = (double)d / centre;
            const auto window = bessel0(beta * std::sqrt(std::max(0.0, 1 - r * r))) / bessel0(beta);
            odd[(size_t)j] = (float)(.5 * std::sin(pi * d / 2) / (pi * d / 2) * window);
        }
        for (auto& h : history) h.assign((size_t)(taps - 1 + 2 * maximumOut), 0.0f);
    }
    void reset() noexcept { for (auto& h : history) std::fill(h.begin(), h.end(), 0.0f); }
    void process(const float* in, float* out, int outCount, int c) noexcept {
        auto& h = history[(size_t)c];
        std::copy(in, in + 2 * outCount, h.begin() + (taps - 1));
        for (int i = 0; i < outCount; ++i) {
            const auto* x = h.data() + 2 * i + 1;  // newest input sample is x[taps - 1 - 1] ... window ends at x[taps - 1]
            float y = .5f * x[centre];
            for (int j = 0; j < (int)odd.size(); ++j) {
                const auto d = 2 * j + 1;
                if (d > centre) break;
                y += odd[(size_t)j] * (x[centre - d] + x[centre + d]);
            }
            out[i] = y;
        }
        std::copy(h.begin() + 2 * outCount, h.begin() + 2 * outCount + (taps - 1), h.begin());
    }
};

struct FilterChannel {
    Svf a, b;
    std::array<Svf, 3> formants;
    std::array<float, 4> ladderState{};
    float* comb = nullptr;
};
struct FilterVoice {
    std::array<FilterChannel, 2> channel;
    int combWrite = 0;
    // Interpolated coefficients (previous block end -> current target).
    float g = 0, k = 1, k2 = 1, gain = 1, delay = 100;
};
struct FilterTarget {
    bool on = false;
    int type = fLp24, fmSource = 0;
    float fm = 0;
    float g = 0, k = 1, k2 = 1, gain = 1, delay = 100, drive = 1, driveComp = 1, mix = 1;
    std::array<float, 3> formantG{}, formantGain{};
    float formantK = .1f;
};

struct OscTarget {
    bool on = false;
    double increment = 0;
    float position = 0, warpAmount = 0, warp2Amount = 0, gainL = 0, gainR = 0;
    int table = 0, warp = 0, warp2 = 0, level = 0, unison = 1, route = 0, fmSource = 0;  // fmSource 0..2 oscillator, 3 sub, 4 noise
    const UserWavetable* user = nullptr;
    std::array<float, maxUnison> ratio{}, panL{}, panR{}, weight{};
};

struct Voice {
    bool active = false, held = false, sustained = false, stealing = false;
    int note = 60, channel = 1;
    double targetPitch = 60;  // tuned pitch of note (fractional MIDI note)
    float velocity = 1, random = 0;
    uint64_t age = 0;
    double pitch = 60, glideFrom = 60;
    int glideRemaining = 0, glideTotal = 0;
    std::array<EnvState, envelopes> env;
    std::array<float, lfos> lfoPhase{}, lfoHeld{}, lfoPrevious{}, lfoValue{};
    std::array<bool, lfos> lfoDone{}, lfoPrimed{};
    double samplesSinceOn = 0;
    std::array<std::array<double, maxUnison>, oscillators> phase{};
    std::array<float, oscillators> last{};
    float lastSub = 0, lastNoise = 0;
    double subPhase = 0;
    Random rng;
    std::array<std::array<float, 7>, 2> pink{};
    std::array<float, 2> colourState{};
    float crackle = 0;
    std::array<FilterVoice, filters> filter;
    // Interpolated per-block values.
    std::array<double, oscillators> increment{};
    std::array<float, oscillators> position{}, warpAmount{}, warp2Amount{}, gainL{}, gainR{};
    std::array<float, filters> cutoffHz{};  // after key tracking, envelope and matrix (display telemetry)
    double subIncrement = 0;
    float subGainL = 0, subGainR = 0, noiseGainL = 0, noiseGainR = 0, ampL = 0, ampR = 0;
    float fade = 1, fadeStep = 0;
    bool primed = false;
};
}

struct SynthEngine::Impl {
    double rate = 48000;    // voice-section rate: fxRate x factor
    double fxRate = 48000;  // output / FX rate
    int factor = 1, combStride = 0;
    Decimator decimator;
    juce::AudioBuffer<float> upMix;
    FxOrder fxOrder = defaultFxOrder;
    std::array<Biquad, 3> eqBands;
    std::array<Crossover3, 2> crossover;
    std::array<float, 3> compLevel{};
    /** Switches the voice section between 1x and 2x. Voices restart (their filters and combs are rate-specific). */
    void syncQuality(const Settings& s) noexcept {
        const int wanted = s[quality] >= .5f ? 2 : 1;
        if (wanted == factor) return;
        factor = wanted;
        rate = fxRate * factor;
        combLength = std::min(combStride, (int)std::ceil(rate / 20.0) + 4);
        for (auto& v : voices) v.active = false;
        stackSize = 0;
        decimator.reset();
    }
    int maximumBlock = 512;
    std::array<Voice, maxPolyphony + extraVoices> voices;
    std::vector<float> combMemory;
    int combLength = 0;
    uint64_t serial = 0;
    Random rng;
    std::array<EnvelopeShape, envelopes> shapes;
    std::array<double, lfos> globalPhase{};
    std::array<float, lfos> globalHeld{}, globalPrevious{}, globalValue{};
    double lastPitch = -1;
    std::array<float, 17> channelBend{}, channelPressure{}, channelSlide{};
    float lastBend = 0, lastPressure = 0, lastSlide = 0;
    std::shared_ptr<const Tuning> tuning;
    double tuned(int note) const noexcept { return tuning ? tuning->pitch(note) : (double)note; }
    struct Expression { float bend = 0, bendSemis = 0, wheel = 0, pressure = 0, slide = 0; };
    /** Pitch bend / pressure / slide seen by one voice: per-note channel values under MPE, otherwise the latest of any channel. */
    Expression expression(const Voice* v, const Settings& s, float wheel) const noexcept {
        Expression e;
        e.wheel = wheel;
        const bool mpeOn = s[mpe] >= .5f;
        const auto master = mpeOn ? channelBend[1] : lastBend;
        e.bendSemis = master * s[bendRange];
        e.bend = master;
        e.pressure = mpeOn ? channelPressure[1] : lastPressure;
        e.slide = mpeOn ? channelSlide[1] : lastSlide;
        if (mpeOn && v && v->channel >= 2) {
            const auto ch = (size_t)v->channel;
            e.bend = channelBend[ch];
            e.bendSemis += channelBend[ch] * s[mpeBendRange];
            e.pressure = channelPressure[ch];
            e.slide = channelSlide[ch];
        }
        return e;
    }
    std::array<int, 128> stack{};
    int stackSize = 0;
    bool pedal = false;
    // Arpeggiator: the keys it cycles through and the notes it is sounding.
    struct ArpKey { int note = 60, channel = 1; float velocity = 1; uint64_t order = 0; };
    struct Arp {
        std::array<ArpKey, 64> keys{};
        int count = 0, pressed = 0;     // keys in the pattern, keys physically down
        std::array<int, 64> sounding{};
        int soundingCount = 0, soundingChannel = 1;
        double clock = 0, offAt = 0;   // beats: free-running clock (transport stopped), end of the current gate
        int64_t lastStep = 0, steps = 0;
        bool restart = false, wasOn = false;
        uint64_t serial = 0;
    } arp;
    juce::AudioBuffer<float> mix, fxScratch;
    // FX state
    juce::dsp::Oversampling<float> oversampling{2, 1, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true, false};
    float crushHold[2]{}; int crushCount = 0;
    std::vector<float> chorusBuffer[2]; int chorusWrite = 0; double chorusPhase = 0;
    std::array<std::array<float, 6>, 2> phaserState{}; float phaserLast[2]{}; double phaserPhase = 0;
    std::vector<float> delayBuffer[2]; int delayWrite = 0; float delaySmoothed = -1, delayToneState[2]{};
    builtin::ReverbDSP reverb;
    bool reverbWasOn = false, delayWasOn = false;
    float dcState[2]{}, dcInput[2]{};
    const Wavetables& tables = Wavetables::get();
    UserTables userTables;
    LfoCurves lfoCurves;

    // ---- modulation ----
    /** 0 = linear; + bends the response towards the top of the range, - towards the bottom (bipolar values keep their sign). */
    static float shaped(float x, float curve) noexcept {
        if (curve == 0) return x;
        const auto magnitude = std::pow(std::abs(x), std::exp2(curve * 2));
        return x < 0 ? -magnitude : magnitude;
    }
    float lfoSource(const Voice* v, int l, const Settings& s) const noexcept {
        return v ? v->lfoValue[(size_t)l] : roundToInt(s[(size_t)lfo(l, lfoMode)]) == 0 ? globalValue[(size_t)l] : 0.0f;
    }
    float sourceValue(const Voice* v, int source, const Expression& e, const Settings& s) const noexcept {
        switch (source) {
            case srcEnv1: case srcEnv2: case srcEnv3: return v ? v->env[(size_t)(source - srcEnv1)].level : 0.0f;
            case srcEnv4: return v ? v->env[3].level : 0.0f;
            case srcLfo1: case srcLfo2: case srcLfo3: case srcLfo4: return lfoSource(v, source - srcLfo1, s);
            case srcLfo5: case srcLfo6: return lfoSource(v, 4 + source - srcLfo5, s);
            case srcVelocity: return v ? shaped(v->velocity, s[velocityCurve]) : 0.0f;
            case srcNote: return v ? shaped(jlimit(-1.0f, 1.0f, (float)(v->targetPitch - 60) / 64.0f), s[noteCurve]) : 0.0f;
            case srcBend: return e.bend;
            case srcModWheel: return e.wheel;
            case srcAftertouch: return e.pressure;
            case srcSlide: return e.slide;
            case srcRandom: return v ? v->random : 0.0f;
            case srcMacro1: case srcMacro2: case srcMacro3: case srcMacro4: return s[(size_t)(macroBase + source - srcMacro1)];
            case srcMacro5: case srcMacro6: case srcMacro7: case srcMacro8: return s[(size_t)(macroBase + 4 + source - srcMacro5)];
            default: return 0;
        }
    }
    void modulation(const Voice* v, const Settings& s, const Expression& e, std::array<float, targetCount>& out) const noexcept {
        out.fill(0);
        for (int i = 0; i < slots; ++i) {
            const auto target = roundToInt(s[(size_t)slot(i, slotTarget)]);
            const auto source = roundToInt(s[(size_t)slot(i, slotSource)]);
            const auto amount = s[(size_t)slot(i, slotAmount)];
            if (target <= tgtNone || target >= targetCount || source <= srcNone || amount == 0) continue;
            auto value = sourceValue(v, source, e, s) * amount;
            const auto via = roundToInt(s[(size_t)slot(i, slotVia)]);
            if (via > srcNone) value *= sourceValue(v, via, e, s);
            out[(size_t)target] += value;
        }
    }

    static int lfoRateTarget(int l) noexcept { return l < 4 ? tgtLfo1Rate + l : tgtLfo5Rate + l - 4; }
    static float warpFactor(int warp, float a) noexcept {
        return warp == warpSync ? 1 + a * 7 : warp == warpMirror ? 1 + a : warp == warpSqueeze ? 1 / (1 - a * .95f)
            : warp == warpBendPlus ? 1 + a * 3 : warp == warpBendMinus ? 1 + a * 4 : 1.0f;
    }
    /** Starts a glide from the voice's current pitch to its target over `samples` (0: jump). */
    static void beginGlide(Voice& v, int samples) noexcept {
        if (samples > 0 && std::abs(v.pitch - v.targetPitch) > 1.0e-6) { v.glideFrom = v.pitch; v.glideTotal = v.glideRemaining = samples; }
        else { v.pitch = v.targetPitch; v.glideRemaining = 0; }
    }
    double lfoHz(const Settings& s, int l, double bpm, float mod) const noexcept {
        double hz = s[(size_t)lfo(l, lfoRate)];
        if (s[(size_t)lfo(l, lfoSync)] >= .5f)
            hz = bpm / 60.0 / lfoDivisionBeats[jlimit(0, lfoDivisionCount - 1, roundToInt(s[(size_t)lfo(l, lfoDivision)]))];
        return hz * std::exp2(mod * 4.0);
    }

    // ---- voices ----
    void startVoice(Voice& v, int note, float velocityValue, const Settings& s, bool keepLevel) noexcept {
        const bool wasActive = v.active && keepLevel;
        v.active = true; v.held = true; v.sustained = false; v.stealing = false;
        v.fade = 1; v.fadeStep = 0;
        v.note = note; v.velocity = velocityValue; v.age = ++serial;
        v.random = rng.bipolar();
        v.rng.state = rng.next() | 1u;
        // 仅连奏: glide only while another key is still held (a fresh phrase starts on pitch).
        bool othersHeld = stackSize > 1;
        for (const auto& other : voices) if (&other != &v && other.active && other.held) othersHeld = true;
        const auto glideMs = s[glideMode] >= .5f && !othersHeld ? 0.0f : s[glide];
        v.targetPitch = tuned(note);
        const auto from = lastPitch >= 0 && glideMs > 0 ? lastPitch : v.targetPitch;
        if (!wasActive) v.pitch = from;
        beginGlide(v, (int)(glideMs * .001 * rate));
        for (auto& e : v.env) { if (!wasActive) e.level = 0; e.stage = EnvState::attack; }
        v.samplesSinceOn = 0;
        for (int l = 0; l < lfos; ++l) {
            const auto mode = roundToInt(s[(size_t)lfo(l, lfoMode)]);
            if (mode != 0 || !wasActive) {
                v.lfoPhase[(size_t)l] = s[(size_t)lfo(l, lfoPhase)] / 360.0f;
                v.lfoHeld[(size_t)l] = rng.bipolar(); v.lfoPrevious[(size_t)l] = rng.bipolar();
                v.lfoDone[(size_t)l] = false;
            }
            v.lfoPrimed[(size_t)l] = false;
        }
        if (!wasActive) {
            for (int o = 0; o < oscillators; ++o) {
                const auto start = s[(size_t)osc(o, oscPhase)] / 360.0f, spread = s[(size_t)osc(o, oscRandomPhase)];
                for (auto& p : v.phase[(size_t)o]) { const auto x = start + spread * rng.unit(); p = x - std::floor(x); }
                v.last[(size_t)o] = 0;
            }
            v.subPhase = 0;
            for (auto& f : v.filter) {
                for (auto& c : f.channel) {
                    c.a = {}; c.b = {}; c.formants = {}; c.ladderState = {};
                    if (c.comb) std::fill(c.comb, c.comb + combLength, 0.0f);
                }
                f.combWrite = 0;
            }
            v.pink = {}; v.colourState = {}; v.crackle = 0; v.lastSub = 0; v.lastNoise = 0;
            v.primed = false;
        }
        lastPitch = v.targetPitch;
    }
    void release(Voice& v) noexcept {
        v.held = false;
        for (auto& e : v.env) if (e.stage != EnvState::idle) e.stage = EnvState::release;
    }
    int countPlaying() const noexcept {
        int count = 0;
        for (const auto& v : voices) if (v.active && !v.stealing) ++count;
        return count;
    }
    Voice& allocate(const Settings& s) noexcept {
        const auto limit = jlimit(1, maxPolyphony, roundToInt(s[polyphony]));
        while (countPlaying() >= limit) {
            Voice* victim = nullptr;
            for (auto& v : voices) if (v.active && !v.stealing) {
                const bool released = !v.held && !v.sustained;
                const bool victimReleased = victim && !victim->held && !victim->sustained;
                if (!victim || (released && !victimReleased) || (released == victimReleased && v.age < victim->age)) victim = &v;
            }
            if (!victim) break;
            victim->stealing = true;
            victim->fadeStep = 1.0f / std::max(1.0f, (float)(.003 * rate));
        }
        for (auto& v : voices) if (!v.active) return v;
        Voice* oldest = &voices.front();
        for (auto& v : voices) if (v.age < oldest->age) oldest = &v;
        oldest->active = false;
        return *oldest;
    }
    Voice* monoVoice() noexcept { return &voices.front(); }

    // ---- per-block target computation ----
    struct Targets {
        std::array<OscTarget, oscillators> osc;
        double subIncrement = 0; float subGainL = 0, subGainR = 0; int subLevel = 0, subFrame = 0, subRoute = 0;
        float noiseGainL = 0, noiseGainR = 0, noiseColour = 0; int noiseType = 0, noiseRoute = 0; bool noiseOn = false, subOn = false;
        std::array<FilterTarget, filters> filter;
        float ampL = 1, ampR = 1;
    };
    void computeTargets(Voice& v, const Settings& s, const std::array<float, targetCount>& m, float bendSemis, Targets& t) const noexcept {
        const auto base = v.pitch + s[transpose] + bendSemis + m[tgtPitch] * 24;
        for (int o = 0; o < oscillators; ++o) {
            auto& target = t.osc[(size_t)o];
            target.on = s[(size_t)osc(o, oscOn)] >= .5f;
            if (!target.on) continue;
            const auto at = [&](Oscillator p) { return (size_t)osc(o, p); };
            const auto mod = [&](int offset) { return m[(size_t)(tgtAPitch + o * oscTargetStride + offset)]; };
            target.table = jlimit(0, customTable, roundToInt(s[at(oscTable)]));
            target.user = target.table == customTable ? userTables[(size_t)o].get() : nullptr;
            if (target.table == customTable && !target.user) target.table = 0;  // nothing loaded yet: basic table
            target.warp = jlimit(0, 8, roundToInt(s[at(oscWarp)]));
            target.warp2 = jlimit(0, 8, roundToInt(s[at(oscWarp2)]));
            target.warp2Amount = clamp01(s[at(oscWarp2Amount)] + m[(size_t)(tgtAWarp2 + o)]);
            target.route = jlimit(0, 3, roundToInt(s[at(oscRoute)]));
            constexpr int defaultSource[]{1, 0, 0};
            const auto chosen = jlimit(0, 5, roundToInt(s[at(oscFmSource)]));
            target.fmSource = chosen == 0 ? defaultSource[o] : chosen - 1;
            const auto semis = base + s[at(oscOctave)] * 12 + s[at(oscSemi)] + s[at(oscFine)] * .01 + mod(0) * 24;
            target.increment = std::min(.45, 440.0 * std::exp2((semis - 69) / 12.0) / rate);
            target.position = clamp01(s[at(oscPosition)] + mod(1));
            target.warpAmount = clamp01(s[at(oscWarpAmount)] + mod(2));
            const auto detune = clamp01(s[at(oscDetune)] + mod(3));
            const auto blend = clamp01(s[at(oscBlend)] + mod(4));
            const auto pan = jlimit(-1.0f, 1.0f, s[at(oscPan)] + mod(5) * 2);
            const auto levelValue = clamp01(s[at(oscLevel)] + mod(6));
            const auto unison = target.unison = jlimit(1, maxUnison, roundToInt(s[at(oscUnison)]));
            const auto width = s[at(oscWidth)];
            const auto spreadCents = 100.0f * std::pow(detune, 1.5f);
            float power = 0, highest = 1;
            for (int u = 0; u < unison; ++u) {
                const auto offset = unison == 1 ? 0.0f : 2.0f * u / (unison - 1) - 1;
                const bool centre = unison == 1 || std::abs(offset) <= 1.0f / (unison - 1) + 1.0e-4f;
                const auto w = unison == 1 ? 1.0f : centre ? 1 - blend : blend;
                target.weight[(size_t)u] = w;
                power += w * w;
                target.ratio[(size_t)u] = std::exp2(spreadCents * offset / 1200.0f);
                highest = std::max(highest, target.ratio[(size_t)u]);
                const auto gains = panGains(offset * width);
                target.panL[(size_t)u] = gains.left; target.panR[(size_t)u] = gains.right;
            }
            const auto normal = power > 1.0e-9f ? 1 / std::sqrt(power) : 0.0f;
            for (int u = 0; u < unison; ++u) {
                target.weight[(size_t)u] *= normal;
                target.panL[(size_t)u] *= target.weight[(size_t)u];
                target.panR[(size_t)u] *= target.weight[(size_t)u];
            }
            // Phase warps read the table faster than the played pitch: pick the mip level for the steepest slope.
            const auto syncFactor = warpFactor(target.warp, target.warpAmount) * warpFactor(target.warp2, target.warp2Amount);
            target.level = mipLevel(target.increment * highest * syncFactor, rate);
            const auto gains = panGains(pan);
            target.gainL = levelValue * gains.left; target.gainR = levelValue * gains.right;
        }
        t.subOn = s[subBase + subOn] >= .5f;
        if (t.subOn) {
            const auto semis = base + s[subBase + subOctave] * 12;
            t.subIncrement = std::min(.45, 440.0 * std::exp2((semis - 69) / 12.0) / rate);
            t.subLevel = mipLevel(t.subIncrement, rate);
            t.subFrame = jlimit(0, 3, roundToInt(s[subBase + subShape]));
            t.subRoute = jlimit(0, 3, roundToInt(s[subBase + subRoute]));
            const auto gains = panGains(s[subBase + subPan]);
            const auto levelValue = clamp01(s[subBase + subLevel] + m[tgtSubLevel]);
            t.subGainL = levelValue * gains.left; t.subGainR = levelValue * gains.right;
        }
        t.noiseOn = s[noiseBase + noiseOn] >= .5f;
        if (t.noiseOn) {
            t.noiseType = jlimit(0, 2, roundToInt(s[noiseBase + noiseType]));
            t.noiseRoute = jlimit(0, 3, roundToInt(s[noiseBase + noiseRoute]));
            const auto colour = s[noiseBase + noiseColor];
            const auto corner = colour < 0 ? 20000.0 * std::pow(.01, -colour) : 20.0 * std::pow(250.0, colour);
            t.noiseColour = (float)(1 - std::exp(-2 * pi * std::min(corner, .45 * rate) / rate));
            const auto gains = panGains(s[noiseBase + noisePan]);
            const auto levelValue = clamp01(s[noiseBase + noiseLevel] + m[tgtNoiseLevel]);
            // Same in-band density at 2x: white noise spreads its power over twice the bandwidth.
            const auto density = std::sqrt((float)factor);
            t.noiseGainL = levelValue * gains.left * density; t.noiseGainR = levelValue * gains.right * density;
        }
        for (int f = 0; f < filters; ++f) {
            auto& target = t.filter[(size_t)f];
            target.on = s[(size_t)flt(f, filterOn)] >= .5f;
            if (!target.on) continue;
            const auto mod = [&](int offset) { return m[(size_t)(tgtF1Cutoff + f * 4 + offset)]; };
            target.type = jlimit(0, 10, roundToInt(s[(size_t)flt(f, filterType)]));
            target.fm = s[(size_t)flt(f, filterFm)];
            target.fmSource = jlimit(0, 4, roundToInt(s[(size_t)flt(f, filterFmSource)]));
            const auto octaves = (float)(v.targetPitch - 60) / 12.0f * s[(size_t)flt(f, filterKeytrack)]
                + s[(size_t)flt(f, filterEnvAmount)] / 12.0f * v.env[1].level + mod(0) * 10;
            const auto nyquistSafe = (float)std::min(20000.0, .45 * rate);
            const auto cutoff = jlimit(20.0f, nyquistSafe, s[(size_t)flt(f, filterCutoff)] * std::exp2(octaves));
            v.cutoffHz[(size_t)f] = cutoff;
            const auto resonance = clamp01(s[(size_t)flt(f, filterResonance)] + mod(1));
            const auto driveDb = jlimit(0.0f, 36.0f, s[(size_t)flt(f, filterDrive)] + mod(2) * 36);
            target.drive = dbToGain(driveDb);
            target.driveComp = driveDb > .01f ? std::pow(target.drive, -.5f) : 1.0f;
            target.mix = clamp01(s[(size_t)flt(f, filterMix)] + mod(3));
            target.g = (float)std::tan(pi * cutoff / rate);
            target.gain = 1;
            switch (target.type) {
                case fLp24: case fHp24: target.k = 1.848f; target.k2 = .765f * (1 - .97f * resonance); break;
                case fPeak: target.k = .5f; target.gain = resonance * 7; break;
                case fLadder: target.k = resonance * 4; target.gain = 1 + target.k * .6f; break;
                case fCombPlus: case fCombMinus:
                    // Feedback approaches 0.999 so a comb can ring like a plucked string (Karplus-Strong).
                    target.k = (target.type == fCombPlus ? 1 : -1) * .999f * (1 - (1 - resonance) * (1 - resonance));
                    target.delay = jlimit(2.0f, (float)combLength - 3, (float)(rate / cutoff));
                    break;
                case fFormant: {
                    const auto s4 = clamp01(std::log(cutoff / 20.0f) / std::log(1000.0f)) * 4;
                    const auto k = std::min(3, (int)s4);
                    const auto frac = s4 - k;
                    for (int i = 0; i < 3; ++i) {
                        const auto centre = std::exp(std::log(vowels[k].f[i]) * (1 - frac) + std::log(vowels[k + 1].f[i]) * frac);
                        target.formantG[(size_t)i] = (float)std::tan(pi * std::min((double)centre, .45 * rate) / rate);
                        target.formantGain[(size_t)i] = vowels[k].g[i] * (1 - frac) + vowels[k + 1].g[i] * frac;
                    }
                    target.formantK = 1 / (4 + resonance * 16);
                    break;
                }
                default: target.k = 1.414f * (1 - .985f * resonance); break;
            }
        }
        // 6 dB of fixed per-voice headroom: a three-note chord of full-level saws peaks near -4 dBFS at the default -6 dB master.
        const auto amp = .5f * jlimit(0.0f, 2.0f, 1 + m[tgtAmp]);
        const auto velocitySens = s[velocity];
        const auto velocityGain = 1 + (std::pow(shaped(v.velocity, s[velocityCurve]), 1.6f) - 1) * velocitySens;
        const auto gains = panGains(m[tgtPan] * 2);
        t.ampL = amp * velocityGain * gains.left; t.ampR = amp * velocityGain * gains.right;
    }

    /** Per-voice LFO outputs for the next `count` samples: silent during the delay, then rising over the fade (rise)
     *  time, then smoothed (a one-pole lag up to ~250 ms that rounds off steps and corners). */
    void evaluateLfos(Voice& v, const Settings& s, int count) const noexcept {
        for (int l = 0; l < lfos; ++l) {
            const auto mode = roundToInt(s[(size_t)lfo(l, lfoMode)]);
            const auto shape = roundToInt(s[(size_t)lfo(l, lfoShape)]);
            const auto delaySamples = s[(size_t)lfo(l, lfoDelay)] * .001 * rate;
            const auto running = v.samplesSinceOn - delaySamples;
            const auto fadeMs = s[(size_t)lfo(l, lfoFade)];
            const auto fade = running < 0 ? 0.0f : fadeMs <= 0 ? 1.0f : (float)std::min(1.0, running / (fadeMs * .001 * rate));
            float raw;
            if (mode == 0) raw = globalValue[(size_t)l] * fade;
            else {
                const auto phase = v.lfoDone[(size_t)l] ? .99999f : v.lfoPhase[(size_t)l];
                const auto* curve = shape == customLfoShape ? lfoCurves[(size_t)l].get() : nullptr;
                raw = (curve ? curve->value(phase) : lfoShapeValue(shape == customLfoShape ? 0 : shape, phase,
                    v.lfoHeld[(size_t)l], v.lfoPrevious[(size_t)l])) * fade;
            }
            const auto smooth = s[(size_t)lfo(l, lfoSmooth)];
            auto& value = v.lfoValue[(size_t)l];
            if (smooth <= 0 || !v.lfoPrimed[(size_t)l]) value = raw;
            else value += (raw - value) * (float)(1 - std::exp(-count / (smooth * smooth * .25 * rate)));
            v.lfoPrimed[(size_t)l] = true;
        }
    }
    void advanceLfos(Voice& v, const Settings& s, const std::array<float, targetCount>& m, double bpm, int frames) noexcept {
        for (int l = 0; l < lfos; ++l) {
            const auto mode = roundToInt(s[(size_t)lfo(l, lfoMode)]);
            if (mode == 0 || v.lfoDone[(size_t)l]) continue;
            if (v.samplesSinceOn < s[(size_t)lfo(l, lfoDelay)] * .001 * rate) continue;  // held at its start phase while delayed
            auto& phase = v.lfoPhase[(size_t)l];
            phase += (float)(lfoHz(s, l, bpm, m[(size_t)lfoRateTarget(l)]) * frames / rate);
            if (phase >= 1) {
                if (mode == 2) { v.lfoDone[(size_t)l] = true; phase = .99999f; }
                else {
                    phase -= std::floor(phase);
                    v.lfoPrevious[(size_t)l] = v.lfoHeld[(size_t)l];
                    v.lfoHeld[(size_t)l] = v.rng.bipolar();
                }
            }
        }
    }

    void renderVoice(Voice& v, const Settings& s, float wheel, double bpm,
                     float* outL, float* outR, int count) noexcept {
        evaluateLfos(v, s, count);
        std::array<float, targetCount> m{};
        const auto e = expression(&v, s, wheel);
        modulation(&v, s, e, m);
        Targets t;
        computeTargets(v, s, m, e.bendSemis, t);
        if (!v.primed) {
            for (int o = 0; o < oscillators; ++o) {
                v.increment[(size_t)o] = t.osc[(size_t)o].increment; v.position[(size_t)o] = t.osc[(size_t)o].position;
                v.warpAmount[(size_t)o] = t.osc[(size_t)o].warpAmount; v.warp2Amount[(size_t)o] = t.osc[(size_t)o].warp2Amount;
                v.gainL[(size_t)o] = t.osc[(size_t)o].gainL; v.gainR[(size_t)o] = t.osc[(size_t)o].gainR;
            }
            v.subIncrement = t.subIncrement; v.subGainL = t.subGainL; v.subGainR = t.subGainR;
            v.noiseGainL = t.noiseGainL; v.noiseGainR = t.noiseGainR; v.ampL = t.ampL; v.ampR = t.ampR;
            for (int f = 0; f < filters; ++f) {
                auto& fv = v.filter[(size_t)f]; const auto& ft = t.filter[(size_t)f];
                fv.g = ft.g; fv.k = ft.k; fv.k2 = ft.k2; fv.gain = ft.gain; fv.delay = ft.delay;
            }
            v.primed = true;
        }
        const auto inv = 1.0f / (float)count;
        std::array<double, oscillators> incStep{};
        std::array<float, oscillators> posStep{}, warpStep{}, warp2Step{}, gainLStep{}, gainRStep{};
        for (int o = 0; o < oscillators; ++o) {
            incStep[(size_t)o] = (t.osc[(size_t)o].increment - v.increment[(size_t)o]) * inv;
            posStep[(size_t)o] = (t.osc[(size_t)o].position - v.position[(size_t)o]) * inv;
            warpStep[(size_t)o] = (t.osc[(size_t)o].warpAmount - v.warpAmount[(size_t)o]) * inv;
            warp2Step[(size_t)o] = (t.osc[(size_t)o].warp2Amount - v.warp2Amount[(size_t)o]) * inv;
            gainLStep[(size_t)o] = (t.osc[(size_t)o].gainL - v.gainL[(size_t)o]) * inv;
            gainRStep[(size_t)o] = (t.osc[(size_t)o].gainR - v.gainR[(size_t)o]) * inv;
        }
        const auto subIncStep = (t.subIncrement - v.subIncrement) * inv;
        const auto subLStep = (t.subGainL - v.subGainL) * inv, subRStep = (t.subGainR - v.subGainR) * inv;
        const auto noiseLStep = (t.noiseGainL - v.noiseGainL) * inv, noiseRStep = (t.noiseGainR - v.noiseGainR) * inv;
        const auto ampLStep = (t.ampL - v.ampL) * inv, ampRStep = (t.ampR - v.ampR) * inv;
        std::array<float, filters> gStep{}, kStep{}, k2Step{}, filterGainStep{}, delayStep{};
        for (int f = 0; f < filters; ++f) {
            auto& fv = v.filter[(size_t)f]; const auto& ft = t.filter[(size_t)f];
            gStep[(size_t)f] = (ft.g - fv.g) * inv; kStep[(size_t)f] = (ft.k - fv.k) * inv; k2Step[(size_t)f] = (ft.k2 - fv.k2) * inv;
            filterGainStep[(size_t)f] = (ft.gain - fv.gain) * inv; delayStep[(size_t)f] = (ft.delay - fv.delay) * inv;
        }
        const bool series = s[filterRouting] >= .5f;
        // Audio-rate source values: oscillators and sub/noise from the previous sample (so any routing order works).
        const auto sourceOn = [&](int index) { return index < oscillators ? t.osc[(size_t)index].on : index == 3 ? t.subOn : t.noiseOn; };
        const auto sourceValue = [&](int index) { return index < oscillators ? v.last[(size_t)index] : index == 3 ? v.lastSub : v.lastNoise; };
        for (int i = 0; i < count; ++i) {
            for (int e = 0; e < envelopes; ++e) shapes[(size_t)e].step(v.env[(size_t)e]);
            float bus[3][2]{};  // filter 1, filter 2, direct
            const auto send = [&](int route, float l, float r) {
                if (route == routeFilter1 || route == routeBoth) { bus[0][0] += l; bus[0][1] += r; }
                if (route == routeFilter2 || route == routeBoth) { bus[1][0] += l; bus[1][1] += r; }
                if (route == routeDirect) { bus[2][0] += l; bus[2][1] += r; }
            };
            std::array<float, oscillators> current{};
            for (int o = 0; o < oscillators; ++o) {
                const auto& target = t.osc[(size_t)o];
                if (!target.on) continue;
                v.increment[(size_t)o] += incStep[(size_t)o];
                v.position[(size_t)o] += posStep[(size_t)o];
                v.warpAmount[(size_t)o] += warpStep[(size_t)o];
                v.warp2Amount[(size_t)o] += warp2Step[(size_t)o];
                v.gainL[(size_t)o] += gainLStep[(size_t)o];
                v.gainR[(size_t)o] += gainRStep[(size_t)o];
                const auto inc = v.increment[(size_t)o];
                const auto amount = v.warpAmount[(size_t)o], amount2 = v.warp2Amount[(size_t)o];
                const auto framePosition = clamp01(v.position[(size_t)o]) * (tableFrames - 1);
                const auto first = std::min(tableFrames - 2, (int)framePosition);
                const auto between = framePosition - first;
                const auto* fa = target.user ? target.user->frame(first, target.level) : tables.frame(target.table, first, target.level);
                const auto* fb = target.user ? target.user->frame(first + 1, target.level) : tables.frame(target.table, first + 1, target.level);
                const bool hasSource = sourceOn(target.fmSource);
                const auto source = hasSource ? sourceValue(target.fmSource) : 0.0f;
                float sumL = 0, sumR = 0, mono = 0;
                auto& phases = v.phase[(size_t)o];
                for (int u = 0; u < target.unison; ++u) {
                    auto& ph = phases[(size_t)u];
                    auto p = (float)ph;
                    bool silent = false;
                    // Two warp stages in series: phase warps and FM bend the read position, then quantize / ring act on the output.
                    const auto phaseWarp = [&](int warp, float a) {
                        if (warp >= warpSync && warp <= warpMirror) p = warpPhase(warp, a, p, silent);
                        else if (warp == warpFm) {
                            const auto modulator = hasSource ? source : std::sin(MathConstants<float>::twoPi * p);
                            p += a * modulator; p -= std::floor(p);
                        }
                    };
                    phaseWarp(target.warp, amount);
                    if (!silent && target.warp2 != warpNone) phaseWarp(target.warp2, amount2);
                    float value = 0;
                    if (!silent) {
                        const auto index = p * tableSize;
                        const auto at = std::min(tableSize - 1, (int)index);
                        const auto fraction = index - at;
                        const auto va = fa[at] + fraction * (fa[at + 1] - fa[at]);
                        const auto vb = fb[at] + fraction * (fb[at + 1] - fb[at]);
                        value = va + between * (vb - va);
                    }
                    const auto outputWarp = [&](int warp, float a) {
                        if (warp == warpQuantize && a > .001f) {
                            const auto levels = std::exp2(1 + (1 - a) * 7);
                            value = std::round(value * levels) / levels;
                        } else if (warp == warpRing) {
                            const auto modulator = hasSource ? source : std::sin(MathConstants<float>::twoPi * (float)ph);
                            value *= 1 + (modulator - 1) * a;
                        }
                    };
                    outputWarp(target.warp, amount);
                    outputWarp(target.warp2, amount2);
                    sumL += value * target.panL[(size_t)u];
                    sumR += value * target.panR[(size_t)u];
                    mono += value * target.weight[(size_t)u];
                    ph += inc * target.ratio[(size_t)u];
                    if (ph >= 1) ph -= std::floor(ph);
                }
                current[(size_t)o] = mono;
                send(target.route, sumL * v.gainL[(size_t)o], sumR * v.gainR[(size_t)o]);
            }
            v.last = current;
            if (t.subOn) {
                v.subIncrement += subIncStep; v.subGainL += subLStep; v.subGainR += subRStep;
                const auto value = tables.read(tBasic, t.subFrame / 3.0f, t.subLevel, (float)v.subPhase);
                v.lastSub = value;
                v.subPhase += v.subIncrement;
                if (v.subPhase >= 1) v.subPhase -= std::floor(v.subPhase);
                send(t.subRoute, value * v.subGainL, value * v.subGainR);
            }
            if (t.noiseOn) {
                v.noiseGainL += noiseLStep; v.noiseGainR += noiseRStep;
                float n[2];
                for (int c = 0; c < 2; ++c) {
                    auto white = v.rng.bipolar();
                    if (t.noiseType == 1) {
                        auto& b = v.pink[(size_t)c];
                        b[0] = .99886f * b[0] + white * .0555179f; b[1] = .99332f * b[1] + white * .0750759f;
                        b[2] = .96900f * b[2] + white * .1538520f; b[3] = .86650f * b[3] + white * .3104856f;
                        b[4] = .55000f * b[4] + white * .5329522f; b[5] = -.7616f * b[5] - white * .0168980f;
                        white = (b[0] + b[1] + b[2] + b[3] + b[4] + b[5] + b[6] + white * .5362f) * .11f;
                        b[6] = white * .115926f;
                    } else if (t.noiseType == 2) {
                        white = v.rng.unit() < .0015f / (float)factor ? v.rng.bipolar() : 0.0f;
                    }
                    auto& state = v.colourState[(size_t)c];
                    state += t.noiseColour * (white - state);
                    const auto colour = s[noiseBase + noiseColor];
                    n[c] = colour < 0 ? state : colour > 0 ? white - state : white;
                }
                v.lastNoise = .5f * (n[0] + n[1]);
                send(t.noiseRoute, n[0] * v.noiseGainL, n[1] * v.noiseGainR);
            }
            // Filters.
            float filtered[2][2]{};
            for (int f = 0; f < filters; ++f) {
                auto& fv = v.filter[(size_t)f];
                fv.g += gStep[(size_t)f]; fv.k += kStep[(size_t)f]; fv.k2 += k2Step[(size_t)f];
                fv.gain += filterGainStep[(size_t)f]; fv.delay += delayStep[(size_t)f];
                const auto& ft = t.filter[(size_t)f];
                float in[2]{bus[f][0], bus[f][1]};
                if (f == 1 && series) { in[0] += filtered[0][0]; in[1] += filtered[0][1]; }
                if (!ft.on) { filtered[f][0] = in[0]; filtered[f][1] = in[1]; continue; }
                auto g = fv.g;
                const auto k = fv.k;
                if (ft.fm != 0 && sourceOn(ft.fmSource)) {
                    const auto modulator = ft.fmSource < oscillators ? current[(size_t)ft.fmSource] : sourceValue(ft.fmSource);
                    g = std::min(6.3f, g * std::exp2(ft.fm * jlimit(-1.0f, 1.0f, modulator) * 4));  // tan(pi f/fs) scales ~linearly below fs/4
                }
                const auto a1 = 1 / (1 + g * (g + k)), a2 = g * a1, a3 = g * a2;
                const auto b1 = 1 / (1 + g * (g + fv.k2)), b2 = g * b1, b3 = g * b2;
                for (int c = 0; c < 2; ++c) {
                    auto& ch = fv.channel[(size_t)c];
                    const auto dry = in[c];
                    auto x = dry;
                    if (ft.drive > 1.001f) x = fastTanh(x * ft.drive) * ft.driveComp;
                    float y = 0, low = 0, band = 0;
                    switch (ft.type) {
                        case fLp12: ch.a.process(x, a1, a2, a3, low, band); y = low; break;
                        case fHp12: ch.a.process(x, a1, a2, a3, low, band); y = x - k * band - low; break;
                        case fBandpass: ch.a.process(x, a1, a2, a3, low, band); y = band * k; break;
                        case fNotch: ch.a.process(x, a1, a2, a3, low, band); y = x - k * band; break;
                        case fPeak: ch.a.process(x, a1, a2, a3, low, band); y = x + band * k * fv.gain; break;
                        case fLp24: {
                            ch.a.process(x, a1, a2, a3, low, band);
                            float low2 = 0, band2 = 0;
                            ch.b.process(low, b1, b2, b3, low2, band2);
                            y = low2; break;
                        }
                        case fHp24: {
                            ch.a.process(x, a1, a2, a3, low, band);
                            const auto high = x - k * band - low;
                            float low2 = 0, band2 = 0;
                            ch.b.process(high, b1, b2, b3, low2, band2);
                            y = high - fv.k2 * band2 - low2; break;
                        }
                        case fLadder: {
                            const auto G = g / (1 + g), beta = 1 - G;
                            auto& st = ch.ladderState;
                            const auto sigma = beta * (G * G * G * st[0] + G * G * st[1] + G * st[2] + st[3]);
                            const auto g4 = G * G * G * G;
                            const auto y4 = (g4 * x + sigma) / (1 + k * g4);
                            auto u = fastTanh(x - k * y4);
                            for (int stage = 0; stage < 4; ++stage) {
                                const auto vv = (u - st[(size_t)stage]) * G;
                                const auto out = vv + st[(size_t)stage];
                                st[(size_t)stage] = out + vv;
                                u = out;
                            }
                            y = u * fv.gain; break;
                        }
                        case fCombPlus: case fCombMinus: {
                            const auto length = combLength;
                            auto readPos = (float)fv.combWrite - fv.delay;
                            while (readPos < 0) readPos += (float)length;
                            const auto r0 = (int)readPos, r1 = (r0 + 1) % length;
                            const auto fraction = readPos - (float)r0;
                            const auto delayed = ch.comb[r0] + fraction * (ch.comb[r1] - ch.comb[r0]);
                            const auto out = x + fv.k * delayed;
                            ch.comb[fv.combWrite] = jlimit(-4.0f, 4.0f, out);
                            y = out * std::sqrt(std::max(0.0f, 1 - fv.k * fv.k)); break;  // unity average power for noise
                        }
                        case fFormant: {
                            for (int i2 = 0; i2 < 3; ++i2) {
                                const auto gg = ft.formantG[(size_t)i2], kk = ft.formantK;
                                const auto c1 = 1 / (1 + gg * (gg + kk)), c2 = gg * c1, c3 = gg * c2;
                                float l2 = 0, b2v = 0;
                                ch.formants[(size_t)i2].process(x, c1, c2, c3, l2, b2v);
                                y += b2v * kk * ft.formantGain[(size_t)i2] * 2.5f;
                            }
                            break;
                        }
                        default: y = x; break;
                    }
                    filtered[f][c] = dry + ft.mix * (y - dry);
                }
                if (ft.type == fCombPlus || ft.type == fCombMinus) fv.combWrite = (fv.combWrite + 1) % combLength;
            }
            float l = bus[2][0], r = bus[2][1];
            if (series) { l += filtered[1][0]; r += filtered[1][1]; }
            else { l += filtered[0][0] + filtered[1][0]; r += filtered[0][1] + filtered[1][1]; }
            v.ampL += ampLStep; v.ampR += ampRStep;
            auto gain = v.env[0].level;
            if (v.stealing) { v.fade -= v.fadeStep; if (v.fade <= 0) { v.active = false; break; } gain *= v.fade; }
            outL[i] += l * gain * v.ampL;
            outR[i] += r * gain * v.ampR;
            if (v.env[0].stage == EnvState::idle) { v.active = false; break; }
        }
        v.samplesSinceOn += count;
        if (v.glideRemaining > 0) {
            v.glideRemaining -= std::min(v.glideRemaining, count);
            // Progress 0..1 bent by the glide curve: - races towards the new key and settles, + leaves slowly.
            const auto x = 1 - (double)v.glideRemaining / std::max(1, v.glideTotal);
            const auto c = (double)s[glideCurve];
            const auto bent = c > 0 ? std::pow(x, 1 + 3 * c) : c < 0 ? 1 - std::pow(1 - x, 1 - 3 * c) : x;
            v.pitch = v.glideFrom + (v.targetPitch - v.glideFrom) * bent;
            if (v.glideRemaining == 0) v.pitch = v.targetPitch;
        }
        advanceLfos(v, s, m, bpm, count);
    }

    // ---- FX ----
    void prepareFx() {
        oversampling.reset();
        oversampling.initProcessing((size_t)maximumBlock);
        const auto chorusSize = (int)(.05 * fxRate) + 4;
        const auto delaySize = (int)(4.5 * fxRate) + 4;
        for (int c = 0; c < 2; ++c) {
            chorusBuffer[c].assign((size_t)chorusSize, 0.0f);
            delayBuffer[c].assign((size_t)delaySize, 0.0f);
        }
        reverb.prepare(fxRate, maximumBlock);
        fxScratch.setSize(2, maximumBlock);
    }
    void resetFx() noexcept {
        oversampling.reset();
        for (int c = 0; c < 2; ++c) {
            std::fill(chorusBuffer[c].begin(), chorusBuffer[c].end(), 0.0f);
            std::fill(delayBuffer[c].begin(), delayBuffer[c].end(), 0.0f);
            crushHold[c] = 0; phaserLast[c] = 0; delayToneState[c] = 0; dcState[c] = 0; dcInput[c] = 0;
        }
        phaserState = {};
        reverb.reset();
        delaySmoothed = -1;
        for (auto& band : eqBands) band.reset();
        crossover = {};
        compLevel = {};
        decimator.reset();
        chorusPhase = 0; phaserPhase = 0; chorusWrite = 0; delayWrite = 0; crushCount = 0;
        delayWasOn = false; reverbWasOn = false;
    }
    static float distort(int type, float x) noexcept {
        switch (type) {
            case 1: return jlimit(-1.0f, 1.0f, x);
            case 2: return std::sin(x * MathConstants<float>::halfPi);
            case 3: return std::tanh(x + .2f) - std::tanh(.2f);
            default: return std::tanh(x);
        }
    }
    void applyFx(float* l, float* r, int n, const Settings& s, const std::array<float, targetCount>& m, const SynthContext& context) noexcept {
        float* channels[]{l, r};
        for (const auto unit : fxOrder) switch (unit) {
            case unitDist: fxDistortion(channels, n, s, m, context); break;
            case unitComp: fxCompressor(channels, n, s, m, context); break;
            case unitEq: fxEqualiser(channels, n, s, m, context); break;
            case unitChorus: fxChorus(channels, n, s, m, context); break;
            case unitPhaser: fxPhaser(channels, n, s, m, context); break;
            case unitDelay: fxDelay(channels, n, s, m, context); break;
            case unitReverb: fxReverb(channels, n, s, m, context); break;
            default: break;
        }
    }
    void fxDistortion(float** channels, int n, const Settings& s, const std::array<float, targetCount>& m, const SynthContext& context) noexcept {
        if (s[fx(distOn)] >= .5f) {
            const auto type = jlimit(0, 5, roundToInt(s[fx(distType)]));
            const auto driveDb = jlimit(0.0f, 36.0f, s[fx(distDrive)] + m[tgtDistDrive] * 36);
            const auto wet = clamp01(s[fx(distMix)] + m[tgtDistMix]);
            if (type >= 4) {
                const auto amount = driveDb / 36;
                const auto levels = std::exp2(16 - amount * 14);
                const auto hold = 1 + (int)(amount * 31);
                for (int i = 0; i < n; ++i) {
                    if (type == 5 && crushCount++ % hold != 0) {
                        for (int c = 0; c < 2; ++c) channels[c][i] += wet * (crushHold[c] - channels[c][i]);
                        continue;
                    }
                    for (int c = 0; c < 2; ++c) {
                        const auto x = channels[c][i];
                        crushHold[c] = type == 4 ? std::round(x * levels) / levels : x;
                        channels[c][i] = x + wet * (crushHold[c] - x);
                    }
                }
            } else {
                const auto gain = dbToGain(driveDb), comp = std::pow(gain, -.4f);
                for (int c = 0; c < 2; ++c) std::copy(channels[c], channels[c] + n, fxScratch.getWritePointer(c));
                dsp::AudioBlock<float> block(fxScratch.getArrayOfWritePointers(), 2, (size_t)n);
                auto up = oversampling.processSamplesUp(block);
                for (size_t c = 0; c < up.getNumChannels(); ++c) {
                    auto* data = up.getChannelPointer(c);
                    for (size_t i = 0; i < up.getNumSamples(); ++i) data[i] = distort(type, data[i] * gain) * comp;
                }
                oversampling.processSamplesDown(block);
                for (int c = 0; c < 2; ++c) {
                    const auto* processed = fxScratch.getReadPointer(c);
                    for (int i = 0; i < n; ++i) channels[c][i] += wet * (processed[i] - channels[c][i]);
                }
            }
        }
    }
    void fxChorus(float** channels, int n, const Settings& s, const std::array<float, targetCount>& m, const SynthContext& context) noexcept {
        if (s[fx(chorusOn)] >= .5f) {
            const auto size = (int)chorusBuffer[0].size();
            const auto depth = s[fx(chorusDepth)] * .008 * fxRate, centre = .014 * fxRate;
            const auto increment = s[fx(chorusRate)] / fxRate;
            const auto wet = clamp01(s[fx(chorusMix)] + m[tgtChorusMix]);
            for (int i = 0; i < n; ++i) {
                for (int c = 0; c < 2; ++c) chorusBuffer[c][(size_t)chorusWrite] = channels[c][i];
                for (int c = 0; c < 2; ++c) {
                    float sum = 0;
                    for (int tap = 0; tap < 2; ++tap) {
                        const auto angle = 2 * pi * (chorusPhase + c * .25 + tap * .5);
                        const auto delaySamples = centre + depth * std::sin(angle);
                        auto readPos = chorusWrite - delaySamples;
                        while (readPos < 0) readPos += size;
                        const auto r0 = (int)readPos, r1 = (r0 + 1) % size;
                        const auto fraction = (float)(readPos - r0);
                        sum += chorusBuffer[c][(size_t)r0] + fraction * (chorusBuffer[c][(size_t)r1] - chorusBuffer[c][(size_t)r0]);
                    }
                    channels[c][i] += wet * (sum * .5f - channels[c][i]);
                }
                chorusWrite = (chorusWrite + 1) % size;
                chorusPhase += increment;
                if (chorusPhase >= 1) chorusPhase -= 1;
            }
        }
    }
    void fxPhaser(float** channels, int n, const Settings& s, const std::array<float, targetCount>& m, const SynthContext& context) noexcept {
        if (s[fx(phaserOn)] >= .5f) {
            const auto depth = s[fx(phaserDepth)], feedback = s[fx(phaserFeedback)];
            const auto wet = clamp01(s[fx(phaserMix)] + m[tgtPhaserMix]);
            const auto increment = s[fx(phaserRate)] / fxRate;
            for (int start = 0; start < n; start += controlBlock) {
                const auto end = std::min(n, start + controlBlock);
                float coefficient[2];
                for (int c = 0; c < 2; ++c) {
                    const auto sweep = .5 + .5 * std::sin(2 * pi * (phaserPhase + c * .25));
                    const auto frequency = std::min(.45 * fxRate, 150.0 * std::exp2(sweep * depth * 7));
                    const auto tn = std::tan(pi * frequency / fxRate);
                    coefficient[c] = (float)((tn - 1) / (tn + 1));
                }
                for (int i = start; i < end; ++i) for (int c = 0; c < 2; ++c) {
                    auto x = channels[c][i] + feedback * phaserLast[c];
                    for (auto& z : phaserState[(size_t)c]) {
                        const auto y = coefficient[c] * x + z;
                        z = x - coefficient[c] * y;
                        x = y;
                    }
                    phaserLast[c] = x;
                    channels[c][i] += wet * (x - channels[c][i]);
                }
                phaserPhase += increment * (end - start);
                if (phaserPhase >= 1) phaserPhase -= std::floor(phaserPhase);
            }
        }
    }
    void fxDelay(float** channels, int n, const Settings& s, const std::array<float, targetCount>& m, const SynthContext& context) noexcept {
        const bool delayOnNow = s[fx(delayOn)] >= .5f;
        if (delayOnNow && !delayWasOn) for (auto& b : delayBuffer) std::fill(b.begin(), b.end(), 0.0f);
        delayWasOn = delayOnNow;
        if (delayOnNow) {
            const auto size = (int)delayBuffer[0].size();
            const auto seconds = s[fx(delaySync)] >= .5f
                ? delayDivisionBeats[jlimit(0, 10, roundToInt(s[fx(delayDivision)]))] * 60.0 / std::max(20.0, context.bpm)
                : s[fx(delayTime)] * .001;
            const auto target = (float)jlimit(1.0, (double)size - 3, seconds * fxRate);
            if (delaySmoothed < 0) delaySmoothed = target;
            const auto smoothing = (float)(1 - std::exp(-1 / (.08 * fxRate)));
            const auto feedback = jlimit(0.0f, .95f, s[fx(delayFeedback)] + m[tgtDelayFeedback] * .95f);
            const auto tone = (float)(1 - std::exp(-2 * pi * std::min((double)s[fx(delayTone)], .45 * fxRate) / fxRate));
            const auto wet = clamp01(s[fx(delayMix)] + m[tgtDelayMix]);
            const bool pingPong = s[fx(delayPingPong)] >= .5f;
            for (int i = 0; i < n; ++i) {
                delaySmoothed += smoothing * (target - delaySmoothed);
                auto readPos = delayWrite - delaySmoothed;
                while (readPos < 0) readPos += (float)size;
                const auto r0 = (int)readPos, r1 = (r0 + 1) % size;
                const auto fraction = readPos - (float)r0;
                float delayed[2];
                for (int c = 0; c < 2; ++c)
                    delayed[c] = delayBuffer[c][(size_t)r0] + fraction * (delayBuffer[c][(size_t)r1] - delayBuffer[c][(size_t)r0]);
                float write[2];
                if (pingPong) {
                    write[0] = (channels[0][i] + channels[1][i]) * .5f + feedback * delayed[1];
                    write[1] = feedback * delayed[0];
                } else {
                    write[0] = channels[0][i] + feedback * delayed[0];
                    write[1] = channels[1][i] + feedback * delayed[1];
                }
                for (int c = 0; c < 2; ++c) {
                    delayToneState[c] += tone * (write[c] - delayToneState[c]);
                    delayBuffer[c][(size_t)delayWrite] = delayToneState[c];
                    channels[c][i] += wet * (delayed[c] - channels[c][i]);
                }
                delayWrite = (delayWrite + 1) % size;
            }
        }
    }
    void fxEqualiser(float** channels, int n, const Settings& s, const std::array<float, targetCount>& m, const SynthContext& context) noexcept {
        if (s[fx(eqOn)] < .5f) return;
        const auto midGain = jlimit(-18.0f, 18.0f, s[fx(eqMidGain)] + m[tgtEqMidGain] * 18);
        eqBands[0].set(Biquad::lowShelf, s[fx(eqLowFreq)], .7071, s[fx(eqLowGain)], fxRate);
        eqBands[1].set(Biquad::peak, s[fx(eqMidFreq)], s[fx(eqMidQ)], midGain, fxRate);
        eqBands[2].set(Biquad::highShelf, s[fx(eqHighFreq)], .7071, s[fx(eqHighGain)], fxRate);
        for (int c = 0; c < 2; ++c) for (int i = 0; i < n; ++i) {
            auto x = channels[c][i];
            for (auto& band : eqBands) x = band.process(x, c);
            channels[c][i] = x;
        }
    }
    /** OTT-style: per band, downward compression above -24 dBFS (up to 30:1) and upward compression below
     *  -36 dBFS (up to 4:1, at most +24 dB, nothing below -80 dBFS), stereo-linked peak detectors. */
    void fxCompressor(float** channels, int n, const Settings& s, const std::array<float, targetCount>& m, const SynthContext& context) noexcept {
        if (s[fx(compOn)] < .5f) return;
        const auto depth = clamp01(s[fx(compDepth)] + m[tgtCompDepth]);
        const auto time = jlimit(.1f, 10.0f, s[fx(compTime)]);
        const auto down = 1 - 1 / (1 + clamp01(s[fx(compDownward)]) * 29), up = 1 - 1 / (1 + clamp01(s[fx(compUpward)]) * 3);
        const auto output = dbToGain(s[fx(compGain)]);
        float c1[3], c2[3];
        Crossover3::coefficients((float)std::tan(pi * 120 / fxRate), c1[0], c1[1], c1[2]);
        Crossover3::coefficients((float)std::tan(pi * std::min(2500.0, .4 * fxRate) / fxRate), c2[0], c2[1], c2[2]);
        constexpr float attackMs[]{6, 3, 1.5f}, releaseMs[]{120, 80, 50}, makeupDb[]{7, 5, 7};
        float attack[3], releaseCoef[3], makeup[3];
        for (int b = 0; b < 3; ++b) {
            attack[b] = 1 - std::exp(-1 / (float)(attackMs[b] * time * .001 * fxRate));
            releaseCoef[b] = 1 - std::exp(-1 / (float)(releaseMs[b] * time * .001 * fxRate));
            makeup[b] = dbToGain(makeupDb[b] * (down + up) * .5f);
        }
        for (int i = 0; i < n; ++i) {
            float bands[2][3];
            for (int c = 0; c < 2; ++c) crossover[(size_t)c].process(channels[c][i], c1, c2, bands[c][0], bands[c][1], bands[c][2]);
            for (int c = 0; c < 2; ++c) channels[c][i] = 0;
            for (int b = 0; b < 3; ++b) {
                const auto x = std::max(std::abs(bands[0][b]), std::abs(bands[1][b]));
                auto& level = compLevel[(size_t)b];
                level += (x > level ? attack[b] : releaseCoef[b]) * (x - level);
                const auto db = 20 * std::log10(level + 1.0e-9f);
                float gainDb = 0;
                if (db > -24) gainDb -= (db + 24) * down;
                else if (db < -36 && db > -80) gainDb += std::min(24.0f, (-36 - db) * up);
                const auto gain = 1 + depth * (dbToGain(gainDb) * makeup[b] - 1);
                for (int c = 0; c < 2; ++c) channels[c][i] += bands[c][b] * gain;
            }
            for (int c = 0; c < 2; ++c) channels[c][i] *= output;
        }
    }
    void fxReverb(float** channels, int n, const Settings& s, const std::array<float, targetCount>& m, const SynthContext& context) noexcept {
        const bool reverbOnNow = s[fx(reverbOn)] >= .5f;
        if (reverbOnNow && !reverbWasOn) reverb.reset();
        reverbWasOn = reverbOnNow;
        if (reverbOnNow) {
            builtin::Values values{};
            values[builtin::rvPredelay] = 8; values[builtin::rvSize] = s[fx(reverbSize)];
            values[builtin::rvDecay] = s[fx(reverbDecay)]; values[builtin::rvDamping] = s[fx(reverbDamping)];
            values[builtin::rvLowCut] = 120; values[builtin::rvHighCut] = 14000; values[builtin::rvModulation] = .35f;
            values[builtin::rvWidth] = 1; values[builtin::rvMix] = clamp01(s[fx(reverbMix)] + m[tgtReverbMix]);
            for (int c = 0; c < 2; ++c) std::copy(channels[c], channels[c] + n, fxScratch.getWritePointer(c));
            reverb.process(fxScratch, n, values);
            for (int c = 0; c < 2; ++c) std::copy(fxScratch.getReadPointer(c), fxScratch.getReadPointer(c) + n, channels[c]);
        }
    }
};

SynthEngine::SynthEngine() : impl(std::make_unique<Impl>()) {}
SynthEngine::~SynthEngine() = default;

void SynthEngine::prepare(double sampleRate, int maximumBlockSize) {
    impl->fxRate = sampleRate;
    impl->rate = sampleRate * impl->factor;
    impl->maximumBlock = std::max(16, maximumBlockSize);
    // Comb memory is sized for the 2x voice rate so switching quality never allocates.
    impl->combStride = (int)std::ceil(2 * sampleRate / 20.0) + 4;
    impl->combLength = (int)std::ceil(impl->rate / 20.0) + 4;
    const auto total = impl->voices.size() * (size_t)filters * 2;
    impl->combMemory.assign(total * (size_t)impl->combStride, 0.0f);
    size_t next = 0;
    for (auto& v : impl->voices) for (auto& f : v.filter) for (auto& c : f.channel)
        c.comb = impl->combMemory.data() + (next++) * (size_t)impl->combStride;
    impl->mix.setSize(2, impl->maximumBlock);
    impl->upMix.setSize(2, impl->maximumBlock * 2);
    impl->decimator.prepare(impl->maximumBlock);
    impl->prepareFx();
    reset();
}

void SynthEngine::reset() noexcept {
    for (auto& v : impl->voices) { v.active = false; v.held = false; v.sustained = false; }
    impl->rng = {};  // renders after a reset are repeatable (random phases, noise, S&H)
    impl->globalHeld = {}; impl->globalPrevious = {}; impl->globalValue = {};
    telemetryPeak = 0;
    impl->stackSize = 0;
    impl->pedal = false;
    impl->arp = {};
    telemetryArpNote = -1;
    impl->lastPitch = -1;
    impl->globalPhase = {};
    impl->resetFx();
    impl->channelBend = {}; impl->channelPressure = {}; impl->channelSlide = {};
    impl->lastBend = impl->lastPressure = impl->lastSlide = 0;
}

void SynthEngine::pitchBend(float value, int channel) noexcept {
    value = jlimit(-1.0f, 1.0f, value);
    impl->channelBend[(size_t)jlimit(1, 16, channel)] = value;
    impl->lastBend = value;
}
void SynthEngine::aftertouch(float value, int channel) noexcept {
    value = jlimit(0.0f, 1.0f, value);
    impl->channelPressure[(size_t)jlimit(1, 16, channel)] = value;
    impl->lastPressure = value;
}
void SynthEngine::slide(float value, int channel) noexcept {
    value = jlimit(0.0f, 1.0f, value);
    impl->channelSlide[(size_t)jlimit(1, 16, channel)] = value;
    impl->lastSlide = value;
}
void SynthEngine::setTuning(std::shared_ptr<const Tuning> tuning) noexcept { impl->tuning = std::move(tuning); }

void SynthEngine::noteOn(int note, float velocityValue, const Settings& s, int channel) noexcept {
    if (!isPositiveAndBelow(note, 128)) return;
    if (s[arpOn] < .5f) { startNote(note, velocityValue, s, channel); return; }
    auto& a = impl->arp;
    // A new chord after every key was let go replaces a latched one.
    if (a.pressed == 0 && a.count > 0 && s[arpLatch] >= .5f) a.count = 0;
    ++a.pressed;
    for (int i = 0; i < a.count; ++i) if (a.keys[(size_t)i].note == note) { a.keys[(size_t)i].velocity = jlimit(0.0f, 1.0f, velocityValue); return; }
    if (a.count == 0) a.restart = true;
    if (a.count < (int)a.keys.size()) a.keys[(size_t)a.count++] = {note, jlimit(1, 16, channel), jlimit(0.0f, 1.0f, velocityValue), ++a.serial};
}

void SynthEngine::noteOff(int note, const Settings& s, int channel) noexcept {
    auto& a = impl->arp;
    if (s[arpOn] < .5f) { stopNote(note, s, channel); return; }
    a.pressed = std::max(0, a.pressed - 1);
    if (s[arpLatch] >= .5f) return;
    for (int i = 0; i < a.count; ++i) if (a.keys[(size_t)i].note == note) {
        std::copy(a.keys.begin() + i + 1, a.keys.begin() + a.count, a.keys.begin() + i);
        --a.count; break;
    }
}

void SynthEngine::startNote(int note, float velocityValue, const Settings& s, int channel) noexcept {
    if (!isPositiveAndBelow(note, 128)) return;
    auto& d = *impl;
    d.syncQuality(s);
    channel = jlimit(1, 16, channel);
    const bool mpeOn = s[mpe] >= .5f;
    for (int e = 0; e < envelopes; ++e) d.shapes[(size_t)e].configure(s, e, d.rate);
    const auto mode = roundToInt(s[voiceMode]);
    velocityValue = jlimit(0.0f, 1.0f, velocityValue);
    if (mode == 0) {
        for (auto& v : d.voices) if (v.active && v.note == note && (!mpeOn || v.channel == channel) && !v.stealing && (v.held || v.sustained)) {
            v.sustained = false; d.release(v);
        }
        auto& v = d.allocate(s);
        v.active = false;
        v.channel = channel;
        d.startVoice(v, note, velocityValue, s, false);
        return;
    }
    // Mono / legato: last-note priority over a stack of held keys.
    for (int i = 0; i < d.stackSize; ++i) if (d.stack[(size_t)i] == note) {
        std::copy(d.stack.begin() + i + 1, d.stack.begin() + d.stackSize, d.stack.begin() + i);
        --d.stackSize; break;
    }
    if (d.stackSize < 128) d.stack[(size_t)d.stackSize++] = note;
    auto& v = *d.monoVoice();
    for (size_t i = 1; i < d.voices.size(); ++i) d.voices[i].active = false;
    const bool sounding = v.active && v.env[0].stage != EnvState::idle;
    if (mode == 2 && sounding && v.held) {
        // Legato: glide to the new key without retriggering envelopes.
        const auto glideSamples = (int)(s[glide] * .001 * d.rate);
        v.note = note; v.velocity = velocityValue; v.channel = channel; v.targetPitch = d.tuned(note);
        Impl::beginGlide(v, glideSamples);
        d.lastPitch = v.targetPitch;
        return;
    }
    v.channel = channel;
    d.startVoice(v, note, velocityValue, s, sounding);
}

void SynthEngine::stopNote(int note, const Settings& s, int channel) noexcept {
    auto& d = *impl;
    const auto mode = roundToInt(s[voiceMode]);
    const bool mpeOn = s[mpe] >= .5f;
    channel = jlimit(1, 16, channel);
    if (mode == 0) {
        for (auto& v : d.voices) if (v.active && v.held && v.note == note && (!mpeOn || v.channel == channel)) {
            if (d.pedal) { v.held = false; v.sustained = true; }
            else d.release(v);
        }
        return;
    }
    for (int i = 0; i < d.stackSize; ++i) if (d.stack[(size_t)i] == note) {
        std::copy(d.stack.begin() + i + 1, d.stack.begin() + d.stackSize, d.stack.begin() + i);
        --d.stackSize; break;
    }
    auto& v = *d.monoVoice();
    if (!v.active || v.note != note) return;
    if (d.stackSize > 0) {
        const auto previous = d.stack[(size_t)d.stackSize - 1];
        if (mode == 1) { d.startVoice(v, previous, v.velocity, s, true); return; }
        const auto glideSamples = (int)(s[glide] * .001 * d.rate);
        v.note = previous; v.targetPitch = d.tuned(previous);
        Impl::beginGlide(v, glideSamples);
        d.lastPitch = v.targetPitch;
        return;
    }
    if (d.pedal) { v.held = false; v.sustained = true; }
    else d.release(v);
}

void SynthEngine::setUserTable(int oscillator, std::shared_ptr<const UserWavetable> table) noexcept {
    if (isPositiveAndBelow(oscillator, oscillators)) impl->userTables[(size_t)oscillator] = std::move(table);
}

void SynthEngine::setLfoCurve(int index, std::shared_ptr<const LfoCurve> curve) noexcept {
    if (isPositiveAndBelow(index, lfos)) impl->lfoCurves[(size_t)index] = std::move(curve);
}

void SynthEngine::setFxOrder(const FxOrder& order) noexcept {
    std::array<bool, fxUnits> seen{};
    for (const auto unit : order) {
        if (!isPositiveAndBelow(unit, fxUnits) || seen[(size_t)unit]) return;
        seen[(size_t)unit] = true;
    }
    impl->fxOrder = order;
}

void SynthEngine::allNotesOff() noexcept {
    for (auto& v : impl->voices) if (v.active) { v.sustained = false; impl->release(v); }
    impl->stackSize = 0;
    impl->pedal = false;
    impl->arp.count = impl->arp.pressed = impl->arp.soundingCount = 0;
}

/** One arpeggiator check per control block. `beat` is the song position while the transport runs, otherwise the
 *  arpeggiator's own clock, so it plays in time whether or not the project is playing. */
void SynthEngine::arpTick(const Settings& s, double beat) noexcept {
    auto& d = *impl;
    auto& a = d.arp;
    const bool on = s[arpOn] >= .5f;
    const auto stopSounding = [&] {
        for (int i = 0; i < a.soundingCount; ++i) stopNote(a.sounding[(size_t)i], s, a.soundingChannel);
        a.soundingCount = 0;
    };
    if (on != a.wasOn) {
        a.wasOn = on;
        stopSounding();
        if (on) {
            // Notes started before the arpeggiator was switched on let go; keys pressed since are already its pattern.
            for (auto& v : d.voices) if (v.active) { v.sustained = false; d.release(v); }
        } else a.count = a.pressed = 0;
    }
    if (!on) return;
    if (s[arpLatch] < .5f && a.pressed == 0) a.count = 0;  // latch switched off with no key down
    if (a.soundingCount > 0 && (beat >= a.offAt || a.count == 0)) stopSounding();
    if (a.count == 0) return;
    const auto length = arpRateBeats[jlimit(0, (int)std::size(arpRateBeats) - 1, roundToInt(s[arpRate]))];
    const auto swingDelay = s[arpSwing] * length * .5;
    const auto step = (int64_t)std::floor(beat / length);
    const bool due = step != a.lastStep && ((step & 1) == 0 || beat - (double)step * length >= swingDelay);
    if (!a.restart && !due) return;
    a.lastStep = step;
    const bool fresh = a.restart;  // first key: play at once, off the grid
    if (fresh) a.steps = 0;
    a.restart = false;
    // The pattern: held keys by pitch (or in the order played), repeated up the chosen number of octaves.
    auto keys = a.keys;
    using ArpKey = Impl::ArpKey;
    const auto mode = jlimit(0, (int)arpChord, roundToInt(s[arpMode]));
    if (mode == arpPlayed) std::sort(keys.begin(), keys.begin() + a.count, [](auto& x, auto& y) { return x.order < y.order; });
    else std::sort(keys.begin(), keys.begin() + a.count, [](auto& x, auto& y) { return x.note < y.note; });
    const auto octaves = jlimit(1, 4, roundToInt(s[arpOctaves]));
    const int n = a.count * octaves;
    const auto noteAt = [&](int i) { const auto& k = keys[(size_t)(i % a.count)]; return std::pair{std::min(127, k.note + 12 * (i / a.count)), k}; };
    stopSounding();
    const auto onset = fresh ? beat : (double)step * length + ((step & 1) ? swingDelay : 0);
    a.offAt = std::max(beat + length * .02, onset + std::max(.05f, s[arpGate]) * length);
    const auto play = [&](int note, const ArpKey& key) {
        startNote(note, key.velocity, s, key.channel);
        a.soundingChannel = key.channel;
        if (a.soundingCount < (int)a.sounding.size()) a.sounding[(size_t)a.soundingCount++] = note;
    };
    const auto k = a.steps++;
    if (mode == arpChord) {
        const auto octave = (int)(k % octaves);
        for (int i = 0; i < a.count; ++i) play(std::min(127, keys[(size_t)i].note + 12 * octave), keys[(size_t)i]);
        return;
    }
    int index = 0;
    const auto bounce = std::max<int64_t>(1, 2 * n - 2);  // up-down without repeating the top and bottom notes
    switch (mode) {
        case arpUp: case arpPlayed: index = (int)(k % n); break;
        case arpDown: index = n - 1 - (int)(k % n); break;
        case arpUpDown: { const auto i = n == 1 ? 0 : (int)(k % bounce); index = i < n ? i : (int)bounce - i; break; }
        case arpDownUp: { const auto i = n == 1 ? 0 : (int)(k % bounce); index = n - 1 - (i < n ? i : (int)bounce - i); break; }
        case arpRandom: index = (int)(d.rng.next() % (uint32_t)n); break;
        default: break;
    }
    const auto [note, key] = noteAt(index);
    play(note, key);
}

void SynthEngine::sustainPedal(bool down, const Settings&) noexcept {
    impl->pedal = down;
    if (down) return;
    for (auto& v : impl->voices) if (v.active && v.sustained) { v.sustained = false; impl->release(v); }
}

int SynthEngine::activeVoices() const noexcept {
    int count = 0;
    for (const auto& v : impl->voices) if (v.active) ++count;
    return count;
}

void SynthEngine::render(float* left, float* right, int frames, const Settings& s, const SynthContext& context) noexcept {
    ScopedNoDenormals noDenormals;
    auto& d = *impl;
    d.syncQuality(s);
    for (int e = 0; e < envelopes; ++e) d.shapes[(size_t)e].configure(s, e, d.rate);
    const auto masterGain = dbToGain(s[master]);
    double beat = context.beat;
    const bool arpOnNow = s[arpOn] >= .5f;
    for (int offset = 0; offset < frames;) {
        const auto chunk = std::min(frames - offset, d.maximumBlock);
        auto* l = d.mix.getWritePointer(0);
        auto* r = d.mix.getWritePointer(1);
        // The voices render at the voice rate (2x in high quality) and are decimated to l/r.
        const auto voiceFrames = chunk * d.factor;
        auto* vl = d.factor == 1 ? l : d.upMix.getWritePointer(0);
        auto* vr = d.factor == 1 ? r : d.upMix.getWritePointer(1);
        std::fill(vl, vl + voiceFrames, 0.0f);
        std::fill(vr, vr + voiceFrames, 0.0f);
        for (int start = 0; start < voiceFrames; start += controlBlock) {
            const auto count = std::min(controlBlock, voiceFrames - start);
            if (arpOnNow || d.arp.wasOn) {
                if (!context.playing && d.arp.restart) d.arp.clock = 0;  // stopped: the first key starts the grid
                arpTick(s, context.playing ? beat : d.arp.clock);
                if (!context.playing) d.arp.clock += count / d.rate * context.bpm / 60.0;
            }
            // Global (free-running) LFOs.
            for (int i = 0; i < lfos; ++i) {
                const auto shape = roundToInt(s[(size_t)lfo(i, lfoShape)]);
                const auto rateHz = d.lfoHz(s, i, context.bpm, 0);
                double phase;
                if (s[(size_t)lfo(i, lfoSync)] >= .5f && context.playing) {
                    const auto beats = lfoDivisionBeats[jlimit(0, lfoDivisionCount - 1, roundToInt(s[(size_t)lfo(i, lfoDivision)]))];
                    phase = beat / beats + s[(size_t)lfo(i, lfoPhase)] / 360.0;
                } else phase = d.globalPhase[(size_t)i] + s[(size_t)lfo(i, lfoPhase)] / 360.0;
                phase -= std::floor(phase);
                const auto* curve = shape == customLfoShape ? d.lfoCurves[(size_t)i].get() : nullptr;
                d.globalValue[(size_t)i] = curve ? curve->value((float)phase) : lfoShapeValue(shape == customLfoShape ? 0 : shape,
                    (float)phase, d.globalHeld[(size_t)i], d.globalPrevious[(size_t)i]);
                auto next = d.globalPhase[(size_t)i] + rateHz * count / d.rate;
                if (next >= 1) {
                    next -= std::floor(next);
                    d.globalPrevious[(size_t)i] = d.globalHeld[(size_t)i];
                    d.globalHeld[(size_t)i] = d.rng.bipolar();
                }
                d.globalPhase[(size_t)i] = next;
                telemetryPhases[(size_t)i] = (float)phase;
            }
            for (auto& v : d.voices) if (v.active)
                d.renderVoice(v, s, wheel, context.bpm, vl + start, vr + start, count);
            beat += count / d.rate * context.bpm / 60.0;
        }
        if (d.factor == 2) {
            d.decimator.process(vl, l, chunk, 0);
            d.decimator.process(vr, r, chunk, 1);
        }
        // Global destinations follow the newest voice (or global sources alone).
        const Voice* newest = nullptr;
        for (const auto& v : d.voices) if (v.active && (!newest || v.age > newest->age)) newest = &v;
        std::array<float, targetCount> m{};
        d.modulation(newest, s, d.expression(newest, s, wheel), m);
        d.applyFx(l, r, chunk, s, m, context);
        float peakValue = 0;
        bool finite = true;
        for (int i = 0; i < chunk; ++i) {
            for (int c = 0; c < 2; ++c) {
                auto& sample = c == 0 ? l[i] : r[i];
                // 5 Hz DC blocker.
                const auto x = sample;
                d.dcState[c] = x - d.dcInput[c] + .99935f * d.dcState[c];
                d.dcInput[c] = x;
                sample = d.dcState[c] * masterGain;
                if (!std::isfinite(sample)) finite = false;
                peakValue = std::max(peakValue, std::abs(sample));
            }
        }
        if (!finite) {
            reset();
            std::fill(l, l + chunk, 0.0f); std::fill(r, r + chunk, 0.0f);
            peakValue = 0;
        }
        std::copy(l, l + chunk, left + offset);
        std::copy(r, r + chunk, right + offset);
        telemetryPeak = std::max(peakValue, telemetryPeak * .9f);
        if (newest) {
            for (int e = 0; e < envelopes; ++e) {
                const auto& state = newest->env[(size_t)e];
                telemetryEnvelopes[(size_t)e] = state.level;
                telemetryStages[(size_t)e] = (float)state.stage;
                telemetryStageTimes[(size_t)e] = (float)(state.stageSamples / d.rate);
            }
            for (int i = 0; i < lfos; ++i) {
                telemetryLfos[(size_t)i] = newest->lfoValue[(size_t)i];
                // A retriggered LFO runs per voice: show the playing voice's phase, not the free-running one.
                if (roundToInt(s[(size_t)lfo(i, lfoMode)]) != 0) telemetryPhases[(size_t)i] = newest->lfoPhase[(size_t)i];
            }
            for (int o = 0; o < oscillators; ++o)
                telemetryPositions[(size_t)o] = s[(size_t)osc(o, oscOn)] >= .5f ? clamp01(newest->position[(size_t)o]) : -1.0f;
            for (int f = 0; f < filters; ++f) telemetryCutoffs[(size_t)f] = s[(size_t)flt(f, filterOn)] >= .5f ? newest->cutoffHz[(size_t)f] : 0.0f;
        } else {
            telemetryEnvelopes = {}; telemetryStages = {}; telemetryStageTimes = {};
            for (int i = 0; i < lfos; ++i) telemetryLfos[(size_t)i] = d.globalValue[(size_t)i];
            telemetryPositions = {-1, -1, -1}; telemetryCutoffs = {};
        }
        telemetryArpNote = d.arp.soundingCount > 0 ? d.arp.sounding[0] : -1;
        offset += chunk;
    }
}

const char* fxUnitId(int unit) {
    static constexpr const char* ids[]{"dist", "comp", "eq", "chorus", "phaser", "delay", "reverb"};
    return isPositiveAndBelow(unit, fxUnits) ? ids[unit] : "";
}

bool parseFxOrder(std::string_view text, FxOrder& order) {
    FxOrder parsed{};
    std::array<bool, fxUnits> seen{};
    int count = 0;
    size_t start = 0;
    while (start <= text.size()) {
        const auto comma = text.find(',', start);
        auto item = text.substr(start, comma == std::string_view::npos ? std::string_view::npos : comma - start);
        while (!item.empty() && item.front() == ' ') item.remove_prefix(1);
        while (!item.empty() && item.back() == ' ') item.remove_suffix(1);
        int unit = -1;
        for (int u = 0; u < fxUnits; ++u) if (item == fxUnitId(u)) unit = u;
        if (unit < 0 || seen[(size_t)unit] || count >= fxUnits) return false;
        seen[(size_t)unit] = true;
        parsed[(size_t)count++] = unit;
        if (comma == std::string_view::npos) break;
        start = comma + 1;
    }
    if (count != fxUnits) return false;
    order = parsed;
    return true;
}

std::string formatFxOrder(const FxOrder& order) {
    std::string text;
    for (const auto unit : order) { if (!text.empty()) text += ","; text += fxUnitId(unit); }
    return text;
}
}
