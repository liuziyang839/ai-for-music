#include "Commands.h"
#include "BuiltinAnalysis.h"
#include "MonitorSection.h"
#include <cmath>
#include <numeric>

// Match EQ for the spectral equaliser (afm_spectral_eq). The equaliser learns the long-term average spectrum of
// its input while the music plays; eq.match_apply compares it with a reference (the monitor section's reference
// track, or a file), keeps only the tonal difference (the overall level difference is removed) and fits it to the
// eight bands: a low shelf, six bells and a high shelf. The fitted bands are ordinary parameters, so the result
// can be undone in one step and edited by hand.

namespace afm {
using namespace juce;
using namespace builtin;

namespace {
constexpr double gridLow = 25, gridHigh = 18000;
constexpr int gridPerOctave = 12;
constexpr double maximumCorrectionDb = 12;

std::vector<double> logGrid() {
    std::vector<double> grid;
    for (double f = gridLow; f <= gridHigh; f *= std::pow(2.0, 1.0 / gridPerOctave)) grid.push_back(f);
    return grid;
}

// Power per FFT bin -> dB on the log grid, averaged over a third of an octave around each point.
std::vector<double> toGrid(const std::vector<double>& power, double binHz, const std::vector<double>& grid) {
    std::vector<double> result(grid.size(), -150.0);
    if (power.empty() || binHz <= 0) return result;
    for (size_t i = 0; i < grid.size(); ++i) {
        const auto low = grid[i] * std::pow(2.0, -1.0 / 6), high = grid[i] * std::pow(2.0, 1.0 / 6);
        const auto first = std::max<size_t>(1, (size_t)std::ceil(low / binHz));
        const auto last = std::min(power.size() - 1, (size_t)std::floor(high / binHz));
        double sum = 0; size_t count = 0;
        if (first > last) {   // narrower than a bin: interpolate the two neighbours
            const auto position = grid[i] / binHz;
            const auto below = std::min(power.size() - 2, (size_t)std::floor(position));
            const auto t = position - below;
            sum = power[below] * (1 - t) + power[below + 1] * t; count = 1;
        } else for (auto b = first; b <= last; ++b) { sum += power[b]; ++count; }
        result[i] = sum > 1.e-20 ? 10 * std::log10(sum / count) : -150.0;
    }
    return result;
}

// Welch average of a stereo buffer: 8192-point Hann, half overlap, both channels.
std::vector<double> averageSpectrum(const AudioBuffer<float>& audio, int order, int& fftSize) {
    fftSize = 1 << order;
    dsp::FFT fft(order);
    std::vector<float> window((size_t)fftSize), work((size_t)fftSize * 2);
    double windowSum = 0;
    for (int n = 0; n < fftSize; ++n) { window[(size_t)n] = (float)(.5 - .5 * std::cos(MathConstants<double>::twoPi * n / fftSize)); windowSum += window[(size_t)n]; }
    std::vector<double> power((size_t)fftSize / 2 + 1, 0.0);
    int64 frames = 0;
    for (int start = 0; start + fftSize <= audio.getNumSamples(); start += fftSize / 2) {
        for (int c = 0; c < std::min(2, audio.getNumChannels()); ++c) {
            const auto* in = audio.getReadPointer(c, start);
            double energy = 0;
            for (int n = 0; n < fftSize; ++n) { work[(size_t)n] = in[n] * window[(size_t)n]; energy += (double)in[n] * in[n]; }
            if (energy < 1.e-10) continue;   // digital silence (intro, gaps) says nothing about the tone
            std::fill(work.begin() + fftSize, work.end(), 0.0f);
            fft.performFrequencyOnlyForwardTransform(work.data());
            for (size_t b = 0; b < power.size(); ++b) {
                const double amplitude = work[b] * (b == 0 || b == power.size() - 1 ? 1 : 2) / windowSum;
                power[b] += amplitude * amplitude;
            }
            ++frames;
        }
    }
    require(frames > 0, "The reference has no audible audio to measure");
    for (auto& value : power) value /= (double)frames;
    return power;
}

struct BandPlan { int type; double frequency, q; };   // type: 0 bell, 1 low shelf, 2 high shelf
const std::array<BandPlan, eqBands> plan{{{1, 90, .7}, {0, 160, 1}, {0, 315, 1}, {0, 630, 1},
                                          {0, 1250, 1}, {0, 2500, 1}, {0, 5000, 1}, {2, 9000, .7}}};

// dB response of one planned band at the given gain, on the grid, through the equaliser's own band design.
std::vector<double> bandResponse(int band, double gain, double rate, const std::vector<double>& grid) {
    AnalysisValues values = analysisDefaultValues(AnalysisKind::equaliser);
    const auto at = band * eqBandParameters;
    values[(size_t)(at + eqEnabled)] = 1; values[(size_t)(at + eqType)] = (float)plan[(size_t)band].type;
    values[(size_t)(at + eqFrequency)] = (float)plan[(size_t)band].frequency;
    values[(size_t)(at + eqGain)] = (float)gain; values[(size_t)(at + eqQ)] = (float)plan[(size_t)band].q;
    const auto response = equaliserResponse(values, rate);
    const auto* frequencies = response["frequenciesHz"].getArray();
    const auto* levels = response["leftDb"].getArray();
    std::vector<double> result(grid.size(), 0.0);
    if (!frequencies || !levels || frequencies->isEmpty()) return result;
    size_t j = 0;
    for (size_t i = 0; i < grid.size(); ++i) {
        while (j + 1 < (size_t)frequencies->size() && (double)(*frequencies)[(int)j + 1] < grid[i]) ++j;
        if (j + 1 >= (size_t)frequencies->size()) { result[i] = (double)(*levels)[(int)j]; continue; }
        const double f0 = (*frequencies)[(int)j], f1 = (*frequencies)[(int)j + 1];
        const double t = f1 > f0 ? jlimit(0.0, 1.0, std::log(grid[i] / f0) / std::log(f1 / f0)) : 0.0;
        result[i] = (double)(*levels)[(int)j] * (1 - t) + (double)(*levels)[(int)j + 1] * t;
    }
    return result;
}

// Least squares on the dB curves, with a little ridge so bands that share a region don't fight.
std::array<double, eqBands> fitBands(const std::vector<double>& target, const std::vector<double>& weight, double rate,
                                     const std::vector<double>& grid) {
    std::array<std::vector<double>, eqBands> basis;
    for (int b = 0; b < eqBands; ++b) {
        basis[(size_t)b] = bandResponse(b, 6, rate, grid);
        for (auto& v : basis[(size_t)b]) v /= 6;
    }
    std::array<double, eqBands> gains{};
    auto solve = [&](const std::vector<double>& residual) {
        constexpr int n = eqBands;
        double a[n][n + 1]{};
        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < n; ++j) {
                double sum = 0;
                for (size_t k = 0; k < grid.size(); ++k) sum += weight[k] * basis[(size_t)i][k] * basis[(size_t)j][k];
                a[i][j] = sum + (i == j ? .02 * grid.size() : 0);
            }
            double sum = 0;
            for (size_t k = 0; k < grid.size(); ++k) sum += weight[k] * basis[(size_t)i][k] * residual[k];
            a[i][n] = sum;
        }
        for (int col = 0; col < n; ++col) {   // Gauss-Jordan with partial pivoting
            int pivot = col;
            for (int r = col + 1; r < n; ++r) if (std::abs(a[r][col]) > std::abs(a[pivot][col])) pivot = r;
            for (int c = 0; c <= n; ++c) std::swap(a[col][c], a[pivot][c]);
            if (std::abs(a[col][col]) < 1.e-12) continue;
            for (int r = 0; r < n; ++r) {
                if (r == col) continue;
                const auto factor = a[r][col] / a[col][col];
                for (int c = col; c <= n; ++c) a[r][c] -= factor * a[col][c];
            }
        }
        std::array<double, eqBands> step{};
        for (int i = 0; i < n; ++i) step[(size_t)i] = std::abs(a[i][i]) < 1.e-12 ? 0 : a[i][n] / a[i][i];
        return step;
    };
    auto residual = target;
    for (int pass = 0; pass < 3; ++pass) {   // refine against the real (non-linear) band shapes
        const auto step = solve(residual);
        for (int b = 0; b < eqBands; ++b) gains[(size_t)b] = jlimit(-maximumCorrectionDb, maximumCorrectionDb, gains[(size_t)b] + step[(size_t)b]);
        std::vector<double> fitted(grid.size(), 0.0);
        for (int b = 0; b < eqBands; ++b) {
            const auto shape = bandResponse(b, gains[(size_t)b], rate, grid);
            for (size_t k = 0; k < grid.size(); ++k) fitted[k] += shape[k];
        }
        for (size_t k = 0; k < grid.size(); ++k) residual[k] = target[k] - fitted[k];
    }
    return gains;
}
}

var Session::executeMatchEq(const String& method, const var& p) {
    auto* device = plugin(stringField(p, "instanceId"));
    require(device->getPluginType() == "afm_spectral_eq", "Choose the spectral equaliser (afm_spectral_eq)");
    auto status = [&] {
        const auto learnt = builtinEqLearned(*device);
        String reference;
        withMonitorReference(engine, [&](const AudioBuffer<float>&, double, const String& name) { reference = name; });
        return object({{"instanceId", device->itemID.toString()}, {"learning", builtinEqLearning(*device)},
            {"learnedSeconds", std::round(learnt.seconds * 10) / 10}, {"monitorReference", reference.isEmpty() ? var() : var(reference)}});
    };
    if (method == "eq.match_status") return status();
    if (method == "eq.match_learn") {
        setBuiltinEqLearning(*device, boolField(p, "enabled"));
        return status();
    }
    require(method == "eq.match_apply", "Unknown match EQ command");
    const auto amount = p.hasProperty("amount") ? numberField(p, "amount", 0, 100) / 100.0 : .75;
    const auto learnt = builtinEqLearned(*device);
    require(learnt.seconds >= 3, "Let the equaliser learn at least 3 seconds of this track first (eq.match_learn, then play)");
    const auto grid = logGrid();
    const auto mix = toGrid(learnt.power, learnt.sampleRate / learnt.fftSize, grid);
    std::vector<double> reference;
    String referenceName;
    auto measure = [&](const AudioBuffer<float>& audio, double rate, const String& name) {
        int size = 0;
        const auto power = averageSpectrum(audio, 13, size);
        reference = toGrid(power, rate / size, grid);
        referenceName = name;
    };
    if (p.hasProperty("referencePath")) {
        const auto path = stringField(p, "referencePath");
        require(File::isAbsolutePath(path), "referencePath must be an absolute audio file path");
        withReferenceFile(engine, File(path), measure);
    } else require(withMonitorReference(engine, measure), "Load a reference in the monitor section, or give referencePath");
    // Tonal difference only: remove the mean difference over the midrange, where both are well measured.
    const double nyquist = learnt.sampleRate * .5;
    std::vector<double> target(grid.size(), 0.0), weight(grid.size(), 0.0);
    double sum = 0; int count = 0;
    for (size_t i = 0; i < grid.size(); ++i) {
        const bool measured = mix[i] > -130 && reference[i] > -130 && grid[i] < nyquist * .95;
        target[i] = measured ? reference[i] - mix[i] : 0.0;
        weight[i] = measured ? 1.0 : 0.0;
        if (measured && grid[i] >= 150 && grid[i] <= 8000) { sum += target[i]; ++count; }
    }
    require(count > 0, "The learned spectrum and the reference share no measurable range");
    const auto offset = sum / count;
    for (size_t i = 0; i < grid.size(); ++i)
        target[i] = weight[i] > 0 ? jlimit(-maximumCorrectionDb, maximumCorrectionDb, (target[i] - offset) * amount) : 0.0;
    const auto gains = fitBands(target, weight, learnt.sampleRate, grid);
    // Write the bands through the normal parameter command so the whole match is one undo step.
    auto set = [&](int band, int field, double value) {
        const auto id = "b" + String(band + 1) + "." + StringArray{"enabled", "type", "frequency", "gain", "q", "slope", "channel", "solo"}[field];
        auto parameter = device->getAutomatableParameterByID(id);
        require(parameter != nullptr, "Equaliser parameter unavailable: " + id);
        execute("plugin.parameter_set", object({{"instanceId", device->itemID.toString()}, {"parameterId", id},
            {"normalized", parameter->valueRange.convertTo0to1((float)value)}}));
    };
    Array<var> bands, curve;
    std::vector<double> fitted(grid.size(), 0.0);
    for (int b = 0; b < eqBands; ++b) {
        const auto& planned = plan[(size_t)b];
        const auto gain = std::round(gains[(size_t)b] * 10) / 10;
        set(b, eqEnabled, std::abs(gain) >= .1 ? 1 : 0);
        set(b, eqType, planned.type); set(b, eqFrequency, planned.frequency); set(b, eqGain, gain);
        set(b, eqQ, planned.q); set(b, eqChannel, 0); set(b, eqSolo, 0);
        bands.add(object({{"band", b + 1}, {"type", planned.type == 1 ? "low_shelf" : planned.type == 2 ? "high_shelf" : "bell"},
            {"frequencyHz", planned.frequency}, {"gainDb", gain}, {"q", planned.q}}));
        const auto shape = bandResponse(b, gain, learnt.sampleRate, grid);
        for (size_t k = 0; k < grid.size(); ++k) fitted[k] += shape[k];
    }
    for (size_t i = 0; i < grid.size(); i += 2)
        curve.add(object({{"frequencyHz", std::round(grid[i])}, {"targetDb", std::round(target[i] * 10) / 10},
            {"fittedDb", std::round(fitted[i] * 10) / 10}, {"measured", weight[i] > 0}}));
    auto result = status();
    result.getDynamicObject()->setProperty("reference", referenceName);
    result.getDynamicObject()->setProperty("amount", std::round(amount * 100));
    result.getDynamicObject()->setProperty("levelOffsetDb", std::round(offset * 10) / 10);
    result.getDynamicObject()->setProperty("bands", bands);
    result.getDynamicObject()->setProperty("curve", curve);
    return result;
}
}
