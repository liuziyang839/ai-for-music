#include "BuiltinDynamicsDSP.h"
#include <cmath>

namespace afm::builtin {
namespace {
constexpr ParameterSpec limiterParameters[]{
    {"ceiling", "天花板", -24, 0, -1, 0, "dB"},
    {"gain", "增益", -24, 36, 0, 0, "dB"},
    {"release", "释放", 5, 2000, 100, 0, "ms"},
    {"autoRelease", "自动释放", 0, 1, 1, 1, "", "关闭|开启"},
    {"lookahead", "前瞻", .5f, 5, .5f, 0, "ms"},
    {"truePeak", "真峰值", 0, 1, 0, 1, "", "关闭|4 倍检测"},
    {"link", "立体声联动", 0, 1, 1},
};
constexpr ParameterSpec gateParameters[]{
    {"threshold", "阈值", -90, 0, -36, 0, "dB"},
    {"hysteresis", "回差", 0, 36, 6, 0, "dB"},
    {"attack", "启动", 0, 200, 1, 0, "ms"},
    {"hold", "保持", 0, 2000, 50, 0, "ms"},
    {"release", "释放", 0, 3000, 100, 0, "ms"},
    {"range", "衰减深度", 0, 120, 80, 0, "dB"},
    {"lookahead", "前瞻", 0, 5, 0, 0, "ms"},
    {"highpass", "侧链高通", 20, 20000, 20, 0, "Hz"},
    {"lowpass", "侧链低通", 20, 20000, 20000, 0, "Hz"},
    {"listen", "监听侧链", 0, 1, 0, 1, "", "关闭|开启"},
    {"duck", "翻转", 0, 1, 0, 1, "", "门限|闪避"},
};
constexpr ParameterSpec saturatorParameters[]{
    {"curve", "曲线", 0, 4, 0, 1, "", "软削波|硬削波|磁带|电子管|波形折叠"},
    {"drive", "驱动", 0, 36, 6, 0, "dB"},
    {"bias", "偏置", -1, 1, 0},
    {"mix", "干湿比", 0, 1, 1},
    {"output", "输出", -36, 12, 0, 0, "dB"},
    {"autoGain", "自动增益", 0, 1, 1, 1, "", "关闭|开启"},
    {"oversampling", "过采样", 0, 2, 1, 1, "", "关闭|2 倍|4 倍"},
};
// Explicit stable IDs keep saved automation and MIDI mappings independent of
// parameter presentation order, band names and the active band count.
#define AFM_BAND(N, LABEL) \
    {"b" #N ".downThreshold", LABEL "下压阈值", -80, 0, -18, 0, "dB"}, \
    {"b" #N ".downRatio", LABEL "下压比率", 1, 20, 1}, \
    {"b" #N ".upThreshold", LABEL "上压阈值", -80, 0, -42, 0, "dB"}, \
    {"b" #N ".upRatio", LABEL "上压比率", 1, 20, 1}, \
    {"b" #N ".attack", LABEL "启动", .1f, 200, 10, 0, "ms"}, \
    {"b" #N ".release", LABEL "释放", 1, 2000, 100, 0, "ms"}, \
    {"b" #N ".gain", LABEL "增益", -24, 24, 0, 0, "dB"}, \
    {"b" #N ".solo", LABEL "独奏", 0, 1, 0, 1, "", "关闭|开启"}, \
    {"b" #N ".bypass", LABEL "旁路", 0, 1, 0, 1, "", "关闭|开启"}
constexpr ParameterSpec multibandParameters[]{
    {"bands", "频段数", 3, 4, 3, 1},
    {"crossover1", "低分频", 20, 20000, 120, 0, "Hz"},
    {"crossover2", "中分频", 20, 20000, 2500, 0, "Hz"},
    {"crossover3", "高分频", 20, 20000, 8000, 0, "Hz"},
    AFM_BAND(1, "一段"), AFM_BAND(2, "二段"), AFM_BAND(3, "三段"), AFM_BAND(4, "四段"),
};
#undef AFM_BAND
constexpr ParameterSpec compressorParameters[]{
    {"threshold", "阈值", -60, 0, -18, 0, "dB"},
    {"ratio", "比率", 1, 20, 4},
    {"knee", "拐点", 0, 24, 6, 0, "dB"},
    {"attack", "启动", .05f, 250, 10, 0, "ms"},
    {"release", "释放", 5, 2500, 120, 0, "ms"},
    {"autoRelease", "自动释放", 0, 1, 0, 1, "", "关闭|开启"},
    {"makeup", "补偿增益", -12, 36, 0, 0, "dB"},
    {"autoMakeup", "自动补偿", 0, 1, 0, 1, "", "关闭|开启"},
    {"detector", "检测方式", 0, 1, 0, 1, "", "峰值|RMS"},
    {"highpass", "侧链高通", 20, 2000, 20, 0, "Hz"},
    {"link", "立体声联动", 0, 1, 1},
    {"mix", "干湿比", 0, 1, 1},
    {"listen", "监听侧链", 0, 1, 0, 1, "", "关闭|开启"},
};
constexpr ParameterSpec deesserParameters[]{
    {"frequency", "频率", 2000, 16000, 6000, 0, "Hz"},
    {"threshold", "阈值", -60, 0, -30, 0, "dB"},
    {"range", "最大衰减", 0, 24, 8, 0, "dB"},
    {"release", "释放", 10, 500, 60, 0, "ms"},
    {"mode", "模式", 0, 1, 0, 1, "", "分频|全频"},
    {"listen", "监听齿音", 0, 1, 0, 1, "", "关闭|开启"},
};
constexpr ParameterSpec transientParameters[]{
    {"attack", "起音", -100, 100, 0, 0, "%"},
    {"sustain", "延音", -100, 100, 0, 0, "%"},
    {"output", "输出", -24, 12, 0, 0, "dB"},
};
constexpr ParameterSpec imagerParameters[]{
    {"width", "宽度", 0, 200, 100, 0, "%"},
    {"monoBelow", "低频单声道", 20, 500, 20, 0, "Hz"},
    {"output", "输出", -24, 12, 0, 0, "dB"},
};
constexpr ParameterSpec reverbParameters[]{
    {"predelay", "预延迟", 0, 250, 20, 0, "ms"},
    {"size", "空间大小", 0, 1, .5f},
    {"decay", "衰减时间", .1f, 20, 2, 0, "s"},  // RT60 below the damping region (checked at 100-1000 Hz)
    {"damping", "高频衰减", 0, 1, .5f},
    {"lowCut", "湿声低切", 20, 1000, 100, 0, "Hz"},
    {"highCut", "湿声高切", 1000, 20000, 12000, 0, "Hz"},
    {"modulation", "调制", 0, 1, .3f},
    {"width", "宽度", 0, 1, 1},
    {"mix", "干湿比", 0, 1, .25f},
    {"type", "空间类型", 0, 3, 0, 1, "", "大厅|房间|混响室|板式"},
    {"early", "早期反射", 0, 1, 0},
    {"diffusion", "扩散", 0, 1, .8f},  // input allpass gain = 0.75 x this (0.6 at the default, as before)
    {"bassMultiplier", "低频倍率", .5f, 2.5f, 1, 0, "x"},  // bass RT60 = decay x this, below the crossover
    {"crossover", "低频分频", 80, 1000, 300, 0, "Hz"},
    {"freeze", "冻结", 0, 1, 0, 1, "", "关闭|开启"},
    {"duck", "闪避", 0, 24, 0, 0, "dB"},
};
constexpr ParameterSpec delayParameters[]{
    {"time", "时间", 1, 2000, 375, 0, "ms"},
    {"sync", "同步速度", 0, 1, 1, 1, "", "关闭|开启"},
    {"division", "音符", 0, 11, 6, 1, "", "1/32|1/16T|1/16|1/16D|1/8T|1/8|1/8D|1/4T|1/4|1/4D|1/2|1/1"},
    {"feedback", "反馈", 0, 95, 35, 0, "%"},
    {"pingPong", "乒乓", 0, 1, 0, 1, "", "关闭|开启"},
    {"lowCut", "反馈低切", 20, 2000, 120, 0, "Hz"},
    {"highCut", "反馈高切", 1000, 20000, 8000, 0, "Hz"},
    {"modDepth", "调制深度", 0, 1, 0},
    {"modRate", "调制速度", .05f, 5, .5f, 0, "Hz"},
    {"duck", "闪避", 0, 24, 0, 0, "dB"},
    {"width", "宽度", 0, 1, 1},
    {"mix", "干湿比", 0, 1, .3f},
};
constexpr ParameterSpec modulationParameters[]{
    {"mode", "模式", 0, 2, 0, 1, "", "合唱|镶边|移相"},
    {"rate", "速度", .01f, 10, .8f, 0, "Hz"},
    {"depth", "深度", 0, 1, .5f},
    {"delay", "基础延迟", .1f, 30, 7, 0, "ms"},
    {"feedback", "反馈", -95, 95, 0, 0, "%"},
    {"stages", "级数", 0, 4, 1, 1, "", "2|4|6|8|12"},
    {"voices", "声部", 1, 4, 2, 1},
    {"spread", "立体声相位差", 0, 180, 90, 0, "°"},
    {"mix", "干湿比", 0, 1, .5f},
};
constexpr ParameterSpec utilityParameters[]{
    {"gain", "增益", -60, 24, 0, 0, "dB"},
    {"pan", "平衡", -100, 100, 0, 0, "%"},
    {"invertLeft", "左声道反相", 0, 1, 0, 1, "", "关闭|开启"},
    {"invertRight", "右声道反相", 0, 1, 0, 1, "", "关闭|开启"},
    {"channels", "声道", 0, 4, 0, 1, "", "立体声|只用左|只用右|左右互换|单声道"},
    {"dcBlock", "去直流", 0, 1, 0, 1, "", "关闭|开启"},
};
// Explicit stable IDs, as for the multiband compressor.
#define AFM_DEQ_BAND(N, F, LABEL)     {"b" #N ".enabled", LABEL "启用", 0, 1, 0, 1, "", "关闭|启用"},     {"b" #N ".type", LABEL "类型", 0, 2, 0, 1, "", "钟形|低架|高架"},     {"b" #N ".frequency", LABEL "频率", 20, 20000, F, 0, "Hz"},     {"b" #N ".q", LABEL "Q", .1f, 18, 1},     {"b" #N ".gain", LABEL "静态增益", -24, 24, 0, 0, "dB"},     {"b" #N ".threshold", LABEL "阈值", -60, 0, -24, 0, "dB"},     {"b" #N ".ratio", LABEL "比率", 1, 20, 4},     {"b" #N ".range", LABEL "动态范围", -24, 24, -6, 0, "dB"}
constexpr ParameterSpec dynamicEqParameters[]{
    AFM_DEQ_BAND(1, 120, "一段"), AFM_DEQ_BAND(2, 500, "二段"), AFM_DEQ_BAND(3, 3000, "三段"), AFM_DEQ_BAND(4, 7000, "四段"),
    {"attack", "启动", .1f, 200, 5, 0, "ms"},
    {"release", "释放", 5, 2000, 120, 0, "ms"},
    {"output", "输出", -24, 12, 0, 0, "dB"},
};
#undef AFM_DEQ_BAND
constexpr ParameterSpec ampParameters[]{
    {"model", "前级", 0, 2, 1, 1, "", "清音|轻失真|高增益"},
    {"gain", "增益", 0, 48, 18, 0, "dB"},
    {"bass", "低音", -12, 12, 0, 0, "dB"},
    {"mid", "中音", -12, 12, 0, 0, "dB"},
    {"treble", "高音", -12, 12, 0, 0, "dB"},
    {"presence", "临场感", 0, 12, 3, 0, "dB"},
    {"cabinet", "箱体", 0, 3, 2, 1, "", "关闭|1x12 开背|2x12|4x12"},
    {"output", "输出", -36, 12, -6, 0, "dB"},
    {"mix", "干湿比", 0, 1, 1},
};
constexpr ParameterSpec tapeParameters[]{
    {"mode", "类型", 0, 1, 0, 1, "", "磁带|黑胶"},
    {"drive", "驱动", 0, 24, 6, 0, "dB"},
    {"speed", "带速", 0, 2, 1, 1, "", "7.5 ips|15 ips|30 ips"},
    {"wow", "抖晃（慢）", 0, 1, .2f},
    {"flutter", "抖晃（快）", 0, 1, .2f},
    {"noise", "底噪", -96, -30, -72, 0, "dB"},
    {"crackle", "爆豆", 0, 1, .3f},
    {"wear", "磨损", 0, 1, .3f},
    {"seed", "随机种子", 0, 999, 1, 1},
    {"output", "输出", -24, 12, 0, 0, "dB"},
    {"mix", "干湿比", 0, 1, 1},
};
constexpr ParameterSpec autoFilterParameters[]{
    {"type", "类型", 0, 3, 0, 1, "", "低通|高通|带通|陷波"},
    {"cutoff", "截止频率", 20, 20000, 1000, 0, "Hz"},
    {"resonance", "共振 Q", .5f, 12, .7071f},
    {"drive", "驱动", 0, 24, 0, 0, "dB"},
    {"rate", "LFO 速度", .01f, 20, 1, 0, "Hz"},
    {"sync", "LFO 同步", 0, 1, 0, 1, "", "关闭|开启"},
    {"division", "LFO 音符", 0, 11, 8, 1, "", "1/32|1/16T|1/16|1/16D|1/8T|1/8|1/8D|1/4T|1/4|1/4D|1/2|1/1"},
    {"shape", "LFO 波形", 0, 3, 0, 1, "", "正弦|三角|方波|随机阶梯"},
    {"depth", "LFO 深度", 0, 4, 1, 0, "oct"},
    {"spread", "立体声相位差", 0, 180, 0, 0, "°"},
    {"envelope", "包络量", -4, 4, 0, 0, "oct"},
    {"attack", "包络启动", .1f, 100, 5, 0, "ms"},
    {"release", "包络释放", 5, 1000, 150, 0, "ms"},
    {"mix", "干湿比", 0, 1, 1},
};
constexpr ParameterSpec tremoloParameters[]{
    {"mode", "模式", 0, 1, 0, 1, "", "颤音|自动声像"},
    {"rate", "速度", .05f, 20, 4, 0, "Hz"},
    {"sync", "同步速度", 0, 1, 0, 1, "", "关闭|开启"},
    {"division", "音符", 0, 11, 5, 1, "", "1/32|1/16T|1/16|1/16D|1/8T|1/8|1/8D|1/4T|1/4|1/4D|1/2|1/1"},
    {"depth", "深度", 0, 1, .5f},
    {"shape", "波形", 0, 2, 0, 1, "", "正弦|三角|方波"},
    {"spread", "立体声相位差", 0, 180, 0, 0, "°"},
};
constexpr ParameterSpec lofiParameters[]{
    {"bits", "位深", 1, 24, 8, 0, "bit"},
    {"rate", "采样率", 500, 48000, 11025, 0, "Hz"},
    {"antiAlias", "抗混叠", 0, 1, 0, 1, "", "关闭|开启"},
    {"drive", "驱动", 0, 24, 0, 0, "dB"},
    {"output", "输出", -24, 12, 0, 0, "dB"},
    {"mix", "干湿比", 0, 1, 1},
};
constexpr ParameterSpec convolutionParameters[]{
    {"source", "脉冲响应", 0, 4, 2, 1, "", "载入的文件|小房间|中厅|大厅|板式"},
    {"length", "长度", 10, 100, 100, 0, "%"},
    {"reverse", "反向", 0, 1, 0, 1, "", "关闭|开启"},
    {"predelay", "预延迟", 0, 250, 0, 0, "ms"},
    {"lowCut", "湿声低切", 20, 1000, 20, 0, "Hz"},
    {"highCut", "湿声高切", 1000, 20000, 20000, 0, "Hz"},
    {"width", "宽度", 0, 1, 1},
    {"gain", "湿声增益", -24, 12, 0, 0, "dB"},
    {"mix", "干湿比", 0, 1, .25f},
};

// Numerical coefficients from ITU-R BS.1770-4 Annex 2, page 17.
// https://www.itu.int/dms_pubrec/itu-r/rec/bs/R-REC-BS.1770-4-201510-S!!PDF-E.pdf
constexpr float truePeakCoefficients[4][12]{
    {.001708984375f, .010986328125f, -.0196533203125f, .033203125f, -.0594482421875f, .1373291015625f,
     .97216796875f, -.102294921875f, .047607421875f, -.026611328125f, .014892578125f, -.00830078125f},
    {-.0291748046875f, .029296875f, -.0517578125f, .089111328125f, -.16650390625f, .465087890625f,
     .77978515625f, -.2003173828125f, .1015625f, -.0582275390625f, .0330810546875f, -.0189208984375f},
    {-.0189208984375f, .0330810546875f, -.0582275390625f, .1015625f, -.2003173828125f, .77978515625f,
     .465087890625f, -.16650390625f, .089111328125f, -.0517578125f, .029296875f, -.0291748046875f},
    {-.00830078125f, .014892578125f, -.026611328125f, .047607421875f, -.102294921875f, .97216796875f,
     .1373291015625f, -.0594482421875f, .033203125f, -.0196533203125f, .010986328125f, .001708984375f},
};

float dbGain(float db) noexcept { return std::pow(10.0f, db / 20.0f); }
float toDb(float gain) noexcept { return 20.0f * std::log10(std::max(gain, 1.e-12f)); }
int samples(double rate, float ms) noexcept { return std::max(0, (int)std::lround(rate * ms * .001)); }
float timeCoefficient(double rate, float ms) noexcept { return std::exp(-1.0f / (float)(rate * ms * .001)); }
}

std::span<const ParameterSpec> parameterSpecs(DynamicsKind kind) {
    switch (kind) {
        case DynamicsKind::limiter: return limiterParameters;
        case DynamicsKind::gate: return gateParameters;
        case DynamicsKind::saturator: return saturatorParameters;
        case DynamicsKind::multiband: return multibandParameters;
        case DynamicsKind::compressor: return compressorParameters;
        case DynamicsKind::deesser: return deesserParameters;
        case DynamicsKind::transient: return transientParameters;
        case DynamicsKind::imager: return imagerParameters;
        case DynamicsKind::reverb: return reverbParameters;
        case DynamicsKind::delay: return delayParameters;
        case DynamicsKind::modulation: return modulationParameters;
        case DynamicsKind::utility: return utilityParameters;
        case DynamicsKind::dynamicEq: return dynamicEqParameters;
        case DynamicsKind::convolution: return convolutionParameters;
        case DynamicsKind::amp: return ampParameters;
        case DynamicsKind::tape: return tapeParameters;
        case DynamicsKind::autoFilter: return autoFilterParameters;
        case DynamicsKind::tremolo: return tremoloParameters;
        case DynamicsKind::lofi: return lofiParameters;
    }
    return {};
}
Values defaultValues(DynamicsKind kind) {
    Values values{};
    const auto specs = parameterSpecs(kind);
    for (size_t i = 0; i < specs.size(); ++i) values[i] = specs[i].initial;
    return values;
}
const char* typeName(DynamicsKind kind) {
    switch (kind) {
        case DynamicsKind::limiter: return "afm_limiter";
        case DynamicsKind::gate: return "afm_gate";
        case DynamicsKind::saturator: return "afm_saturator";
        case DynamicsKind::multiband: return "afm_multiband";
        case DynamicsKind::compressor: return "afm_compressor";
        case DynamicsKind::deesser: return "afm_deesser";
        case DynamicsKind::transient: return "afm_transient";
        case DynamicsKind::imager: return "afm_imager";
        case DynamicsKind::reverb: return "afm_reverb";
        case DynamicsKind::delay: return "afm_delay";
        case DynamicsKind::modulation: return "afm_modulation";
        case DynamicsKind::utility: return "afm_utility";
        case DynamicsKind::dynamicEq: return "afm_dynamic_eq";
        case DynamicsKind::convolution: return "afm_convolution";
        case DynamicsKind::amp: return "afm_amp";
        case DynamicsKind::tape: return "afm_tape";
        case DynamicsKind::autoFilter: return "afm_auto_filter";
        case DynamicsKind::tremolo: return "afm_tremolo";
        case DynamicsKind::lofi: return "afm_lofi";
    }
    return "";
}
const char* displayName(DynamicsKind kind) {
    switch (kind) {
        case DynamicsKind::limiter: return "限制器";
        case DynamicsKind::gate: return "门限";
        case DynamicsKind::saturator: return "饱和";
        case DynamicsKind::multiband: return "多段压缩";
        case DynamicsKind::compressor: return "压缩器";
        case DynamicsKind::deesser: return "齿音消除";
        case DynamicsKind::transient: return "瞬态处理";
        case DynamicsKind::imager: return "立体声宽度";
        case DynamicsKind::reverb: return "混响";
        case DynamicsKind::delay: return "延迟";
        case DynamicsKind::modulation: return "调制";
        case DynamicsKind::utility: return "工具";
        case DynamicsKind::dynamicEq: return "动态均衡";
        case DynamicsKind::convolution: return "卷积混响";
        case DynamicsKind::amp: return "吉他箱头";
        case DynamicsKind::tape: return "磁带与黑胶";
        case DynamicsKind::autoFilter: return "自动滤波";
        case DynamicsKind::tremolo: return "颤音与自动声像";
        case DynamicsKind::lofi: return "Lo-Fi";
    }
    return "";
}

void StereoDelay::prepare(int maximumDelay) { audio.setSize(2, std::max(1, maximumDelay + 1)); reset(); }
void StereoDelay::reset() noexcept { audio.clear(); position = 0; }
int StereoDelay::index(int delay) const noexcept {
    const auto at = position - delay;
    return at < 0 ? at + audio.getNumSamples() : at;
}
void StereoDelay::push(float l, float r) noexcept { audio.setSample(0, position, l); audio.setSample(1, position, r); }
float StereoDelay::read(int channel, int delay) const noexcept { return audio.getSample(channel, index(delay)); }
void StereoDelay::advance() noexcept { if (++position == audio.getNumSamples()) position = 0; }

void DelayTransition::configure(int delay, double rate) noexcept {
    if (current < 0) current = delay;
    if (delay == current) return;
    previous = current; current = delay;
    remaining = length = std::max(1, samples(rate, 5));
}
float DelayTransition::read(const StereoDelay& delay, int channel) const noexcept {
    const auto value = delay.read(channel, current);
    return remaining ? value + ((float)remaining / length) * (delay.read(channel, previous) - value) : value;
}

void TruePeakDetector::reset() noexcept { history = {}; position = {}; }
TruePeakDetector::Result TruePeakDetector::process(int channel, float sample) noexcept {
    auto& ring = history[(size_t)channel];
    auto& pos = position[(size_t)channel];
    ring[(size_t)pos] = sample;
    Result result{std::abs(sample)};
    for (const auto& phase : truePeakCoefficients) {
        double sum = 0;
        int read = pos;
        for (int tap = 0; tap < 12; ++tap) {
            const auto term = (double)phase[tap] * ring[(size_t)read];
            sum += term;
            if (--read < 0) read = 11;
        }
        result.peak = std::max(result.peak, (float)std::abs(sum));
    }
    if (++pos == 12) pos = 0;
    return result;
}

void LimiterDSP::prepare(double sampleRate, int) {
    rate = sampleRate;
    delay.prepare(std::max(11, samples(rate, 5)));
    bounds.setSize(2, delay.capacity());
    reset();
}
void LimiterDSP::reset() noexcept {
    delay.reset(); detector.reset(); tap = {}; envelope = {1, 1}; reduction = {};
    for (int c = 0; c < 2; ++c) juce::FloatVectorOperations::fill(bounds.getWritePointer(c), 1.e12f, bounds.getNumSamples());
}
int LimiterDSP::latency(const Values& p) const noexcept {
    return std::max(p[truePeak] >= .5f ? 11 : 0, samples(rate, p[limiterLookahead]));
}
void LimiterDSP::process(juce::AudioBuffer<float>& audio, int frames, const Values& p) noexcept {
    const bool tp = p[truePeak] >= .5f;
    const int delaySamples = latency(p);
    tap.configure(delaySamples, rate);
    const float ceilingGain = dbGain(p[ceiling]) * (tp ? dbGain(-.04f) : (1.0f - 2.e-6f));
    const float driveGain = dbGain(p[inputGain]);
    float maximumReduction = 0;
    for (int i = 0; i < frames; ++i) {
        const std::array<float, 2> input{audio.getSample(0, i) * driveGain, audio.getSample(1, i) * driveGain};
        delay.push(input[0], input[1]);
        std::array<float, 2> target{};
        for (int c = 0; c < 2; ++c) {
            const auto analysis = detector.process(c, input[(size_t)c]);
            const float reciprocal = 1.0f / std::max(tp ? analysis.peak : std::abs(input[(size_t)c]), 1.e-12f);
            bounds.setSample(c, delay.index(0), reciprocal);
            if (tp) for (int previous = 1; previous < 12; ++previous) {
                const int at = delay.index(previous);
                bounds.setSample(c, at, std::min(bounds.getSample(c, at), reciprocal));
            }
            const auto safeGain = std::min(1.0f, ceilingGain * bounds.getSample(c, delay.index(delaySamples)));
            const auto lookaheadGain = std::min(1.0f, ceilingGain / std::max(tp ? analysis.peak : std::abs(input[(size_t)c]), 1.e-12f));
            const auto releaseMs = p[autoRelease] >= .5f ? p[limiterRelease] * (1 + 3 * (1 - envelope[(size_t)c])) : p[limiterRelease];
            const auto coefficient = timeCoefficient(rate, releaseMs);
            envelope[(size_t)c] = std::min(std::min(safeGain, lookaheadGain),
                coefficient * envelope[(size_t)c] + (1 - coefficient));
            target[(size_t)c] = envelope[(size_t)c];
        }
        const auto linked = std::min(target[0], target[1]);
        for (int c = 0; c < 2; ++c) {
            const auto gain = target[(size_t)c] + p[stereoLink] * (linked - target[(size_t)c]);
            const auto value = tap.read(delay, c) * gain;
            audio.setSample(c, i, juce::jlimit(-ceilingGain, ceilingGain, value));
            maximumReduction = std::max(maximumReduction, -toDb(gain));
        }
        delay.advance(); tap.advance();
    }
    reduction = {maximumReduction, 0, 0, 0};
}

void GateDSP::prepare(double sampleRate, int blockSize) {
    rate = sampleRate;
    delay.prepare(samples(rate, 5)); detectorDelay.prepare(samples(rate, 5));
    const juce::dsp::ProcessSpec spec{rate, (juce::uint32)blockSize, 2};
    high.prepare(spec); low.prepare(spec);
    high.setType(juce::dsp::StateVariableTPTFilterType::highpass);
    low.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
    reset();
}
void GateDSP::reset() noexcept {
    delay.reset(); detectorDelay.reset(); high.reset(); low.reset(); tap = {};
    openness = 0; holdRemaining = 0; opened = false; reduction = {};
}
int GateDSP::latency(const Values& p) const noexcept { return samples(rate, p[gateLookahead]); }
void GateDSP::process(juce::AudioBuffer<float>& audio, const juce::AudioBuffer<float>& sidechain,
                      int frames, const Values& p) noexcept {
    const auto openLevel = dbGain(p[threshold]);
    const auto closeLevel = dbGain(p[threshold] - p[hysteresis]);
    const auto floor = dbGain(-p[range]);
    const int holdSamples = samples(rate, p[hold]);
    const int attackSamples = samples(rate, p[gateAttack]), releaseSamples = samples(rate, p[gateRelease]);
    const float attackStep = 1.0f / std::max(1, attackSamples), releaseStep = 1.0f / std::max(1, releaseSamples);
    const auto delaySamples = latency(p);
    tap.configure(delaySamples, rate);
    const auto maximumFrequency = (float)rate * .49f;
    high.setCutoffFrequency(std::min(p[highpass], maximumFrequency));
    low.setCutoffFrequency(std::min(p[lowpass], maximumFrequency));
    const bool useHighpass = p[highpass] > 20, useLowpass = p[lowpass] < 20000;
    float minimumGain = 1;
    for (int i = 0; i < frames; ++i) {
        std::array<float, 2> key{};
        for (int c = 0; c < 2; ++c) {
            auto value = sidechain.getSample(c, i);
            const auto filteredHigh = high.processSample(c, value);
            if (useHighpass) value = filteredHigh;
            const auto filteredLow = low.processSample(c, value);
            key[(size_t)c] = useLowpass ? filteredLow : value;
        }
        const auto level = std::max(std::abs(key[0]), std::abs(key[1]));
        if (level >= openLevel) { opened = true; holdRemaining = holdSamples; }
        else if (opened) {
            if (level >= closeLevel) holdRemaining = holdSamples;
            else if (holdRemaining > 0) --holdRemaining;
            else opened = false;
        }
        openness = opened ? std::min(1.0f, openness + attackStep) : std::max(0.0f, openness - releaseStep);
        const auto gain = floor + (1 - floor) * (p[duck] >= .5f ? 1 - openness : openness);
        delay.push(audio.getSample(0, i), audio.getSample(1, i));
        detectorDelay.push(key[0], key[1]);
        for (int c = 0; c < 2; ++c)
            audio.setSample(c, i, p[listen] >= .5f ? tap.read(detectorDelay, c) : tap.read(delay, c) * gain);
        minimumGain = std::min(minimumGain, gain);
        delay.advance(); detectorDelay.advance(); tap.advance();
    }
    high.snapToZero(); low.snapToZero();
    reduction = {-toDb(minimumGain), 0, 0, 0};
}

SaturatorDSP::SaturatorDSP()
    : twice(2), fourTimes(2) {
    // The stock 4x FIR preset has fractional group delay, padded by a Thiran
    // allpass. Its high-frequency phase does not match an integer-delayed dry
    // path. These -100 dB FIR pairs have exactly integer base-rate delays:
    // stage one (orders 130/110): 60 frames; stage two (66/54): 15 frames.
    for (auto* processor : {&twice, &fourTimes}) {
        processor->clearOversamplingStages();
        processor->addOversamplingStage(juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple,
            .05f, -100, .06f, -100);
    }
    fourTimes.addOversamplingStage(juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple,
        .10f, -100, .12f, -100);
}
void SaturatorDSP::prepare(double sampleRate, int blockSize) {
    rate = sampleRate;
    twice.initProcessing((size_t)blockSize); fourTimes.initProcessing((size_t)blockSize);
    input.setSize(2, blockSize); alternate.setSize(2, blockSize);
    dryDelay.prepare(1 + (int)std::ceil(std::max(twice.getLatencyInSamples(), fourTimes.getLatencyInSamples())));
    reset();
}
void SaturatorDSP::reset() noexcept {
    twice.reset(); fourTimes.reset(); dryDelay.reset();
    for (auto& state : antialias) state.reset();
    inputEnergy = outputEnergy = 0; compensation = 1; previousMode = transitionMode = -1;
    transitionRemaining = 0; reduction = {};
}
int SaturatorDSP::latency(const Values& p) const noexcept {
    const auto mode = (int)std::lround(p[oversampling]);
    // ADAA contributes half an oversampled frame. The symmetric padding below
    // completes this to one base-rate sample, also included in the dry delay/PDC.
    return mode == 0 ? 0 : 1 + (int)std::lround(mode == 1 ? twice.getLatencyInSamples() : fourTimes.getLatencyInSamples());
}
float SaturatorDSP::transfer(int shape, float sample) noexcept {
    switch (shape) {
        case 0: return std::tanh(sample);
        case 1: return juce::jlimit(-1.0f, 1.0f, sample);
        case 2: {
            const auto x = juce::jlimit(-1.0f, 1.0f, sample);
            return (3 * x - x * x * x) * .5f;
        }
        case 3: return sample >= 0 ? std::tanh(sample) : .5f * std::tanh(2 * sample);
        case 4: {
            const auto wrapped = std::fmod(sample + 1.0f, 4.0f);
            const auto positive = wrapped < 0 ? wrapped + 4.0f : wrapped;
            return 1.0f - std::abs(positive - 2.0f);
        }
        default: return sample;
    }
}
double SaturatorDSP::antiderivative(int shape, double x) noexcept {
    const auto logCosh = [](double v) {
        const auto a = std::abs(v);
        return a + std::log1p(std::exp(-2 * a)) - std::log(2.0);
    };
    const auto a = std::abs(x);
    switch (shape) {
        case 0: return logCosh(x);
        case 1: return a <= 1 ? .5 * x * x : a - .5;
        case 2: return a <= 1 ? .75 * x * x - .125 * x * x * x * x : a - .375;
        case 3: return x >= 0 ? logCosh(x) : .25 * logCosh(2 * x);
        case 4: {
            auto u = std::fmod(x + 1, 4.0);
            if (u < 0) u += 4;
            return u <= 2 ? .5 * (u - 1) * (u - 1) : 1 - .5 * (u - 3) * (u - 3);
        }
        default: return .5 * x * x;
    }
}
void SaturatorDSP::render(juce::AudioBuffer<float>& audio, int frames, int mode, const Values& p) noexcept {
    const int shape = (int)std::lround(p[curve]);
    auto block = juce::dsp::AudioBlock<float>(audio).getSubBlock(0, (size_t)frames);
    auto wet = mode == 0 ? block : mode == 1 ? twice.processSamplesUp(block) : fourTimes.processSamplesUp(block);
    const auto gain = dbGain(p[drive]), dc = transfer(shape, p[bias]);
    for (size_t c = 0; c < wet.getNumChannels(); ++c) {
        auto* data = wet.getChannelPointer(c);
        for (size_t i = 0; i < wet.getNumSamples(); ++i) {
            const double x = data[i] * gain + p[bias];
            if (mode == 0) { data[i] = transfer(shape, (float)x) - dc; continue; }
            auto& state = antialias[(size_t)mode - 1];
            if (!state.primed[c]) { state.previous[c] = x; state.primed[c] = true; }
            const auto previous = state.previous[c], difference = x - previous;
            // First-order ADAA, derived from the integral over the linearly
            // interpolated input (Parker et al., DAFx-2016). Double precision
            // and the midpoint limit avoid cancellation on nearly equal inputs.
            const auto value = (float)(std::abs(difference) < 1.e-5
                ? (double)transfer(shape, (float)((x + previous) * .5))
                : (antiderivative(shape, x) - antiderivative(shape, previous)) / difference) - dc;
            state.previous[c] = x;
            auto& padding = state.padding[c];
            const int factor = 1 << mode;
            data[i] = .5f * (padding[(size_t)factor - 2] + padding[(size_t)factor - 1]);
            for (int j = 3; j > 0; --j) padding[(size_t)j] = padding[(size_t)j - 1];
            padding[0] = value;
        }
    }
    if (mode == 1) twice.processSamplesDown(block);
    if (mode == 2) fourTimes.processSamplesDown(block);
}
void SaturatorDSP::process(juce::AudioBuffer<float>& audio, int frames, const Values& p) noexcept {
    const int mode = (int)std::lround(p[oversampling]);
    const int transitionLength = std::max(1, samples(rate, 5));
    if (previousMode < 0) previousMode = mode;
    if (mode != previousMode) {
        transitionMode = previousMode; previousMode = mode; transitionRemaining = transitionLength;
        if (mode == 1) twice.reset();
        if (mode == 2) fourTimes.reset();
        if (mode > 0) antialias[(size_t)mode - 1].reset();
    }
    for (int c = 0; c < 2; ++c) {
        input.copyFrom(c, 0, audio, c, 0, frames);
        if (transitionRemaining) alternate.copyFrom(c, 0, audio, c, 0, frames);
    }
    render(audio, frames, mode, p);
    if (transitionRemaining) render(alternate, frames, transitionMode, p);
    const int delaySamples = latency(p);
    auto oldValues = p;
    oldValues[oversampling] = (float)transitionMode;
    const int oldDelay = transitionRemaining ? latency(oldValues) : delaySamples;
    const double energyCoefficient = std::exp(-1.0 / (rate * .1));
    const float gainCoefficient = (float)std::exp(-1.0 / (rate * .01));
    const auto outputGain = dbGain(p[output]);
    for (int i = 0; i < frames; ++i) {
        dryDelay.push(input.getSample(0, i), input.getSample(1, i));
        double in = 0, out = 0;
        for (int c = 0; c < 2; ++c) {
            const auto original = dryDelay.read(c, delaySamples);
            auto value = original + p[mix] * (audio.getSample(c, i) - original);
            if (transitionRemaining) {
                const auto oldDry = dryDelay.read(c, oldDelay);
                const auto oldValue = oldDry + p[mix] * (alternate.getSample(c, i) - oldDry);
                const auto weight = (float)transitionRemaining / transitionLength;
                value += weight * (oldValue - value);
            }
            audio.setSample(c, i, value);
            in += (double)original * original;
            out += (double)value * value;
        }
        inputEnergy = energyCoefficient * inputEnergy + (1 - energyCoefficient) * in;
        outputEnergy = energyCoefficient * outputEnergy + (1 - energyCoefficient) * out;
        const auto target = inputEnergy > 1.e-16 && outputEnergy > 1.e-16
            ? (float)std::sqrt(inputEnergy / outputEnergy) : 1.0f;
        compensation = gainCoefficient * compensation + (1 - gainCoefficient) * target;
        const auto level = outputGain * (p[autoGain] >= .5f ? compensation : 1.0f);
        for (int c = 0; c < 2; ++c) audio.setSample(c, i, audio.getSample(c, i) * level);
        dryDelay.advance();
        if (transitionRemaining) --transitionRemaining;
    }
    reduction = {};
}

void MultibandDSP::Crossover::prepare(const juce::dsp::ProcessSpec& spec) {
    for (auto& filter : split) filter.prepare(spec);
    for (auto& row : phase) for (auto& filter : row) {
        filter.prepare(spec); filter.setType(juce::dsp::LinkwitzRileyFilterType::allpass);
    }
}
void MultibandDSP::Crossover::reset() noexcept {
    for (auto& filter : split) filter.reset();
    for (auto& row : phase) for (auto& filter : row) filter.reset();
}
void MultibandDSP::Crossover::configure(int bands, const std::array<float, 3>& frequencies) {
    for (int i = 0; i < bands - 1; ++i) {
        split[(size_t)i].setCutoffFrequency(frequencies[(size_t)i]);
        for (int earlier = 0; earlier < i; ++earlier)
            phase[(size_t)earlier][(size_t)i].setCutoffFrequency(frequencies[(size_t)i]);
    }
}
std::array<float, 4> MultibandDSP::Crossover::process(int channel, float sample, int bands) noexcept {
    std::array<float, 4> result{};
    auto remainder = sample;
    for (int i = 0; i < bands - 1; ++i) {
        split[(size_t)i].processSample(channel, remainder, result[(size_t)i], remainder);
        // Match every later split's allpass phase on all earlier low bands.
        for (int later = i + 1; later < bands - 1; ++later)
            result[(size_t)i] = phase[(size_t)i][(size_t)later].processSample(channel, result[(size_t)i]);
    }
    result[(size_t)bands - 1] = remainder;
    return result;
}
void MultibandDSP::prepare(double sampleRate, int blockSize) {
    rate = sampleRate;
    const juce::dsp::ProcessSpec spec{rate, (juce::uint32)blockSize, 2};
    programme.prepare(spec); detector.prepare(spec); reset();
}
void MultibandDSP::reset() noexcept { programme.reset(); detector.reset(); gainDb = {}; reduction = {}; upward = {}; }
void MultibandDSP::process(juce::AudioBuffer<float>& audio, const juce::AudioBuffer<float>& sidechain,
                           int frames, const Values& p) noexcept {
    const auto bands = juce::jlimit(3, 4, (int)std::lround(p[bandCount]));
    const auto maximumFrequency = (float)rate * .49f;
    std::array<float, 3> frequencies{};
    frequencies[0] = juce::jlimit(20.0f, maximumFrequency - 2, p[crossover1]);
    frequencies[1] = juce::jlimit(frequencies[0] + 1, maximumFrequency - 1, p[crossover2]);
    frequencies[2] = juce::jlimit(frequencies[1] + 1, maximumFrequency, p[crossover3]);
    programme.configure(bands, frequencies); detector.configure(bands, frequencies);
    bool hasSolo = false;
    std::array<float, 4> attack{}, release{}, makeup{};
    for (int b = 0; b < bands; ++b) {
        const int at = firstBand + b * bandParameterCount;
        hasSolo = hasSolo || p[(size_t)at + solo] >= .5f;
        attack[(size_t)b] = timeCoefficient(rate, p[(size_t)at + bandAttack]);
        release[(size_t)b] = timeCoefficient(rate, p[(size_t)at + bandRelease]);
        makeup[(size_t)b] = dbGain(p[(size_t)at + bandGain]);
    }
    reduction = {}; upward = {};
    for (int i = 0; i < frames; ++i) {
        std::array<std::array<float, 4>, 2> signal{}, key{};
        for (int c = 0; c < 2; ++c) {
            signal[(size_t)c] = programme.process(c, audio.getSample(c, i), bands);
            key[(size_t)c] = detector.process(c, sidechain.getSample(c, i), bands);
        }
        std::array<float, 2> sum{};
        for (int b = 0; b < bands; ++b) {
            const int at = firstBand + b * bandParameterCount;
            const auto level = toDb(std::max(std::abs(key[0][(size_t)b]), std::abs(key[1][(size_t)b])));
            const auto down = std::min(0.0f, (p[(size_t)at + downThreshold] - level) * (1 - 1 / p[(size_t)at + downRatio]));
            const auto up = level <= -90 ? 0.0f : std::min(24.0f,
                std::max(0.0f, (p[(size_t)at + upThreshold] - level) * (1 - 1 / p[(size_t)at + upRatio])));
            const auto target = down + up;
            auto& previous = this->gainDb[(size_t)b];
            const auto coefficient = target < previous ? attack[(size_t)b] : release[(size_t)b];
            previous = coefficient * previous + (1 - coefficient) * target;
            const bool bypassed = p[(size_t)at + bypass] >= .5f;
            const auto gain = bypassed ? 1.0f : dbGain(previous) * makeup[(size_t)b];
            if (!hasSolo || p[(size_t)at + solo] >= .5f)
                for (int c = 0; c < 2; ++c) sum[(size_t)c] += signal[(size_t)c][(size_t)b] * gain;
            if (!bypassed) {
                reduction[(size_t)b] = std::max(reduction[(size_t)b], -previous);
                upward[(size_t)b] = std::max(upward[(size_t)b], previous);
            }
        }
        for (int c = 0; c < 2; ++c) audio.setSample(c, i, sum[(size_t)c]);
    }
}

void DynamicsDSP::prepare(double rate, int blockSize) {
    switch (kind) {
        case DynamicsKind::limiter: limiter.prepare(rate, blockSize); break;
        case DynamicsKind::gate: gate.prepare(rate, blockSize); break;
        case DynamicsKind::saturator: saturator.prepare(rate, blockSize); break;
        case DynamicsKind::multiband: multiband.prepare(rate, blockSize); break;
        case DynamicsKind::compressor: compressor.prepare(rate, blockSize); break;
        case DynamicsKind::deesser: deesser.prepare(rate, blockSize); break;
        case DynamicsKind::transient: transient.prepare(rate, blockSize); break;
        case DynamicsKind::imager: imager.prepare(rate, blockSize); break;
        case DynamicsKind::reverb: reverb.prepare(rate, blockSize); break;
        case DynamicsKind::delay: delay.prepare(rate, blockSize); break;
        case DynamicsKind::modulation: modulation.prepare(rate, blockSize); break;
        case DynamicsKind::utility: utility.prepare(rate, blockSize); break;
        case DynamicsKind::dynamicEq: dynamicEq.prepare(rate, blockSize); break;
        case DynamicsKind::convolution: convolution.prepare(rate, blockSize); break;
        case DynamicsKind::amp: amp.prepare(rate, blockSize); break;
        case DynamicsKind::tape: tape.prepare(rate, blockSize); break;
        case DynamicsKind::autoFilter: autoFilter.prepare(rate, blockSize); break;
        case DynamicsKind::tremolo: tremolo.prepare(rate, blockSize); break;
        case DynamicsKind::lofi: lofi.prepare(rate, blockSize); break;
    }
}
void DynamicsDSP::reset() noexcept {
    switch (kind) {
        case DynamicsKind::limiter: limiter.reset(); break;
        case DynamicsKind::gate: gate.reset(); break;
        case DynamicsKind::saturator: saturator.reset(); break;
        case DynamicsKind::multiband: multiband.reset(); break;
        case DynamicsKind::compressor: compressor.reset(); break;
        case DynamicsKind::deesser: deesser.reset(); break;
        case DynamicsKind::transient: transient.reset(); break;
        case DynamicsKind::imager: imager.reset(); break;
        case DynamicsKind::reverb: reverb.reset(); break;
        case DynamicsKind::delay: delay.reset(); break;
        case DynamicsKind::modulation: modulation.reset(); break;
        case DynamicsKind::utility: utility.reset(); break;
        case DynamicsKind::dynamicEq: dynamicEq.reset(); break;
        case DynamicsKind::convolution: convolution.reset(); break;
        case DynamicsKind::amp: amp.reset(); break;
        case DynamicsKind::tape: tape.reset(); break;
        case DynamicsKind::autoFilter: autoFilter.reset(); break;
        case DynamicsKind::tremolo: tremolo.reset(); break;
        case DynamicsKind::lofi: lofi.reset(); break;
    }
}
int DynamicsDSP::latency(const Values& p) const noexcept {
    switch (kind) {
        case DynamicsKind::limiter: return limiter.latency(p);
        case DynamicsKind::gate: return gate.latency(p);
        case DynamicsKind::saturator: return saturator.latency(p);
        case DynamicsKind::convolution: return ConvolutionDSP::partition;
        case DynamicsKind::amp: return amp.latency();
        case DynamicsKind::tape: return tape.latency();
        default: return 0;
    }
}
void DynamicsDSP::process(juce::AudioBuffer<float>& audio, const juce::AudioBuffer<float>& sidechain,
                          int frames, const Values& p) noexcept {
    const juce::ScopedNoDenormals noDenormals;
    switch (kind) {
        case DynamicsKind::limiter: limiter.process(audio, frames, p); break;
        case DynamicsKind::gate: gate.process(audio, sidechain, frames, p); break;
        case DynamicsKind::saturator: saturator.process(audio, frames, p); break;
        case DynamicsKind::multiband: multiband.process(audio, sidechain, frames, p); break;
        case DynamicsKind::compressor: compressor.process(audio, sidechain, frames, p); break;
        case DynamicsKind::deesser: deesser.process(audio, sidechain, frames, p); break;
        case DynamicsKind::transient: transient.process(audio, frames, p); break;
        case DynamicsKind::imager: imager.process(audio, frames, p); break;
        case DynamicsKind::reverb: reverb.process(audio, frames, p, true); break;
        case DynamicsKind::delay: delay.process(audio, frames, p, tempo); break;
        case DynamicsKind::modulation: modulation.process(audio, frames, p); break;
        case DynamicsKind::utility: utility.process(audio, frames, p); break;
        case DynamicsKind::dynamicEq: dynamicEq.process(audio, sidechain, frames, p); break;
        case DynamicsKind::convolution: convolution.process(audio, frames, p); break;
        case DynamicsKind::amp: amp.process(audio, frames, p); break;
        case DynamicsKind::tape: tape.process(audio, frames, p); break;
        case DynamicsKind::autoFilter: autoFilter.process(audio, frames, p, tempo); break;
        case DynamicsKind::tremolo: tremolo.process(audio, frames, p, tempo); break;
        case DynamicsKind::lofi: lofi.process(audio, frames, p); break;
    }
}
std::array<float, 4> DynamicsDSP::gainReduction() const noexcept {
    switch (kind) {
        case DynamicsKind::limiter: return limiter.reduction;
        case DynamicsKind::gate: return gate.reduction;
        case DynamicsKind::saturator: return saturator.reduction;
        case DynamicsKind::multiband: return multiband.reduction;
        case DynamicsKind::compressor: return compressor.reduction;
        case DynamicsKind::deesser: return deesser.reduction;
        case DynamicsKind::transient: return transient.reduction;
        case DynamicsKind::imager: return imager.reduction;
        case DynamicsKind::reverb: return reverb.reduction;
        case DynamicsKind::delay: return delay.reduction;
        case DynamicsKind::modulation: return modulation.reduction;
        case DynamicsKind::utility: return utility.reduction;
        case DynamicsKind::dynamicEq: return dynamicEq.reduction;
        case DynamicsKind::convolution: return convolution.reduction;
        case DynamicsKind::amp: return amp.reduction;
        case DynamicsKind::tape: return tape.reduction;
        case DynamicsKind::autoFilter: return autoFilter.reduction;
        case DynamicsKind::tremolo: return tremolo.reduction;
        case DynamicsKind::lofi: return lofi.reduction;
    }
    return {};
}
}
