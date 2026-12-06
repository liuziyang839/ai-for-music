#include "BuiltinAnalysisDSP.h"
#if JUCE_MODULE_AVAILABLE_juce_events
#include <juce_events/juce_events.h>
#endif
#include <numeric>
#include <complex>

namespace afm::builtin {
using namespace juce;
namespace {
// BS.1770-4 Annex 2 permits equivalent or superior interpolation. A longer
// Kaiser-windowed sinc improves the passband of the Annex's 12-tap example.
// Original sample peaks supply phase zero. The three fractional phases supply
// the remaining 4x grid points. Coefficients are prepared outside the callback.
class MeterTruePeakDetector {
public:
    MeterTruePeakDetector() {
        std::array<double, taps> window;
        juce::dsp::WindowingFunction<double>::fillWindowingTables(
            window.data(), taps, juce::dsp::WindowingFunction<double>::kaiser, false, 8.6);
        for (size_t phase = 0; phase < coefficients.size(); ++phase) {
            double sum = 0;
            for (int tap = 0; tap < taps; ++tap) {
                const auto x = tap - (31.0 + (phase + 1) * .25);
                const auto value = window[(size_t)tap] * std::sin(MathConstants<double>::pi * x)
                    / (MathConstants<double>::pi * x);
                coefficients[phase][(size_t)tap] = (float)value;
                sum += value;
            }
            for (auto& value : coefficients[phase]) value = (float)(value / sum);
        }
    }
    void reset() noexcept { history = {}; position = {}; }
    float process(int channel, float sample) noexcept {
        auto& ring = history[(size_t)channel];
        auto& pos = position[(size_t)channel];
        ring[(size_t)pos] = ring[(size_t)pos + taps] = sample;
        if (++pos == taps) pos = 0;
        float peak = std::abs(sample);
        for (const auto& phase : coefficients) {
            const auto value = std::inner_product(phase.begin(), phase.end(), ring.data() + pos, 0.0f);
            peak = std::max(peak, std::abs(value));
        }
        return peak;
    }
private:
    static constexpr int taps = 64;
    std::array<std::array<float, taps>, 3> coefficients{};
    std::array<std::array<float, taps * 2>, 2> history{};
    std::array<int, 2> position{};
};

#define EQ_BAND(N, F) \
    {"b" #N ".enabled", "第 " #N " 段启用", 0, 1, 0, 1, "", "关闭|启用"}, \
    {"b" #N ".type", "第 " #N " 段类型", 0, 7, 0, 1, "", "钟形|低架|高架|低切|高切|带阻|带通|倾斜"}, \
    {"b" #N ".frequency", "第 " #N " 段频率", 20, 24000, F, 0, "Hz"}, \
    {"b" #N ".gain", "第 " #N " 段增益", -24, 24, 0, 0, "dB"}, \
    {"b" #N ".q", "第 " #N " 段 Q", .1f, 18, .70710678f}, \
    {"b" #N ".slope", "第 " #N " 段斜率", 6, 96, 12, 6, "dB/oct"}, \
    {"b" #N ".channel", "第 " #N " 段声道", 0, 4, 0, 1, "", "立体声|Mid|Side|只左|只右"}, \
    {"b" #N ".solo", "第 " #N " 段独奏", 0, 1, 0, 1, "", "关闭|独奏"}
#define ANALYSIS_PARAMETERS(SOURCE) \
    {"fftSize", "FFT 大小", 0, 4, 2, 1, "", "1024|2048|4096|8192|16384"}, \
    {"averageMs", "平均时间", 50, 5000, 500, 0, "ms"}, \
    {"slope", "显示斜率", 0, 6, 4.5f, 0, "dB/oct"}, \
    {"channelMode", "分析声道", 0, 1, 0, 1, "", "立体声|M/S"}, \
    {"freeze", "冻结频谱", 0, 1, 0, 1, "", "实时|冻结"}, \
    {"source", "频谱来源", 0, 2, SOURCE, 1, "", "输入前|输出后|两者"}, \
    {"peakHold", "峰值保持", 0, 1, 1, 1, "", "关闭|保持"}
const ParameterSpec eqSpecs[]{EQ_BAND(1, 60), EQ_BAND(2, 120), EQ_BAND(3, 250), EQ_BAND(4, 500),
    EQ_BAND(5, 1000), EQ_BAND(6, 2500), EQ_BAND(7, 6000), EQ_BAND(8, 12000), ANALYSIS_PARAMETERS(2),
    {"phase", "相位模式", 0, 1, 0, 1, "", "最小相位|线性相位"},
    {"output", "输出增益", -24, 24, 0, 0, "dB"}};
const ParameterSpec spectrumSpecs[]{ANALYSIS_PARAMETERS(1)};
const ParameterSpec loudnessSpecs[]{
    {"target", "目标响度", -30, 0, -14, 0, "LUFS"},
    {"running", "积分测量", 0, 1, 1, 1, "", "暂停|测量"}};
#undef EQ_BAND
#undef ANALYSIS_PARAMETERS
using Coefficients = std::array<double, 6>;
constexpr Coefficients identity{1, 0, 0, 1, 0, 0};
void assign(juce::dsp::IIR::Filter<double>& filter, const Coefficients& values) noexcept {
    auto* coefficients = filter.coefficients->getRawCoefficients();
    coefficients[0] = values[0] / values[3]; coefficients[1] = values[1] / values[3];
    coefficients[2] = values[2] / values[3]; coefficients[3] = values[4] / values[3];
    coefficients[4] = values[5] / values[3];
}
void initialiseFilter(juce::dsp::IIR::Filter<double>& filter) {
    filter.coefficients = new juce::dsp::IIR::Coefficients<double>(identity);
    filter.reset();
}
Coefficients biquad(int type, double rate, double frequency, double gain, double q) noexcept {
    const auto w = MathConstants<double>::twoPi * frequency / rate;
    const auto cosine = std::cos(w), sine = std::sin(w), alpha = sine / (2 * q);
    const auto a = std::pow(10.0, gain / 40), beta = 2 * std::sqrt(a) * alpha;
    switch (type) {
        case 0: return {1 + alpha * a, -2 * cosine, 1 - alpha * a, 1 + alpha / a, -2 * cosine, 1 - alpha / a};
        case 1: return {a*((a+1)-(a-1)*cosine+beta), 2*a*((a-1)-(a+1)*cosine), a*((a+1)-(a-1)*cosine-beta),
                       (a+1)+(a-1)*cosine+beta, -2*((a-1)+(a+1)*cosine), (a+1)+(a-1)*cosine-beta};
        case 2: return {a*((a+1)+(a-1)*cosine+beta), -2*a*((a-1)+(a+1)*cosine), a*((a+1)+(a-1)*cosine-beta),
                       (a+1)-(a-1)*cosine+beta, 2*((a-1)-(a+1)*cosine), (a+1)-(a-1)*cosine-beta};
        case 3: return {(1+cosine)/2, -(1+cosine), (1+cosine)/2, 1+alpha, -2*cosine, 1-alpha};
        case 4: return {(1-cosine)/2, 1-cosine, (1-cosine)/2, 1+alpha, -2*cosine, 1-alpha};
        case 5: return {1, -2*cosine, 1, 1+alpha, -2*cosine, 1-alpha};
        default: return {alpha, 0, -alpha, 1+alpha, -2*cosine, 1-alpha};
    }
}
struct BandDesign {
    std::array<Coefficients, 8> sections{};
    int count = 0, channel = 0;
    bool enabled = false;
};
BandDesign designBand(const float* settings, double rate, bool soloing) noexcept {
    BandDesign band;
    band.enabled = settings[eqEnabled] >= .5f && (!soloing || settings[eqSolo] >= .5f);
    band.channel = roundToInt(settings[eqChannel]);
    if (!band.enabled) return band;
    const auto type = soloing ? 6 : roundToInt(settings[eqType]);
    const auto frequency = jlimit(5.0, rate*.49, (double)settings[eqFrequency]);
    const auto q = (double)settings[eqQ], gain = (double)settings[eqGain];
    const auto add = [&](const Coefficients& coefficients) { band.sections[(size_t)band.count++] = coefficients; };
    if (type == 3 || type == 4) {
        const auto order = jlimit(1, 16, roundToInt(settings[eqSlope]/6));
        if (order % 2) {
            const auto k = std::tan(MathConstants<double>::pi*frequency/rate);
            const auto b = type == 4 ? k/(1+k) : 1/(1+k);
            add({b, type == 4 ? b : -b, 0, 1, (k-1)/(k+1), 0});
        }
        for (int pair = 0; pair < order/2; ++pair) {
            const auto butterworthQ = 1/(2*std::sin(MathConstants<double>::pi*(2*pair+1)/(2*order)));
            add(biquad(type, rate, frequency, 0, butterworthQ*(pair == 0 ? q/std::sqrt(.5) : 1)));
        }
    } else if (type == 7) {
        add(biquad(1, rate, frequency, -gain/2, q));
        add(biquad(2, rate, frequency, gain/2, q));
    } else add(biquad(type, rate, frequency, gain, q));
    return band;
}
double loudnessLevel(double energy) noexcept { return energy > 1.e-12 ? -.691 + 10 * std::log10(energy) : -120; }
double peakLevel(double amplitude) noexcept { return amplitude > 1.e-6 ? 20 * std::log10(amplitude) : -120; }
var array(const std::vector<float>& values) {
    Array<var> output;
    output.ensureStorageAllocated((int)values.size());
    for (const auto value : values) output.add(value);
    return output;
}
var fields(std::initializer_list<std::pair<Identifier, var>> values) {
    auto* result = new DynamicObject();
    for (const auto& [name, value] : values) result->setProperty(name, value);
    return var(result);
}
}
std::span<const ParameterSpec> analysisParameterSpecs(AnalysisKind kind) {
    if (kind == AnalysisKind::equaliser) return eqSpecs;
    if (kind == AnalysisKind::loudness) return loudnessSpecs;
    return spectrumSpecs;
}
AnalysisValues analysisDefaultValues(AnalysisKind kind) {
    AnalysisValues result{};
    const auto specs = analysisParameterSpecs(kind);
    for (size_t i = 0; i < specs.size(); ++i) result[i] = specs[i].initial;
    return result;
}
const char* analysisTypeName(AnalysisKind kind) {
    if (kind == AnalysisKind::equaliser) return "afm_spectral_eq";
    if (kind == AnalysisKind::loudness) return "afm_lufs";
    return "afm_spectrum";
}
const char* analysisDisplayName(AnalysisKind kind) {
    if (kind == AnalysisKind::equaliser) return "均衡器（频谱）";
    if (kind == AnalysisKind::loudness) return "LUFS 响度表";
    return "频谱仪";
}
EqualiserDSP::EqualiserDSP() {
    for (auto& band : bands) for (auto& section : band.sections) for (auto& filter : section) initialiseFilter(filter);
}
void EqualiserDSP::prepare(double sampleRate) { rate = sampleRate; reset(); }
void EqualiserDSP::reset() noexcept {
    configured = false;
    for (auto& band : bands) for (auto& section : band.sections) for (auto& filter : section) filter.reset();
}
void EqualiserDSP::configure(Band& band, const float* settings, bool soloing) noexcept {
    const auto design = designBand(settings, rate, soloing);
    if (band.enabled != design.enabled || band.count != design.count || band.channel != design.channel)
        for (auto& section : band.sections) for (auto& filter : section) filter.reset();
    band.enabled = design.enabled; band.count = design.count; band.channel = design.channel;
    for (int section = 0; section < band.count; ++section)
        for (auto& filter : band.sections[(size_t)section]) assign(filter, design.sections[(size_t)section]);
}
//==============================================================================
namespace {
double sectionMagnitude(const Coefficients& k, double w) noexcept {
    const std::complex<double> z1 = std::polar(1.0, -w), z2 = std::polar(1.0, -2 * w);
    return std::abs((k[0] + k[1] * z1 + k[2] * z2) / (k[3] + k[4] * z1 + k[5] * z2));
}
}
std::unique_ptr<LinearPhaseKernel> LinearPhaseEQ::build(const AnalysisValues& values, double sampleRate) {
    const int length = firLength(sampleRate), order = juce::roundToInt(std::log2((double)length));
    bool soloing = false;
    for (int b = 0; b < eqBands; ++b)
        soloing = soloing || (values[(size_t)(b*eqBandParameters+eqEnabled)] >= .5f && values[(size_t)(b*eqBandParameters+eqSolo)] >= .5f);
    std::array<BandDesign, eqBands> designs;
    bool midSideBands = false, sideOnlyBands = false;
    for (int b = 0; b < eqBands; ++b) {
        designs[(size_t)b] = designBand(values.data()+b*eqBandParameters, sampleRate, soloing);
        if (!designs[(size_t)b].enabled) continue;
        midSideBands |= designs[(size_t)b].channel == 1 || designs[(size_t)b].channel == 2;
        sideOnlyBands |= designs[(size_t)b].channel == 3 || designs[(size_t)b].channel == 4;
    }
    auto kernel = std::make_unique<LinearPhaseKernel>();
    kernel->midSide = midSideBands;
    if (midSideBands && sideOnlyBands)
        for (const auto& d : designs) kernel->ignoredBands += d.enabled && (d.channel == 3 || d.channel == 4) ? 1 : 0;
    kernel->partitions = length / partition;
    juce::dsp::FFT inverse(order), forward(9);
    std::vector<float> work((size_t)length * 2), block(4 * partition);
    std::vector<double> window((size_t)length);
    for (int n = 0; n < length; ++n) {
        const auto x = MathConstants<double>::twoPi * n / length;   // periodic Blackman, peak on the FIR centre
        window[(size_t)n] = .42 - .5 * std::cos(x) + .08 * std::cos(2 * x);
    }
    for (int side = 0; side < 2; ++side) {
        std::fill(work.begin(), work.end(), 0.0f);
        for (int k = 0; k <= length / 2; ++k) {
            const auto w = MathConstants<double>::twoPi * k / length;
            double magnitude = 1;
            for (const auto& d : designs) {
                if (!d.enabled) continue;
                const bool applies = d.channel == 0 || (midSideBands ? d.channel == 1 + side : d.channel == 3 + side);
                if (!applies) continue;
                for (int s = 0; s < d.count; ++s) magnitude *= sectionMagnitude(d.sections[(size_t)s], w);
            }
            work[(size_t)(2 * k)] = (float)magnitude;
        }
        inverse.performRealOnlyInverseTransform(work.data());     // zero-phase impulse, centred on sample 0
        std::vector<float> fir((size_t)length);
        for (int n = 0; n < length; ++n)
            fir[(size_t)n] = (float)(work[(size_t)((n + length / 2) % length)] * window[(size_t)n]);
        auto& spectra = kernel->spectra[(size_t)side];
        spectra.assign((size_t)kernel->partitions * 2 * (partition + 1), 0.0f);
        for (int p = 0; p < kernel->partitions; ++p) {
            std::fill(block.begin(), block.end(), 0.0f);
            std::copy_n(fir.data() + p * partition, partition, block.data());
            forward.performRealOnlyForwardTransform(block.data(), true);
            std::copy_n(block.data(), 2 * (partition + 1), spectra.data() + (size_t)p * 2 * (partition + 1));
        }
    }
    return kernel;
}
void LinearPhaseEQ::prepare(double sampleRate) {
    rate = sampleRate;
    maximumPartitions = firLength(rate) / partition;
    for (int c = 0; c < 2; ++c) {
        history[(size_t)c].assign(2 * partition, 0.0f);
        output[(size_t)c].assign(partition, 0.0f);
        fading[(size_t)c].assign(partition, 0.0f);
        fdl[(size_t)c].assign((size_t)maximumPartitions * 2 * (partition + 1), 0.0f);
    }
    scratch.assign(4 * partition, 0.0f);
    mixed.assign(4 * partition, 0.0f);
    reset();
}
void LinearPhaseEQ::reset() noexcept {
    for (auto* channels : {&history, &output, &fading, &fdl}) for (auto& v : *channels) std::fill(v.begin(), v.end(), 0.0f);
    fill = fdlPosition = 0;
    crossfade = false;
}
void LinearPhaseEQ::offer(std::unique_ptr<LinearPhaseKernel> kernel) noexcept { delete incoming.exchange(kernel.release()); }
std::unique_ptr<LinearPhaseKernel> LinearPhaseEQ::takeRetired() noexcept { return std::unique_ptr<LinearPhaseKernel>(retired.exchange(nullptr)); }
void LinearPhaseEQ::convolve(const LinearPhaseKernel& k, std::array<std::vector<float>, 2>& out) noexcept {
    const auto bins = 2 * (partition + 1);
    const int parts = std::min(k.partitions, maximumPartitions);
    std::array<float*, 2> results{scratch.data(), mixed.data()};
    for (int side = 0; side < 2; ++side) {
        auto* acc = results[(size_t)side];
        std::fill(acc, acc + 4 * partition, 0.0f);
        const auto* h = k.spectra[(size_t)side].data();
        for (int part = 0; part < parts; ++part) {
            auto slot = fdlPosition - part;
            if (slot < 0) slot += maximumPartitions;
            const auto* l = fdl[0].data() + (size_t)slot * bins;
            const auto* r = fdl[1].data() + (size_t)slot * bins;
            const auto* y = h + (size_t)part * bins;
            for (int b = 0; b < bins; b += 2) {
                float xr, xi;
                if (k.midSide) {
                    const float sign = side == 0 ? 1.0f : -1.0f;
                    xr = .5f * (l[b] + sign * r[b]); xi = .5f * (l[b + 1] + sign * r[b + 1]);
                } else {
                    const auto* x = side == 0 ? l : r;
                    xr = x[b]; xi = x[b + 1];
                }
                acc[b] += xr * y[b] - xi * y[b + 1];
                acc[b + 1] += xr * y[b + 1] + xi * y[b];
            }
        }
        fft.performRealOnlyInverseTransform(acc);
    }
    for (int i = 0; i < partition; ++i) {
        const auto a = scratch[(size_t)(partition + i)], b = mixed[(size_t)(partition + i)];
        out[0][(size_t)i] = k.midSide ? a + b : a;
        out[1][(size_t)i] = k.midSide ? a - b : b;
    }
}
void LinearPhaseEQ::process(juce::AudioBuffer<float>& audio, int frames) noexcept {
    for (int i = 0; i < frames; ++i) {
        for (int c = 0; c < 2; ++c) {
            history[(size_t)c][(size_t)(partition + fill)] = audio.getSample(c, i);
            float y = output[(size_t)c][(size_t)fill];
            if (crossfade) {
                const float t = (float)fill / partition;
                y = fading[(size_t)c][(size_t)fill] * (1 - t) + y * t;
            }
            audio.setSample(c, i, current ? y : 0.0f);
        }
        if (++fill < partition) continue;
        fill = 0;
        crossfade = false;
        const auto bins = 2 * (partition + 1);
        for (int c = 0; c < 2; ++c) {
            auto& h = history[(size_t)c];
            std::copy(h.begin(), h.end(), scratch.begin());
            std::fill(scratch.begin() + 2 * partition, scratch.end(), 0.0f);
            fft.performRealOnlyForwardTransform(scratch.data(), true);
            std::copy_n(scratch.data(), bins, fdl[(size_t)c].data() + (size_t)fdlPosition * bins);
            std::copy_n(h.data() + partition, partition, h.data());
        }
        if (auto* next = incoming.exchange(nullptr)) {
            if (current) {
                convolve(*current, fading);
                crossfade = true;
            }
            delete retired.exchange(current.release());
            current.reset(next);
        }
        if (current) convolve(*current, output);
        if (++fdlPosition == maximumPartitions) fdlPosition = 0;
    }
}

var equaliserResponse(const AnalysisValues& values, double rate) {
#if JUCE_MODULE_AVAILABLE_juce_events
    const juce::MessageManager::ScopedTaskObservation task("analysis.eq_response");
#endif
    bool soloing = false;
    for (int b = 0; b < eqBands; ++b)
        soloing = soloing || (values[(size_t)(b*eqBandParameters+eqEnabled)] >= .5f
                             && values[(size_t)(b*eqBandParameters+eqSolo)] >= .5f);
    std::array<BandDesign, eqBands> bands;
    for (int b = 0; b < eqBands; ++b) bands[(size_t)b] = designBand(values.data()+b*eqBandParameters, rate, soloing);
    Array<var> frequencies, left, right, mid, side, nodes;
    for (int b = 0; b < eqBands; ++b) {
        const auto* p = values.data()+b*eqBandParameters;
        nodes.add(fields({{"enabled", p[eqEnabled]}, {"frequency", std::min((double)p[eqFrequency], rate*.49)},
            {"gain", p[eqGain]}, {"q", p[eqQ]}, {"solo", p[eqSolo]}, {"channel", p[eqChannel]}}));
    }
    using Complex = std::complex<double>;
    for (int point = 0; point < 256; ++point) {
        const auto frequency = 20*std::pow(std::min(24000.0, rate*.49)/20, point/255.0);
        const auto z = std::polar(1.0, -MathConstants<double>::twoPi*frequency/rate);
        std::array<Complex, 4> matrix{1, 0, 0, 1};
        for (const auto& band : bands) if (band.enabled) {
            Complex h = 1;
            for (int section = 0; section < band.count; ++section) {
                const auto& c = band.sections[(size_t)section];
                h *= (c[0]+c[1]*z+c[2]*z*z)/(c[3]+c[4]*z+c[5]*z*z);
            }
            std::array<Complex, 4> next{h, 0, 0, h};
            if (band.channel == 3) next = {h, 0, 0, 1};
            if (band.channel == 4) next = {1, 0, 0, h};
            if (band.channel == 1 || band.channel == 2) {
                const auto cross = (band.channel == 1 ? h-1.0 : 1.0-h)*.5;
                next = {(h+1.0)*.5, cross, cross, (h+1.0)*.5};
            }
            matrix = {next[0]*matrix[0]+next[1]*matrix[2], next[0]*matrix[1]+next[1]*matrix[3],
                      next[2]*matrix[0]+next[3]*matrix[2], next[2]*matrix[1]+next[3]*matrix[3]};
        }
        const auto db = [](Complex value) { return 20*std::log10(std::max(1.e-30, std::abs(value))); };
        frequencies.add(frequency); left.add(db(matrix[0])); right.add(db(matrix[3]));
        mid.add(db((matrix[0]+matrix[1]+matrix[2]+matrix[3])*.5));
        side.add(db((matrix[0]-matrix[1]-matrix[2]+matrix[3])*.5));
    }
    return fields({{"frequenciesHz", frequencies}, {"leftDb", left}, {"rightDb", right}, {"midDb", mid}, {"sideDb", side}, {"bands", nodes}});
}
void EqualiserDSP::process(AudioBuffer<float>& audio, int frames, const AnalysisValues& settings) noexcept {
    bool soloing = false;
    for (int b = 0; b < eqBands; ++b)
        soloing = soloing || (settings[(size_t)(b*eqBandParameters+eqEnabled)] >= .5f
                             && settings[(size_t)(b*eqBandParameters+eqSolo)] >= .5f);
    for (int b = 0; b < eqBands; ++b) {
        auto& band = bands[(size_t)b];
        const auto* values = settings.data() + b * eqBandParameters;
        if (!configured || previousSolo != soloing || !std::equal(band.previous.begin(), band.previous.end(), values)) {
            configure(band, values, soloing);
            std::copy_n(values, eqBandParameters, band.previous.begin());
        }
        if (!band.enabled) continue;
        auto* left = audio.getWritePointer(0);
        auto* right = audio.getWritePointer(1);
        for (int i = 0; i < frames; ++i) {
            double l = left[i], r = right[i];
            const bool midSide = band.channel == 1 || band.channel == 2;
            if (midSide) { const auto mid = (l+r)*.5; r = (l-r)*.5; l = mid; }
            for (int section = 0; section < band.count; ++section) {
                auto& filters = band.sections[(size_t)section];
                if (band.channel != 2 && band.channel != 4) l = filters[0].processSample(l);
                if (band.channel != 1 && band.channel != 3) r = filters[1].processSample(r);
            }
            left[i] = (float)(midSide ? l+r : l);
            right[i] = (float)(midSide ? l-r : r);
        }
    }
    configured = true; previousSolo = soloing;
}

struct AnalysisPipeline::Impl {
    static_assert(std::atomic<unsigned>::is_always_lock_free && std::atomic<uint64_t>::is_always_lock_free);
    explicit Impl(bool loudness) : measureLoudness(loudness), packets(loudness ? 4096 : 0) {
        for (auto& filter : shelf) initialiseFilter(filter);
        for (auto& filter : highpass) initialiseFilter(filter);
        resetSpectrum();
    }
    struct Frame { std::array<float, 4> samples; unsigned generation; };
    struct Packet { double energy; float peak; unsigned generation; bool integrating; double ll, rr, lr; };
    const bool measureLoudness;
    double rate = 48000;
    std::atomic<bool> fftEnabled{false}, running{true};
    std::atomic<unsigned> resetGeneration{1}, spectrumGeneration{1};
    std::atomic<uint64_t> droppedSamples{0}, droppedPackets{0};
    unsigned audioGeneration = 0;
    bool subscribed = false;
    AnalysisSettings settings;
    juce::AbstractFifo sampleQueue{32768}, packetQueue{4096};
    std::vector<Frame> samples;
    std::vector<Packet> packets;
    std::array<juce::dsp::IIR::Filter<double>, 2> shelf, highpass;
    MeterTruePeakDetector detector;
    int packetFrames = 480, packetCount = 0;
    double packetEnergy = 0, packetLL = 0, packetRR = 0, packetLR = 0;
    float packetPeak = 0;
    std::array<std::array<double, 3>, 30> recentRaw{};
    bool packetRunning = true;
    std::array<double, 300> recent{};
    size_t recentAt = 0;
    uint64_t packetNumber = 0;
    uint64_t consecutiveIntegrating = 0;
    std::vector<double> integratedEnergies, shortEnergies;
    double integratedSum = 0, shortSum = 0;
    LoudnessReading reading;
    std::vector<std::array<double, 4>> history;
    std::array<std::unique_ptr<juce::dsp::FFT>, 5> ffts;
    int fftSamples = 4096, spectrumAt = 0, spectrumCount = 0, hopCount = 0;
    std::array<std::vector<float>, 4> sampleHistory, averagePower, heldPeak, averageDb, heldDb;
    std::array<double, 4> peakFrequency{}, peakDb{-120, -120, -120, -120};
    std::vector<float> window, transform;
    bool learning = false;
    std::vector<double> learnPower;
    uint64_t learnTransforms = 0;
    double windowSum = 0, messageMicros = 0, messageMaximumMicros = 0;
    uint64_t fftFrames = 0, drains = 0;

    void resetAudio() noexcept {
        for (auto& filter : shelf) filter.reset();
        for (auto& filter : highpass) filter.reset();
        detector.reset(); packetCount = 0; packetEnergy = packetLL = packetRR = packetLR = 0; packetPeak = 0; packetRunning = true;
    }
    void resetMessage() {
        recent = {}; recentRaw = {}; recentAt = 0; packetNumber = consecutiveIntegrating = 0; integratedSum = shortSum = 0;
        integratedEnergies.clear(); shortEnergies.clear(); history.clear(); reading = {};
    }
    void resetSpectrum() {
        fftSamples = 1 << (10 + settings.sizeIndex);
        spectrumAt = spectrumCount = hopCount = 0;
        if (!subscribed && !ffts[(size_t)settings.sizeIndex]) return;
        if (!ffts[(size_t)settings.sizeIndex]) ffts[(size_t)settings.sizeIndex] = std::make_unique<juce::dsp::FFT>(10+settings.sizeIndex);
        window.resize((size_t)fftSamples); transform.resize((size_t)fftSamples*2);
        windowSum = 0;
        for (int i = 0; i < fftSamples; ++i) {
            window[(size_t)i] = (float)(.5-.5*std::cos(MathConstants<double>::twoPi*i/fftSamples));
            windowSum += window[(size_t)i];
        }
        for (size_t c = 0; c < 4; ++c) {
            sampleHistory[c].assign((size_t)fftSamples, 0);
            averagePower[c].assign((size_t)fftSamples/2+1, 0);
            heldPeak[c].assign((size_t)fftSamples/2+1, 0);
            averageDb[c].assign((size_t)fftSamples/2+1, -120);
            heldDb[c].assign((size_t)fftSamples/2+1, -120);
        }
        peakFrequency = {}; peakDb.fill(-120);
    }
    void updateGates() {
        if (!integratedEnergies.empty()) {
            const auto threshold = integratedSum / integratedEnergies.size() * .1;
            double sum = 0; size_t count = 0;
            for (const auto energy : integratedEnergies) if (energy >= threshold) { sum += energy; ++count; }
            reading.integrated = count ? loudnessLevel(sum/count) : -120;
        }
        if (!shortEnergies.empty()) {
            const auto threshold = shortSum / shortEnergies.size() * .01;
            const auto first = std::lower_bound(shortEnergies.begin(), shortEnergies.end(), threshold);
            const auto count = shortEnergies.end()-first;
            const auto percentile = [&](double fraction) {
                return loudnessLevel(first[(ptrdiff_t)std::llround((count-1)*fraction)]);
            };
            if (count > 0) reading.range = percentile(.95)-percentile(.1);
        }
    }
    void consume(const Packet& packet) {
        if (packet.generation != resetGeneration.load(std::memory_order_acquire)) return;
        recent[recentAt] = packet.energy;
        recentRaw[recentAt%recentRaw.size()] = {packet.ll, packet.rr, packet.lr};
        recentAt = (recentAt+1)%recent.size();
        {
            double ll = 0, rr = 0, lr = 0;
            for (const auto& row : recentRaw) { ll += row[0]; rr += row[1]; lr += row[2]; }
            const auto frames = (double)packetFrames*recentRaw.size();
            const auto rms = [&](double sum) { return sum > 0 ? 10*std::log10(sum/frames*2) : -120.0; };
            reading.rmsLeft = std::max(-120.0, rms(ll)); reading.rmsRight = std::max(-120.0, rms(rr));
            reading.correlation = ll > 1.e-12 && rr > 1.e-12 ? jlimit(-1.0, 1.0, lr/std::sqrt(ll*rr)) : 0.0;
        }
        ++packetNumber;
        consecutiveIntegrating = packet.integrating ? consecutiveIntegrating+1 : 0;
        double momentary = 0, shortTerm = 0;
        for (size_t i = 0; i < recent.size(); ++i) {
            const auto energy = recent[(recentAt+recent.size()-1-i)%recent.size()];
            shortTerm += energy;
            if (i < 40) momentary += energy;
        }
        momentary /= 40; shortTerm /= 300;
        reading.seconds = packetNumber * packetFrames / rate;
        reading.momentary = loudnessLevel(momentary); reading.shortTerm = loudnessLevel(shortTerm);
        reading.maximumMomentary = std::max(reading.maximumMomentary, reading.momentary);
        reading.maximumShortTerm = std::max(reading.maximumShortTerm, reading.shortTerm);
        reading.truePeak = std::max(reading.truePeak, peakLevel(packet.peak));
        if (consecutiveIntegrating >= 40 && consecutiveIntegrating % 10 == 0 && reading.momentary >= -70) {
            integratedEnergies.push_back(momentary); integratedSum += momentary;
        }
        if (consecutiveIntegrating >= 300 && consecutiveIntegrating % 10 == 0 && reading.shortTerm >= -70) {
            shortEnergies.insert(std::lower_bound(shortEnergies.begin(), shortEnergies.end(), shortTerm), shortTerm);
            shortSum += shortTerm;
        }
        if (packetNumber % 10) return;
        updateGates();
        if (history.size() == 600) history.erase(history.begin());
        history.push_back({reading.seconds, reading.momentary, reading.shortTerm, reading.integrated});
    }
    void calculateSpectrum() {
#if JUCE_MODULE_AVAILABLE_juce_events
        const juce::MessageManager::ScopedTaskObservation task("analysis.fft");
#endif
        const auto smoothing = std::exp(-(fftSamples*.25)/(rate*settings.averagingMs*.001));
        for (size_t c = 0; c < 4; ++c) {
            if ((settings.source == 0 && c >= 2) || (settings.source == 1 && c < 2 && !learning)) continue;
            std::fill(transform.begin(), transform.end(), 0.0f);
            for (int i = 0; i < fftSamples; ++i)
                transform[(size_t)i] = sampleHistory[c][(size_t)((spectrumAt+i)%fftSamples)] * window[(size_t)i];
            ffts[(size_t)settings.sizeIndex]->performFrequencyOnlyForwardTransform(transform.data());
            const auto end = transform.begin()+fftSamples/2+1;
            const auto peak = (int)std::distance(transform.begin(), std::max_element(transform.begin(), end));
            double delta = 0;
            if (peak > 0 && peak < fftSamples/2) {
                const auto a = std::log(std::max(1.e-30f, transform[(size_t)peak-1]));
                const auto b = std::log(std::max(1.e-30f, transform[(size_t)peak]));
                const auto d = std::log(std::max(1.e-30f, transform[(size_t)peak+1]));
                const auto denominator = a-2*b+d;
                if (std::abs(denominator) > 1.e-12) delta = jlimit(-.5, .5, .5*(a-d)/denominator);
            }
            const auto correction = std::abs(delta) < 1.e-8 ? 1.0
                : std::sin(MathConstants<double>::pi*delta)/(MathConstants<double>::pi*delta*(1-delta*delta));
            peakFrequency[c] = (peak+delta)*rate/fftSamples;
            peakDb[c] = peakLevel(transform[(size_t)peak]*(peak == 0 || peak == fftSamples/2 ? 1 : 2)/windowSum/correction);
            if (learning && c < 2) {
                if (learnPower.size() != averagePower[c].size()) { learnPower.assign(averagePower[c].size(), 0.0); learnTransforms = 0; }
                double total = 0;
                for (size_t bin = 0; bin < learnPower.size(); ++bin) total += (double)transform[bin]*transform[bin];
                if (total > 1.e-12) {   // silence (stopped transport) would only dilute the average
                    for (size_t bin = 0; bin < learnPower.size(); ++bin) {
                        const double amplitude = transform[bin]*(bin == 0 || bin == (size_t)fftSamples/2 ? 1 : 2)/windowSum;
                        learnPower[bin] += amplitude*amplitude;
                    }
                    ++learnTransforms;
                }
            }
            for (size_t bin = 0; bin < averagePower[c].size(); ++bin) {
                const auto amplitude = transform[bin]*(bin == 0 || bin == (size_t)fftSamples/2 ? 1 : 2)/windowSum;
                averagePower[c][bin] = (float)(smoothing*averagePower[c][bin]+(1-smoothing)*amplitude*amplitude);
                heldPeak[c][bin] = settings.peakHold ? std::max(heldPeak[c][bin], (float)amplitude) : (float)amplitude;
                const auto frequency = std::max(20.0, bin*rate/fftSamples);
                const auto slope = settings.slope*std::log2(frequency/1000);
                averageDb[c][bin] = (float)(peakLevel(std::sqrt(averagePower[c][bin]))+slope);
                heldDb[c][bin] = (float)(peakLevel(heldPeak[c][bin])+slope);
            }
        }
        ++fftFrames;
    }
    void consume(const Frame& frame) {
        if (!fftEnabled.load(std::memory_order_relaxed)
            || frame.generation != spectrumGeneration.load(std::memory_order_acquire)) return;
        for (int pair = 0; pair < 2; ++pair) {
            const auto l = frame.samples[(size_t)(pair*2)], r = frame.samples[(size_t)(pair*2+1)];
            sampleHistory[(size_t)(pair*2)][(size_t)spectrumAt] = settings.midSide ? (l+r)*.5f : l;
            sampleHistory[(size_t)(pair*2+1)][(size_t)spectrumAt] = settings.midSide ? (l-r)*.5f : r;
        }
        spectrumAt = (spectrumAt+1)%fftSamples;
        ++spectrumCount; ++hopCount;
        if (spectrumCount >= fftSamples && hopCount >= fftSamples/4) { calculateSpectrum(); hopCount = 0; }
    }
};
AnalysisPipeline::AnalysisPipeline(bool measureLoudness) : impl(std::make_unique<Impl>(measureLoudness)) {}
AnalysisPipeline::~AnalysisPipeline() = default;
void AnalysisPipeline::prepare(double sampleRate) {
    auto& p = *impl;
    p.rate = sampleRate; p.packetFrames = std::max(1, (int)std::lround(sampleRate*.01));
    const auto k = std::tan(MathConstants<double>::pi*1681.974450955533/sampleRate);
    const auto vh = std::pow(10.0, 3.999843853973347/20), vb = std::pow(vh, .4996667741545416);
    const auto q = .7071752369554196, denominator = 1+k/q+k*k;
    const Coefficients shelf{(vh+vb*k/q+k*k)/denominator, 2*(k*k-vh)/denominator,
        (vh-vb*k/q+k*k)/denominator, 1, 2*(k*k-1)/denominator, (1-k/q+k*k)/denominator};
    const auto h = std::tan(MathConstants<double>::pi*38.13547087602444/sampleRate);
    const auto highQ = .5003270373238773, highDenominator = 1+h/highQ+h*h;
    const Coefficients highpass{1, -2, 1, 1, 2*(h*h-1)/highDenominator, (1-h/highQ+h*h)/highDenominator};
    for (int c = 0; c < 2; ++c) { assign(p.shelf[(size_t)c], shelf); assign(p.highpass[(size_t)c], highpass); }
    requestReset();
}
void AnalysisPipeline::requestReset() {
    impl->resetGeneration.fetch_add(1, std::memory_order_release);
    impl->spectrumGeneration.fetch_add(1, std::memory_order_release);
    impl->resetMessage(); impl->resetSpectrum();
}
void AnalysisPipeline::configure(const AnalysisSettings& settings) {
    auto& p = *impl;
    if (p.settings == settings) return;
    const bool reset = p.settings.sizeIndex != settings.sizeIndex || p.settings.midSide != settings.midSide
        || p.settings.source != settings.source;
    p.settings = settings;
    if (reset) { p.spectrumGeneration.fetch_add(1, std::memory_order_release); p.resetSpectrum(); }
    setSpectrumActive(p.subscribed);
}
void AnalysisPipeline::setSpectrumActive(bool active) {
    auto& p = *impl;
    p.subscribed = active;
    const bool enabled = active && !p.settings.frozen;
    if (enabled && !p.fftEnabled.load(std::memory_order_relaxed)) {
        if (p.samples.empty()) p.samples.resize(32768);
        if (!p.ffts[(size_t)p.settings.sizeIndex] || p.window.size() != (size_t)p.fftSamples) p.resetSpectrum();
        p.spectrumGeneration.fetch_add(1, std::memory_order_release);
        p.spectrumAt = p.spectrumCount = p.hopCount = 0;
    }
    p.fftEnabled.store(enabled, std::memory_order_release);
}
void AnalysisPipeline::setRunning(bool running) noexcept { impl->running.store(running, std::memory_order_relaxed); }
void AnalysisPipeline::process(const float* beforeLeft, const float* beforeRight, const float* afterLeft,
                               const float* afterRight, int frames) noexcept {
    auto& p = *impl;
    const auto generation = p.resetGeneration.load(std::memory_order_acquire);
    if (generation != p.audioGeneration) { p.audioGeneration = generation; p.resetAudio(); }
    if (p.fftEnabled.load(std::memory_order_acquire)) {
        const auto count = std::min(frames, p.sampleQueue.getFreeSpace());
        int offset = 0;
        const auto fftGeneration = p.spectrumGeneration.load(std::memory_order_acquire);
        p.sampleQueue.write(count).forEach([&](int index) {
            p.samples[(size_t)index] = {{{beforeLeft[offset], beforeRight[offset], afterLeft[offset], afterRight[offset]}}, fftGeneration};
            ++offset;
        });
        p.droppedSamples.fetch_add((uint64_t)(frames-count), std::memory_order_relaxed);
    }
    if (!p.measureLoudness) return;
    const bool integrating = p.running.load(std::memory_order_relaxed);
    for (int i = 0; i < frames; ++i) {
        p.packetRunning = p.packetRunning && integrating;
        const std::array<float, 2> value{afterLeft[i], afterRight[i]};
        p.packetLL += (double)value[0]*value[0]; p.packetRR += (double)value[1]*value[1]; p.packetLR += (double)value[0]*value[1];
        for (size_t c = 0; c < 2; ++c) {
            const auto weighted = p.highpass[c].processSample(p.shelf[c].processSample(value[c]));
            p.packetEnergy += weighted*weighted;
            p.packetPeak = std::max(p.packetPeak, p.detector.process((int)c, value[c]));
        }
        if (++p.packetCount == p.packetFrames) {
            if (p.packetQueue.getFreeSpace()) p.packetQueue.write(1).forEach([&](int index) {
                p.packets[(size_t)index] = {p.packetEnergy/p.packetFrames, p.packetPeak, generation, p.packetRunning, p.packetLL, p.packetRR, p.packetLR};
            });
            else p.droppedPackets.fetch_add(1, std::memory_order_relaxed);
            p.packetCount = 0; p.packetEnergy = p.packetLL = p.packetRR = p.packetLR = 0; p.packetPeak = 0; p.packetRunning = true;
        }
    }
}
void AnalysisPipeline::drain() {
#if JUCE_MODULE_AVAILABLE_juce_events
    const juce::MessageManager::ScopedTaskObservation task("analysis.drain");
#endif
    auto& p = *impl;
    const auto started = Time::getHighResolutionTicks();
    p.packetQueue.read(p.packetQueue.getNumReady()).forEach([&](int index) { p.consume(p.packets[(size_t)index]); });
    p.sampleQueue.read(p.sampleQueue.getNumReady()).forEach([&](int index) { p.consume(p.samples[(size_t)index]); });
    const auto micros = (Time::getHighResolutionTicks()-started)*1.e6/Time::getHighResolutionTicksPerSecond();
    p.messageMicros += micros; p.messageMaximumMicros = std::max(p.messageMaximumMicros, micros); ++p.drains;
}
const LoudnessReading& AnalysisPipeline::loudness() const { return impl->reading; }
void AnalysisPipeline::setLearning(bool enabled) {
    auto& p = *impl;
    if (enabled && !p.learning) { p.learnPower.clear(); p.learnTransforms = 0; }
    p.learning = enabled;
}
bool AnalysisPipeline::learning() const { return impl->learning; }
LearnedSpectrum AnalysisPipeline::learned() const {
    const auto& p = *impl;
    LearnedSpectrum result;
    result.sampleRate = p.rate;
    result.fftSize = p.learnPower.empty() ? 0 : ((int)p.learnPower.size() - 1) * 2;
    // Two input channels per hop; hops are a quarter of the FFT.
    result.seconds = result.fftSize > 0 ? p.learnTransforms / 2.0 * result.fftSize * .25 / p.rate : 0.0;
    result.power = p.learnPower;
    if (p.learnTransforms > 0) for (auto& value : result.power) value /= (double)p.learnTransforms;
    return result;
}
var AnalysisPipeline::statistics() const {
    const auto& p = *impl;
    const auto& value = p.reading;
    auto result = fields({{"sampleRate", p.rate}, {"latencySamples", 0}, {"fftFrames", (int64)p.fftFrames},
        {"spectrumActive", p.fftEnabled.load()}, {"frozen", p.settings.frozen},
        {"droppedSamples", (int64)p.droppedSamples.load()}, {"droppedPackets", (int64)p.droppedPackets.load()},
        {"messageThreadMeanMicros", p.drains ? p.messageMicros/p.drains : 0},
        {"messageThreadMaximumMicros", p.messageMaximumMicros}});
    if (p.measureLoudness) {
        Array<var> history;
        for (const auto& row : p.history) history.add(Array<var>{row[0], row[1], row[2], row[3]});
        result.getDynamicObject()->setProperty("loudness", fields({{"seconds", value.seconds}, {"momentary", value.momentary},
            {"shortTerm", value.shortTerm}, {"integrated", value.integrated}, {"lra", value.range},
            {"truePeakDbTP", value.truePeak}, {"maximumMomentary", value.maximumMomentary},
            {"maximumShortTerm", value.maximumShortTerm}, {"history", history},
            {"correlation", std::round(value.correlation*1000)/1000}, {"rmsDb", Array<var>{std::round(value.rmsLeft*10)/10, std::round(value.rmsRight*10)/10}}}));
    }
    if (p.subscribed) {
        Array<var> channels;
        const StringArray stereo{"输入左", "输入右", "输出左", "输出右"}, midSide{"输入 Mid", "输入 Side", "输出 Mid", "输出 Side"};
        for (size_t c = 0; c < 4; ++c) {
            if ((p.settings.source == 0 && c >= 2) || (p.settings.source == 1 && c < 2)) continue;
            channels.add(fields({{"name", (p.settings.midSide ? midSide : stereo)[(int)c]},
                {"averageDb", array(p.averageDb[c])}, {"peakHoldDb", array(p.heldDb[c])},
                {"peakFrequencyHz", p.peakFrequency[c]}, {"peakLevelDbFS", p.peakDb[c]}}));
        }
        result.getDynamicObject()->setProperty("spectrum", fields({{"fftSize", p.fftSamples},
            {"binWidthHz", p.rate/p.fftSamples}, {"slopeDbPerOctave", p.settings.slope},
            {"channelMode", p.settings.midSide ? "mid_side" : "stereo"}, {"channels", channels}}));
    }
    return result;
}
}
