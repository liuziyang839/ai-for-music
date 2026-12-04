#include "../src/MixAssistantDSP.h"
#include <cmath>
#include <iostream>
#include <random>

namespace {
using namespace afm::mix;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "FAIL: " << msg << "\n";
        std::exit(1);
    }
}

void checkFiniteBuffer(const juce::AudioBuffer<float>& buf, const char* label) {
    for (int c = 0; c < buf.getNumChannels(); ++c) {
        const float* p = buf.getReadPointer(c);
        for (int i = 0; i < buf.getNumSamples(); ++i) {
            if (!std::isfinite(p[i])) {
                std::cerr << "FAIL: non-finite sample in " << label << " ch=" << c << " i=" << i << "\n";
                std::exit(1);
            }
        }
    }
}

void checkFiniteVar(const juce::var& v, const juce::String& path = "root") {
    if (v.isDouble()) {
        if (!std::isfinite((double)v)) {
            std::cerr << "FAIL: non-finite JSON double at " << path << "\n";
            std::exit(1);
        }
    } else if (v.isArray()) {
        const auto* arr = v.getArray();
        for (int i = 0; i < arr->size(); ++i) checkFiniteVar((*arr)[i], path + "[" + juce::String(i) + "]");
    } else if (auto* obj = v.getDynamicObject()) {
        for (const auto& prop : obj->getProperties())
            checkFiniteVar(prop.value, path + "." + prop.name.toString());
    }
}

void testNumericalEdgeCases() {
    constexpr double sr = 48000.0;
    const int frames = (int)(sr * 2.0);

    // 1. Pure silence -> silent=true, 0 changes, all finite
    {
        juce::AudioBuffer<float> silent(2, frames);
        silent.clear();
        const auto m = measureAudio(silent, sr);
        check(m.silent, "silence must be marked silent");

        MixSolveRequest req;
        req.sampleRate = sr;
        TrackSolveInput tr;
        tr.trackId = "t1";
        tr.name = "Empty Vocal";
        tr.preFaderAudio = silent;
        req.tracks.push_back(tr);
        req.master.currentMasterAudio = silent;
        const auto out = solveMixPlan(req);
        check(out.changes.empty(), "silent project must emit zero mix changes");
        checkFiniteBuffer(out.afterMixAudio, "silent afterMixAudio");
        checkFiniteVar(serializeMixPlan(out));
    }

    // 2. Unit impulse
    {
        juce::AudioBuffer<float> imp(2, frames);
        imp.clear();
        imp.setSample(0, 1000, 0.9f);
        imp.setSample(1, 1000, -0.9f);
        const auto m = measureAudio(imp, sr);
        check(std::isfinite(m.truePeakDbTp) && m.truePeakDbTp > -2.0, "impulse true peak finite and near 0 dBTP");
    }

    // 3. -18 dBFS 997 Hz stereo sine -> BS.1770-4 integrated LUFS & 4x True Peak check
    {
        juce::AudioBuffer<float> sine(2, (int)(sr * 4.0));
        const float amp = std::pow(10.0f, -18.0f / 20.0f);
        for (int i = 0; i < sine.getNumSamples(); ++i) {
            const float s = amp * std::sin((float)(juce::MathConstants<double>::twoPi * 997.0 * i / sr));
            sine.setSample(0, i, s);
            sine.setSample(1, i, s);
        }
        const auto m = measureAudio(sine, sr, false);
        check(!m.silent, "sine not silent");
        // Stereo equal-amplitude 1kHz sine: K-weight at 997 Hz is ~ +0.05 dB, 2ch sum adds +3.01 dB, -0.691 offset -> ~ -18.6 to -17.6 LUFS
        check(m.integratedLufs > -19.5 && m.integratedLufs < -17.0, "997 Hz -18 dBFS stereo sine LUFS in expected BS.1770-4 window");
        check(std::abs(m.truePeakDbTp - (-18.0)) < 0.25, "997 Hz sine true peak matches -18 dBTP within 0.25 dB");
    }

    // 4. White noise stability
    {
        juce::AudioBuffer<float> noise(2, (int)(sr * 3.0));
        std::mt19937 rng(42);
        std::uniform_real_distribution<float> dist(-0.2f, 0.2f);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < noise.getNumSamples(); ++i) noise.setSample(c, i, dist(rng));
        const auto m = measureAudio(noise, sr, true);
        check(!m.silent && std::isfinite(m.spectralCentroidHz) && m.spectralCentroidHz > 2000.0, "white noise metrics finite");
    }
}

void testKick808PhaseAndPolarity() {
    constexpr double sr = 48000.0;
    const int frames = (int)(sr * 6.0);
    juce::AudioBuffer<float> kick(2, frames), bassInv(2, frames);
    kick.clear();
    bassInv.clear();

    // 12 hits every 0.5s: 58 Hz punchy kick + inverted 58 Hz 808 sub
    for (int hit = 0; hit < 12; ++hit) {
        const int start = (int)(hit * 0.5 * sr);
        const int len = (int)(0.32 * sr);
        double phase = 0.0;
        for (int i = 0; i < len && start + i < frames; ++i) {
            const double t = (double)i / sr;
            const double freq = 58.0 + 45.0 * std::exp(-t * 45.0);
            phase += juce::MathConstants<double>::twoPi * freq / sr;
            const float kVal = (float)(0.45 * std::sin(phase) * std::exp(-t * 8.0));
            const float bVal = (float)(-0.40 * std::sin(phase) * std::exp(-t * 3.2)); // 180 deg inverted!
            kick.setSample(0, start + i, kVal);
            kick.setSample(1, start + i, kVal);
            bassInv.setSample(0, start + i, bVal);
            bassInv.setSample(1, start + i, bVal);
        }
    }

    MixSolveRequest req;
    req.sampleRate = sr;
    req.goal = MixGoal::punchy;
    TrackSolveInput tk, tb;
    tk.trackId = "kick-1"; tk.name = "底鼓 Kick"; tk.preFaderAudio = kick;
    tb.trackId = "bass-1"; tb.name = "808 贝斯"; tb.preFaderAudio = bassInv;
    req.tracks = {tk, tb};

    const auto out = solveMixPlan(req);
    check(!out.lowEndPhaseReports.empty(), "must produce low-end phase report for Kick + 808");
    check(out.lowEndPhaseReports[0].recommendPolarityFlip, "must recommend polarity flip for inverted Kick + 808");
    check(out.lowEndPhaseReports[0].polarityFlipGainDb > 3.0, "polarity flip low-end gain > +3 dB");

    bool foundPolarityChange = false;
    for (const auto& ch : out.changes) {
        if (ch.actionKind == "track_polarity" && ch.trackId == "bass-1" && ch.afterValue > 0.5)
            foundPolarityChange = true;
    }
    check(foundPolarityChange, "MixPlan must include track_polarity flip on subordinate 808 track");
    check(out.afterMaster.bandAbsDb[1] > out.beforeMaster.bandAbsDb[1] + 2.5,
          "afterMixAudio bass band energy must recover significantly after polarity flip");

    // Variable pitch 808 glide should NOT trigger false fixed polarity flip
    juce::AudioBuffer<float> bassGlide(2, frames);
    bassGlide.clear();
    for (int hit = 0; hit < 12; ++hit) {
        const int start = (int)(hit * 0.5 * sr);
        const int len = (int)(0.32 * sr);
        double p = (hit % 3) * 1.9; // varying phase + pitch glide across hits
        const double fBase = 48.0 + (hit % 4) * 19.0;
        for (int i = 0; i < len && start + i < frames; ++i) {
            const double t = (double)i / sr;
            p += juce::MathConstants<double>::twoPi * (fBase + 18.0 * t) / sr;
            const float v = (float)(0.38 * std::sin(p) * std::exp(-t * 3.0));
            bassGlide.setSample(0, start + i, v);
            bassGlide.setSample(1, start + i, v);
        }
    }
    std::vector<const juce::AudioBuffer<float>*> ptrs{&kick, &bassGlide};
    const auto glideRep = analyzeLowEndPhase(ptrs, {"k", "b"}, {"Kick", "808 Glide"},
                                             {TrackRole::kick, TrackRole::bass}, sr);
    if (!glideRep.empty()) {
        check(!glideRep[0].recommendPolarityFlip, "variable-phase pitch-gliding 808 must not force fixed polarity flip");
    }
}

void testMaskingResonanceHoldoutAndAudition() {
    constexpr double sr = 48000.0;
    const int frames = (int)(sr * 10.0); // 10s -> split into fit & holdout segments
    juce::AudioBuffer<float> vocal(2, frames), muddyPad(2, frames), drums(2, frames);
    vocal.clear(); muddyPad.clear(); drums.clear();

    std::mt19937 rng(1337);
    std::normal_distribution<double> nrm(0.0, 1.0);

    for (int i = 0; i < frames; ++i) {
        const double t = (double)i / sr;
        // Vocal phrase envelope with vibrato + harmonic series + harsh persistent narrowband resonance at 2850 Hz
        const double env = 0.55 + 0.45 * std::sin(juce::MathConstants<double>::twoPi * 0.5 * t);
        const double f0 = 220.0 * std::pow(2.0, 0.03 * std::sin(juce::MathConstants<double>::twoPi * 5.2 * t));
        double vSample = 0.0;
        for (int h = 1; h <= 12; ++h)
            vSample += (0.14 / h) * std::sin(juce::MathConstants<double>::twoPi * f0 * h * t);
        // Add persistent narrowband harsh ring at 2850 Hz + breath air so broadband condition holds
        vSample += 0.16 * std::sin(juce::MathConstants<double>::twoPi * 2850.0 * t);
        vSample += 0.015 * nrm(rng);
        vocal.setSample(0, i, (float)(vSample * env));
        vocal.setSample(1, i, (float)(vSample * env));

        // Muddy pad overpowering 220-400 Hz low-mid band and competing with vocal
        const double padSample = 0.28 * std::sin(juce::MathConstants<double>::twoPi * 260.0 * t)
            + 0.22 * std::sin(juce::MathConstants<double>::twoPi * 330.0 * t)
            + 0.06 * std::sin(juce::MathConstants<double>::twoPi * 660.0 * t)
            + 0.02 * nrm(rng);
        muddyPad.setSample(0, i, (float)(padSample * 0.95));
        muddyPad.setSample(1, i, (float)(padSample * 0.88));

        // Drum groove
        const double beatPos = std::fmod(t, 0.5);
        const double kickEnv = std::exp(-beatPos * 22.0);
        const double hatEnv = std::exp(-std::fmod(t, 0.25) * 60.0);
        const double dSample = 0.26 * std::sin(juce::MathConstants<double>::twoPi * 62.0 * beatPos) * kickEnv
            + 0.05 * nrm(rng) * hatEnv;
        drums.setSample(0, i, (float)dSample);
        drums.setSample(1, i, (float)dSample);
    }

    MixSolveRequest req;
    req.sampleRate = sr;
    req.goal = MixGoal::vocalFocus;
    req.ceilingDbTp = -1.0;
    req.maxEvaluations = 128;
    req.seed = 99;

    TrackSolveInput tv, tp, td;
    tv.trackId = "vox"; tv.name = "主唱 Vocal"; tv.preFaderAudio = vocal;
    tp.trackId = "pad"; tp.name = "铺底 Pad"; tp.preFaderAudio = muddyPad;
    td.trackId = "drm"; td.name = "套鼓 Drums"; td.preFaderAudio = drums;
    req.tracks = {tv, tp, td};

    const auto out1 = solveMixPlan(req);
    const auto out2 = solveMixPlan(req);

    // 1. Determinism
    const auto json1 = juce::JSON::toString(serializeMixPlan(out1), true);
    const auto json2 = juce::JSON::toString(serializeMixPlan(out2), true);
    check(json1 == json2, "solveMixPlan must be 100% deterministic for identical input and seed");

    // 2. Budget & holdout validation
    check(out1.candidateEvaluations > 0 && out1.candidateEvaluations <= 128, "must obey maxEvaluations budget");
    check(out1.segments.size() >= 2, "must split into non-overlapping fit and holdout segments");
    check(out1.fitAfterObjective.total <= out1.fitBeforeObjective.total, "fit objective must improve or stay neutral");
    check(out1.holdoutImprovedOrNeutral, "holdout generalization guard must hold");

    // 3. Masking & resonance detection
    check(!out1.maskingConflicts.empty(), "must detect directional masking conflict from muddy pad onto vocal");
    check(!out1.trackReports[0].before.resonances.empty(), "must detect persistent 2850 Hz resonance on vocal");
    check(std::abs(out1.trackReports[0].before.resonances[0].frequencyHz - 2850.0) < 80.0,
          "detected resonance frequency must be near 2850 Hz");

    // 4. Limiter ceiling & non-clipping static loudness-matched A/B compensation
    check(out1.afterMaster.truePeakDbTp <= -0.85, "master true peak must respect -1.0 dBTP limiter ceiling");
    juce::AudioBuffer<float> compBefore, compAfter;
    compBefore.makeCopyOf(out1.beforeMixAudio);
    compAfter.makeCopyOf(out1.afterMixAudio);
    compBefore.applyGain( std::pow(10.0f, (float)(out1.audition.beforeGainDb / 20.0)) );
    compAfter.applyGain( std::pow(10.0f, (float)(out1.audition.afterGainDb / 20.0)) );
    const auto mCompB = measureAudio(compBefore, sr, false);
    const auto mCompA = measureAudio(compAfter, sr, false);
    check(std::abs(mCompB.integratedLufs - mCompA.integratedLufs) <= 0.30,
          "static loudness-matched A and B must align within 0.30 LU");
    check(mCompB.truePeakDbTp <= -0.2 && mCompA.truePeakDbTp <= -0.2,
          "compensated A/B audition streams must never clip above -0.2 dBTP");

    // 5. Structural reference mismatch warning test
    juce::AudioBuffer<float> mismatchedRef(2, (int)(sr * 4.0));
    mismatchedRef.clear();
    for (int i = 0; i < mismatchedRef.getNumSamples(); ++i) {
        // Pure sub 42 Hz drone with zero mid/highs -> huge spectral gap vs vocal mix
        const float s = 0.5f * std::sin((float)(juce::MathConstants<double>::twoPi * 42.0 * i / sr));
        mismatchedRef.setSample(0, i, s);
        mismatchedRef.setSample(1, i, s);
    }
    req.hasReference = true;
    req.referenceName = "SubDroneRef.wav";
    req.referenceAudio = mismatchedRef;
    req.referenceSampleRate = sr;
    const auto outMismatch = solveMixPlan(req);
    check(outMismatch.arrangementMismatchWarning && outMismatch.arrangementMismatchReason.isNotEmpty(),
          "radically mismatched reference must trigger low-confidence arrangementMismatchWarning");
}

void testVocalLevelingAndSibilance(double phraseSeconds, bool expectWideRange) {
    // A lead vocal alternating loud and quiet phrases with 7 kHz sibilance bursts every 400 ms, over a
    // soft pad. Long phrases give a wide short-term range (LRA), so the assistant should level it;
    // the sibilance should be tamed either way.
    const double sr = 48000.0;
    const int n = (int)(sr * std::max(16.0, phraseSeconds * 4));
    juce::AudioBuffer<float> vocal(2, n), pad(2, n);
    std::mt19937 rng(7);
    std::normal_distribution<double> nrm(0.0, 1.0);
    double hp = 0, prev = 0;
    for (int i = 0; i < n; ++i) {
        const double t = i / sr;
        const bool loud = std::fmod(t, 2 * phraseSeconds) < phraseSeconds;
        const double phrase = loud ? 0.36 : 0.05;
        double v = 0;
        for (int h = 1; h <= 10; ++h) v += (0.12 / h) * std::sin(juce::MathConstants<double>::twoPi * 196.0 * h * t);
        const double white = nrm(rng);
        hp = 0.86 * (hp + white - prev); prev = white;   // high-passed noise: the "s"
        const double sibilant = std::fmod(t, 0.4) < 0.06 ? 0.22 * hp : 0.0;
        const double sample = phrase * v * 2.5 + (loud ? 1.0 : 0.3) * sibilant;
        vocal.setSample(0, i, (float)sample); vocal.setSample(1, i, (float)sample);
        const double padSample = 0.05 * std::sin(juce::MathConstants<double>::twoPi * 110.0 * t) + 0.005 * nrm(rng);
        pad.setSample(0, i, (float)padSample); pad.setSample(1, i, (float)padSample);
    }
    MixSolveRequest req;
    req.sampleRate = sr; req.goal = MixGoal::vocalFocus; req.maxEvaluations = 160; req.seed = 5;
    TrackSolveInput tv, tp;
    tv.trackId = "vox"; tv.name = "Lead Vocal"; tv.preFaderAudio = vocal;
    tp.trackId = "pad"; tp.name = "Pad"; tp.preFaderAudio = pad;
    req.tracks = {tv, tp};
    const auto out = solveMixPlan(req);
    const auto& before = out.trackReports[0].before;
    const auto& after = out.trackReports[0].after;
    bool compressor = false, deesser = false, multiband = false;
    int lastOrder = -1;
    const juce::StringArray chain{"afm_gate", "afm_spectral_eq", "afm_compressor", "afm_deesser", "afm_multiband", "afm_saturator"};
    for (const auto& ch : out.changes) {
        if (ch.trackId != "vox" || ch.actionKind != "insert_builtin") continue;
        compressor |= ch.deviceType == "afm_compressor";
        deesser |= ch.deviceType == "afm_deesser";
        multiband |= ch.deviceType == "afm_multiband";
        const int order = chain.indexOf(ch.deviceType);
        check(order > lastOrder, "inserted devices must follow the simulated chain order");
        lastOrder = order;
    }
    for (const auto& ch : out.changes) {
        if (ch.trackId != "vox" || ch.actionKind != "plugin_param") continue;
        for (const auto kind : {afm::builtin::DynamicsKind::compressor, afm::builtin::DynamicsKind::deesser})
            if (ch.deviceType == afm::builtin::typeName(kind))
                for (const auto& spec : afm::builtin::parameterSpecs(kind))
                    if (ch.parameterId == spec.id)
                        check(ch.afterValue >= spec.minimum && ch.afterValue <= spec.maximum, "emitted value inside its range");
    }
    std::cout << "  vocal: LRA " << before.lraLu << " -> " << after.lraLu << " LU, air " << before.bandRelDb[5]
              << " -> " << after.bandRelDb[5] << " dB, compressor " << compressor << ", multiband " << multiband << ", de-esser " << deesser << std::endl;
    check(deesser, "a sibilant vocal must get a de-esser");
    // The objective scores the whole mix and keeps some dynamics, so it picks the compressor only when that
    // improves the total; a wide-range vocal must still get some dynamics control that narrows its LRA.
    if (expectWideRange) check((compressor || multiband) && after.lraLu < before.lraLu - 0.5,
                               "a vocal with a wide loudness range must get dynamics control that narrows it");
    check(!(compressor && multiband), "never both a compressor and a multiband on one track");
    if (compressor) check(after.lraLu < before.lraLu - 0.5, "the compressor must narrow the vocal's loudness range");
    if (deesser) check(after.bandRelDb[5] < before.bandRelDb[5], "the de-esser must lower the vocal's 6-18 kHz share");
}

} // namespace

int main() {
    testNumericalEdgeCases();
    testKick808PhaseAndPolarity();
    testMaskingResonanceHoldoutAndAudition();
    testVocalLevelingAndSibilance(1.5, false);
    testVocalLevelingAndSibilance(5.0, true);
    std::cout << "PASS MixAssistantDSP: numerical, BS.1770-4, Kick-808 phase/polarity, directional masking, "
                 "resonance, holdout, M04 pruning, reference mismatch, determinism, and static A/B compensation\n";
    return 0;
}
