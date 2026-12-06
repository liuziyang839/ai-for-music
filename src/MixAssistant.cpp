#include "MixAssistant.h"
#include "MixAssistantDSP.h"
#include "Commands.h"
#include "PluginManagement.h"
#include "VcaControls.h"
#include "TrackFolders.h"
#include "TrackMacros.h"
#include "AutomationModes.h"
#include "BuiltinAnalysis.h"
#include "BuiltinDynamics.h"
#include "AnalysisTypes.h"
#include <juce_cryptography/juce_cryptography.h>
#include <chrono>
#define NOMINMAX
#include <windows.h>

namespace tracktion::inline engine { void deleteQueuedPlugins(); }

namespace afm {
using namespace juce;

namespace {

constexpr int kOfflineBlockSize = 512;

String canonicalDouble(double v) {
    if (!std::isfinite(v) || std::abs(v) < 5.0e-5) return "0";
    const double rounded = std::round(v * 10000.0) / 10000.0;
    return String(rounded, 4);
}

void resolveMediaPathsInCopy(te::Edit& sourceEdit, ValueTree node) {
    if (node.hasProperty(te::IDs::source)) {
        const auto resolved = te::SourceFileReference::findFileFromString(sourceEdit, node[te::IDs::source].toString());
        if (resolved != File()) node.setProperty(te::IDs::source, resolved.getFullPathName(), nullptr);
    }
    for (int i = 0; i < node.getNumChildren(); ++i)
        resolveMediaPathsInCopy(sourceEdit, node.getChild(i));
}

void snapshotExternalParametersInCopy(te::Edit& liveEdit, ValueTree stateCopy) {
    std::map<String, ValueTree> captured;
    for (auto* p : te::getAllPlugins(liveEdit, true)) {
        if (auto* ext = dynamic_cast<te::ExternalPlugin*>(p); ext && ext->getAudioPluginInstance())
            captured[ext->itemID.toString()] = captureNativeParameters(*ext);
    }
    auto visit = [&](const auto& self, ValueTree node) -> void {
        if (node.hasType(te::IDs::PLUGIN)) {
            const auto id = node[te::IDs::id].toString();
            if (auto it = captured.find(id); it != captured.end() && it->second.isValid()) {
                if (auto old = node.getChildWithName("AFM_NATIVE_PARAMETERS"); old.isValid())
                    node.removeChild(old, nullptr);
                node.addChild(it->second.createCopy(), -1, nullptr);
            }
        }
        for (int i = 0; i < node.getNumChildren(); ++i) self(self, node.getChild(i));
    };
    visit(visit, stateCopy);
}

bool writeFloatWav(const File& file, const AudioBuffer<float>& buffer, double sampleRate) {
    file.deleteFile();
    WavAudioFormat wav;
    std::unique_ptr<OutputStream> stream(file.createOutputStream());
    if (!stream) return false;
    auto options = AudioFormatWriterOptions{}
        .withSampleRate(sampleRate)
        .withNumChannels(2)
        .withBitsPerSample(32)
        .withSampleFormat(AudioFormatWriterOptions::SampleFormat::floatingPoint);
    auto writer = wav.createWriterFor(stream, options);
    if (!writer) return false;
    AudioBuffer<float> stereo;
    stereo.setSize(2, buffer.getNumSamples(), false, false, true);
    if (buffer.getNumSamples() > 0) {
        if (buffer.getNumChannels() > 0) {
            stereo.copyFrom(0, 0, buffer, 0, 0, buffer.getNumSamples());
            stereo.copyFrom(1, 0, buffer, buffer.getNumChannels() > 1 ? 1 : 0, 0, buffer.getNumSamples());
        } else {
            stereo.clear();
        }
    }
    return writer->writeFromAudioSampleBuffer(stereo, 0, stereo.getNumSamples());
}

bool readStereoBuffer(const File& file, AudioBuffer<float>& out, double& outSampleRate,
                      double firstSeconds = 0.0, double endSeconds = -1.0, double resampleToRate = 0.0) {
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(file));
    if (!reader || reader->lengthInSamples <= 0 || reader->sampleRate <= 0.0) return false;

    const int64 startSample = juce::jlimit<int64>(0, reader->lengthInSamples,
                                                  (int64)std::llround(std::max(0.0, firstSeconds) * reader->sampleRate));
    const int64 stopSample = endSeconds > firstSeconds
        ? juce::jlimit<int64>(startSample, reader->lengthInSamples, (int64)std::llround(endSeconds * reader->sampleRate))
        : reader->lengthInSamples;
    const int64 count = stopSample - startSample;
    if (count <= 0 || count > (int64)(reader->sampleRate * 600.0)) return false;

    AudioBuffer<float> raw(2, (int)count);
    reader->read(&raw, 0, (int)count, startSample, true, reader->numChannels > 1);
    if (reader->numChannels == 1) raw.copyFrom(1, 0, raw, 0, 0, (int)count);

    if (resampleToRate > 0.0 && std::abs(resampleToRate - reader->sampleRate) > 1.0) {
        const double ratio = reader->sampleRate / resampleToRate;
        const int outFrames = std::max(1, (int)std::llround((double)count / ratio));
        out.setSize(2, outFrames);
        for (int c = 0; c < 2; ++c) {
            LagrangeInterpolator interp;
            interp.reset();
            interp.process(ratio, raw.getReadPointer(c), out.getWritePointer(c), outFrames);
        }
        outSampleRate = resampleToRate;
    } else {
        out = std::move(raw);
        outSampleRate = reader->sampleRate;
    }
    return true;
}

Array<var> pluginFingerprintList(const te::PluginList& list) {
    Array<var> items;
    for (auto* p : userPlugins(list)) {
        Array<var> params;
        for (auto* ap : p->getAutomatableParameters()) {
            params.add(object({
                {"id", ap->paramID},
                {"val", canonicalDouble(ap->getCurrentExplicitValue())},
                {"auto", ap->hasAutomationPoints()}
            }));
        }
        items.add(object({
            {"id", p->itemID.toString()},
            {"type", p->getPluginType()},
            {"enabled", p->isEnabled()},
            {"params", params}
        }));
    }
    return items;
}

class MixAuditionSource final : public AudioSource {
public:
    enum Mode { beforeMode = 0, afterMode = 1, referenceMode = 2 };

    void load(const String& id, double sr, AudioBuffer<float>&& beforeAudio, AudioBuffer<float>&& afterAudio,
              AudioBuffer<float>&& refAudio, const var& auditionMeta) {
        const ScopedLock sl(lock);
        jobId = id;
        sourceRate = std::max(8000.0, sr);
        before = std::move(beforeAudio);
        after = std::move(afterAudio);
        reference = std::move(refAudio);
        matchedLufs = (double)auditionMeta["matchedLufs"];
        gainsDb[0] = (double)auditionMeta["beforeGainDb"];
        gainsDb[1] = (double)auditionMeta["afterGainDb"];
        gainsDb[2] = (double)auditionMeta["referenceGainDb"];
        commonTrimDb = (double)auditionMeta["commonHeadroomTrimDb"];
        playhead = 0;
        currentMode = afterMode;
        previousMode = afterMode;
        loudnessMatch = true;
        fadeRemaining = 0;
        fadeLength = std::max(64, (int)std::lround(sourceRate * 0.015));
        active = true;
    }

    bool isLoadedFor(const String& id) const {
        const ScopedLock sl(lock);
        return active && jobId == id && before.getNumSamples() > 0 && after.getNumSamples() > 0;
    }

    void setTarget(Mode nextMode, bool matchLoudness, bool restart) {
        const ScopedLock sl(lock);
        if (nextMode == referenceMode && reference.getNumSamples() == 0)
            throw std::runtime_error("当前混音方案未加载参考音频");
        const float oldLinearGain = linearGainFor(currentMode, loudnessMatch);
        const float newLinearGain = linearGainFor(nextMode, matchLoudness);
        if (restart) {
            playhead = 0;
            previousMode = nextMode;
            previousGain = newLinearGain;
            fadeRemaining = 0;
        } else if (nextMode != currentMode || std::abs(newLinearGain - oldLinearGain) > 1.0e-4f) {
            previousMode = currentMode;
            previousGain = oldLinearGain;
            fadeLength = std::max(64, (int)std::lround(deviceRate * 0.015)); // 15 ms clickless crossfade
            fadeRemaining = fadeLength;
        }
        currentMode = nextMode;
        loudnessMatch = matchLoudness;
        targetGain = newLinearGain;
        active = true;
    }

    void stop() {
        const ScopedLock sl(lock);
        active = false;
        fadeRemaining = 0;
    }

    var snapshot() const {
        const ScopedLock sl(lock);
        if (!active) return {};
        const char* modeStr = currentMode == beforeMode ? "before"
                            : currentMode == referenceMode ? "reference" : "after";
        const double appliedDb = loudnessMatch ? gainsDb[(size_t)currentMode] : 0.0;
        const int total = std::max(1, before.getNumSamples());
        return object({
            {"playing", true},
            {"jobId", jobId},
            {"mode", modeStr},
            {"loudnessMatch", loudnessMatch},
            {"appliedGainDb", appliedDb},
            {"matchedLufs", matchedLufs},
            {"commonHeadroomTrimDb", commonTrimDb},
            {"crossfadeMs", 15.0},
            {"durationSeconds", (double)total / sourceRate},
            {"hasReference", reference.getNumSamples() > 0}
        });
    }

    void prepareToPlay(int, double sampleRate) override {
        const ScopedLock sl(lock);
        deviceRate = sampleRate > 0.0 ? sampleRate : 48000.0;
        fadeLength = std::max(64, (int)std::lround(deviceRate * 0.015));
    }

    void releaseResources() override {}

    void getNextAudioBlock(const AudioSourceChannelInfo& info) override {
        info.clearActiveBufferRegion();
        const ScopedLock sl(lock);
        if (!active || before.getNumSamples() <= 0 || after.getNumSamples() <= 0 || info.numSamples <= 0) return;

        const int mainLen = std::min(before.getNumSamples(), after.getNumSamples());
        const int loopFade = std::min(512, mainLen / 8);
        const int outCh = info.buffer->getNumChannels();
        if (outCh <= 0) return;

        auto sampleAt = [&](Mode m, int ch, int64 pos) -> float {
            const AudioBuffer<float>& buf = (m == beforeMode) ? before : (m == referenceMode && reference.getNumSamples() > 0) ? reference : after;
            const int len = buf.getNumSamples();
            if (len <= 0) return 0.0f;
            const int idx = (int)(pos % len);
            const int c = std::min(ch, buf.getNumChannels() - 1);
            float s = buf.getSample(c, idx);
            if (loopFade > 0 && idx < loopFade && pos >= len) {
                const float w = (float)idx / (float)loopFade;
                const int tailIdx = len - loopFade + idx;
                s = s * w + buf.getSample(c, tailIdx) * (1.0f - w);
            }
            return s;
        };

        for (int i = 0; i < info.numSamples; ++i) {
            float gNew = targetGain;
            float mixNew = 1.0f, mixOld = 0.0f;
            if (fadeRemaining > 0) {
                const float progress = 1.0f - (float)fadeRemaining / (float)std::max(1, fadeLength);
                mixNew = progress;
                mixOld = 1.0f - progress;
                --fadeRemaining;
            }
            for (int c = 0; c < outCh; ++c) {
                float s = sampleAt(currentMode, c, playhead) * gNew * mixNew;
                if (mixOld > 0.0f) s += sampleAt(previousMode, c, playhead) * previousGain * mixOld;
                info.buffer->addSample(c, info.startSample + i, s);
            }
            ++playhead;
        }
    }

private:
    float linearGainFor(Mode m, bool match) const noexcept {
        if (!match) return 1.0f;
        return std::pow(10.0f, (float)(gainsDb[(size_t)m] / 20.0));
    }

    mutable CriticalSection lock;
    String jobId;
    double sourceRate = 48000.0;
    double deviceRate = 48000.0;
    AudioBuffer<float> before, after, reference;
    std::array<double, 3> gainsDb{0.0, 0.0, 0.0};
    double matchedLufs = -16.0;
    double commonTrimDb = 0.0;
    int64 playhead = 0;
    Mode currentMode = afterMode;
    Mode previousMode = afterMode;
    bool loudnessMatch = true;
    float targetGain = 1.0f;
    float previousGain = 1.0f;
    int fadeLength = 720;
    int fadeRemaining = 0;
    bool active = false;
};

} // namespace

struct MixAssistantState {
    MixAuditionSource source;
    AudioSourcePlayer player;
    bool callbackAttached = false;
    String latestJobId;
    std::map<String, juce::int64> appliedRevisions;
    std::map<String, String> appliedFingerprints;
};

String computeMixSourceFingerprint(Session& session) {
    auto& edit = *session.edit;
    Array<var> tempos, meters, tracks;
    for (const auto& t : tempoMap(edit)) tempos.add(t);
    for (const auto& m : timeSignatureMap(edit)) meters.add(m);

    for (auto* tr : te::getAudioTracks(edit)) {
        auto* vol = tr->getVolumePlugin();
        const auto* dest = tr->getOutput().getDestinationTrack();
        Array<var> sends;
        for (const auto& s : sendSnapshot(*tr)) {
            sends.add(object({
                {"returnId", s["returnId"]},
                {"db", canonicalDouble((double)s["db"])},
                {"preFader", s["preFader"]},
                {"enabled", s["enabled"]},
                {"automated", s["automated"]}
            }));
        }
        Array<var> clips;
        for (auto* c : tr->getClips()) {
            const auto pos = c->getPosition();
            auto row = object({
                {"id", c->itemID.toString()},
                {"start", canonicalDouble(pos.getStart().inSeconds())},
                {"len", canonicalDouble(pos.getLength().inSeconds())},
                {"off", canonicalDouble(pos.offset.inSeconds())},
                {"mute", c->isMuted()}
            });
            if (auto* mc = dynamic_cast<te::MidiClip*>(c)) {
                row.getDynamicObject()->setProperty("notes", mc->getSequence().getNumNotes());
                double pitchSum = 0.0;
                for (const auto* n : mc->getSequence().getNotes())
                    pitchSum += n->getNoteNumber() * 131.0 + n->getStartBeat().inBeats() * 17.0 + n->getVelocity();
                row.getDynamicObject()->setProperty("hash", canonicalDouble(pitchSum));
            } else {
                const auto f = c->getCurrentSourceFile();
                row.getDynamicObject()->setProperty("file", f.getFullPathName());
                row.getDynamicObject()->setProperty("size", f.getSize());
                row.getDynamicObject()->setProperty("mod", f.getLastModificationTime().toMilliseconds());
                if (auto* ac = dynamic_cast<te::AudioClipBase*>(c))
                    row.getDynamicObject()->setProperty("gain", canonicalDouble(ac->getGainDB()));
            }
            clips.add(row);
        }
        tracks.add(object({
            {"id", tr->itemID.toString()},
            {"name", tr->getName()},
            {"kind", tr->state["AFM_KIND"].toString()},
            {"mute", tr->isMuted(false)},
            {"solo", tr->isSolo(false)},
            {"out", dest ? dest->itemID.toString() : String("master")},
            {"gain", canonicalDouble(staticGain(vol))},
            {"pan", canonicalDouble(staticPan(vol))},
            {"pol", vol ? vol->polarity.get() : false},
            {"gainAuto", vol && vol->volParam->hasAutomationPoints()},
            {"panAuto", vol && vol->panParam->hasAutomationPoints()},
            {"frozen", isFrozenTrack(*tr)},
            {"sends", sends},
            {"plugins", pluginFingerprintList(tr->pluginList)},
            {"clips", clips}
        }));
    }

    auto masterVol = edit.getMasterVolumePlugin();
    auto doc = object({
        {"tempos", tempos},
        {"meters", meters},
        {"tracks", tracks},
        {"master", object({
            {"gain", canonicalDouble(staticGain(masterVol.get()))},
            {"pan", canonicalDouble(staticPan(masterVol.get()))},
            {"pol", masterVol ? masterVol->polarity.get() : false},
            {"plugins", pluginFingerprintList(edit.getMasterPluginList())}
        })}
    });
    const auto canonical = JSON::toString(doc, true);
    return SHA256(canonical.toRawUTF8(), canonical.getNumBytesAsUTF8()).toHexString();
}

void Session::stopMixAudition() {
    if (!mixAssistant) return;
    if (mixAssistant->callbackAttached) {
        engine.getDeviceManager().deviceManager.removeAudioCallback(&mixAssistant->player);
        mixAssistant->player.setSource(nullptr);
        mixAssistant->callbackAttached = false;
    }
    mixAssistant->source.stop();
}

var Session::mixAuditionSnapshot() const {
    if (!mixAssistant) return {};
    return mixAssistant->source.snapshot();
}

void Session::stopMixJob(Job& job) {
    if (job.collected || !job.mix) return;
    auto& m = *job.mix;
    m.cancelled = true;
    m.cancelFile.replaceWithText("cancel");
    if (m.worker && m.worker->isRunning() && !m.worker->waitForProcessToFinish(750)) {
        m.worker->kill();
        m.worker->waitForProcessToFinish(1000);
    }
    updateMixJob(job);
}

void Session::updateMixJob(Job& job) {
    if (job.collected || !job.mix) return;
    auto& m = *job.mix;
    if (m.worker && m.worker->isRunning()) {
        if (Time::getMillisecondCounterHiRes() - job.started > 300000.0) {
            m.worker->kill();
            m.worker->waitForProcessToFinish(1000);
            job.result = object({{"ok", false}, {"error", String::fromUTF8("智能混音分析超时")}});
        } else {
            return;
        }
    }
    if (!job.result.isObject()) job.result = JSON::parse(job.resultFile);
    if (m.cancelled) job.result = object({{"ok", false}, {"cancelled", true}, {"error", String::fromUTF8("智能混音分析已取消")}});
    if (!job.result.isObject())
        job.result = object({{"ok", false}, {"error", "Mix worker exited without result"}});

    m.worker.reset();
    m.snapshotFile.deleteFile();
    m.cancelFile.deleteFile();
    if ((bool)job.result["ok"]) {
        if (!mixAssistant) mixAssistant = std::make_shared<MixAssistantState>();
        mixAssistant->latestJobId = job.id;
    }
    job.collected = true;
}

var Session::executeMixAssistant(const String& method, const var& p) {
    if (!mixAssistant) mixAssistant = std::make_shared<MixAssistantState>();

    if (method == "mix.audition_stop") {
        stopMixAudition();
        return object({{"playing", false}, {"mode", "off"}});
    }

    if (method == "mix.cancel") {
        const auto id = p.hasProperty("jobId") ? stringField(p, "jobId") : mixAssistant->latestJobId;
        for (auto& j : jobs) {
            if (j->id == id && j->mix) {
                require(!j->collected, String::fromUTF8("该智能混音任务已结束"));
                stopMixJob(*j);
                return true;
            }
        }
        throw std::runtime_error("Mix analysis job not found");
    }

    auto findCompletedMixJob = [&](const String& requestedId) -> Job* {
        for (auto& j : jobs) updateJob(*j);
        const auto targetId = requestedId.isNotEmpty() ? requestedId : mixAssistant->latestJobId;
        for (auto it = jobs.rbegin(); it != jobs.rend(); ++it) {
            auto& j = *it;
            if (!j->mix) continue;
            if (targetId.isEmpty() || j->id == targetId) return j.get();
        }
        return nullptr;
    };

    if (method == "mix.get_plan") {
        const auto reqId = p.hasProperty("jobId") ? stringField(p, "jobId") : String();
        auto* job = findCompletedMixJob(reqId);
        if (!job) {
            return object({
                {"available", false},
                {"audition", mixAuditionSnapshot()}
            });
        }
        if (!job->collected) {
            const auto prog = JSON::parse(job->mix->progressFile);
            return object({
                {"available", false},
                {"running", true},
                {"jobId", job->id},
                {"progress", (double)prog["progress"]},
                {"message", prog["message"]},
                {"audition", mixAuditionSnapshot()}
            });
        }
        require((bool)job->result["ok"], job->result["error"].toString());
        const auto currentFp = computeMixSourceFingerprint(*this);
        const bool fpMatch = currentFp == job->mix->sourceFingerprint;
        const auto appFpIt = mixAssistant->appliedFingerprints.find(job->id);
        const auto appRevIt = mixAssistant->appliedRevisions.find(job->id);
        const bool alreadyApplied = appFpIt != mixAssistant->appliedFingerprints.end()
            && currentFp == appFpIt->second
            && (!fpMatch || (appRevIt != mixAssistant->appliedRevisions.end() && revision == appRevIt->second));
        const bool stale = !fpMatch || alreadyApplied;

        String staleReason;
        if (alreadyApplied) staleReason = String::fromUTF8("此混音方案已应用；如需再次优化，请重新分析当前混音。");
        else if (stale) staleReason = String::fromUTF8("工程自上次混音分析后已发生修改，请重新分析后再应用。");

        return object({
            {"available", true},
            {"running", false},
            {"jobId", job->id},
            {"expectedRevision", job->mix->expectedRevision},
            {"currentRevision", revision},
            {"stale", stale},
            {"staleReason", staleReason},
            {"applied", alreadyApplied},
            {"plan", job->result["plan"]},
            {"audition", mixAuditionSnapshot()}
        });
    }

    if (method == "mix.audition") {
        require(!edit->getTransport().isRecording(), String::fromUTF8("录音期间无法启用混音 A/B 试听"));
        const auto modeStr = p.hasProperty("mode") ? stringField(p, "mode").trim().toLowerCase() : String("after");
        if (modeStr == "off" || modeStr == "stop") {
            stopMixAudition();
            return object({{"playing", false}, {"mode", "off"}});
        }
        require(modeStr == "before" || modeStr == "after" || modeStr == "reference",
                "mode must be before, after, reference, or off");
        const bool loudnessMatch = p.hasProperty("loudnessMatch") ? boolField(p, "loudnessMatch") : true;
        const bool restart = p.hasProperty("restart") ? boolField(p, "restart") : false;

        const auto reqId = p.hasProperty("jobId") ? stringField(p, "jobId") : String();
        auto* job = findCompletedMixJob(reqId);
        require(job && job->collected && (bool)job->result["ok"], String::fromUTF8("请先完成智能混音分析再进行 A/B 试听"));

        if (edit->getTransport().isPlaying()) edit->getTransport().stop(false, false);
        stopMidiTakePreview();
        if (takePreviewSource) {
            engine.getDeviceManager().deviceManager.removeAudioCallback(&takePreviewPlayer);
            takePreviewPlayer.setSource(nullptr);
            takePreview.setSource(nullptr);
            takePreviewSource.reset();
            takePreviewState = var();
        }

        if (!mixAssistant->source.isLoadedFor(job->id)) {
            const auto dir = job->mix->directory;
            AudioBuffer<float> beforeBuf, afterBuf, refBuf;
            double srB = 48000.0, srA = 48000.0, srR = 48000.0;
            require(readStereoBuffer(dir.getChildFile("before.wav"), beforeBuf, srB)
                    && readStereoBuffer(dir.getChildFile("after.wav"), afterBuf, srA),
                    String::fromUTF8("试听音频缓存缺失，请重新运行混音分析"));
            const auto refFile = dir.getChildFile("reference.wav");
            if (refFile.existsAsFile()) readStereoBuffer(refFile, refBuf, srR, 0.0, -1.0, srB);
            mixAssistant->source.load(job->id, srB, std::move(beforeBuf), std::move(afterBuf),
                                      std::move(refBuf), job->result["plan"]["audition"]);
        }

        const auto targetMode = modeStr == "before" ? MixAuditionSource::beforeMode
                              : modeStr == "reference" ? MixAuditionSource::referenceMode
                                                       : MixAuditionSource::afterMode;
        mixAssistant->source.setTarget(targetMode, loudnessMatch, restart);

        auto& dm = engine.getDeviceManager().deviceManager;
        if (!mixAssistant->callbackAttached && dm.getCurrentAudioDevice() != nullptr) {
            mixAssistant->player.setSource(&mixAssistant->source);
            dm.addAudioCallback(&mixAssistant->player);
            mixAssistant->callbackAttached = true;
        }
        return mixAssistant->source.snapshot();
    }

    if (method == "mix.analyze") {
        require(!edit->getTransport().isRecording(), String::fromUTF8("请先停止录音再运行智能混音分析"));
        for (auto& j : jobs) {
            updateJob(*j);
            require(j->collected, String::fromUTF8("当前已有后台渲染或分析任务正在运行，请稍候或先取消"));
        }

        const auto goal = p.hasProperty("goal") ? mix::parseGoal(stringField(p, "goal")) : mix::MixGoal::balanced;
        const double ceilingDbTp = p.hasProperty("ceilingDbTp") ? numberField(p, "ceilingDbTp", -6.0, -0.1) : -1.0;
        const int maxEvaluations = p.hasProperty("maxEvaluations") ? integerField(p, "maxEvaluations", 16, 256) : 192;
        const uint32_t seed = p.hasProperty("seed")
            ? (uint32_t)numberField(p, "seed", 0, 4294967295.0)
            : 20261114u;
        std::optional<double> targetLufs;
        if (p.hasProperty("targetLoudnessLufs") && !p["targetLoudnessLufs"].isVoid())
            targetLufs = numberField(p, "targetLoudnessLufs", -30.0, -5.0);

        std::map<String, String> roleOverrides;
        if (p.hasProperty("roles") && p["roles"].isObject()) {
            for (const auto& prop : p["roles"].getDynamicObject()->getProperties()) {
                const auto roleStr = prop.value.toString();
                mix::parseRole(roleStr); // validate
                roleOverrides[prop.name.toString()] = roleStr;
            }
        }

        std::set<String> requestedTracks;
        if (p.hasProperty("trackIds")) {
            const auto* arr = p["trackIds"].getArray();
            require(arr && !arr->isEmpty() && arr->size() <= 64, "Supply 1 to 64 track IDs");
            for (const auto& item : *arr) {
                require(item.isString(), "trackIds must contain strings");
                track(item.toString());
                requestedTracks.insert(item.toString());
            }
        }

        // Reference audio validation (optional path or clipId)
        require(!(p.hasProperty("referencePath") && p.hasProperty("referenceClipId")),
                "Choose referencePath or referenceClipId, not both");
        File refFile;
        String refName, refFingerprint;
        double refFirstSec = 0.0, refEndSec = -1.0;
        if (p.hasProperty("referenceClipId") && p["referenceClipId"].toString().isNotEmpty()) {
            auto* wave = dynamic_cast<te::WaveAudioClip*>(clip(stringField(p, "referenceClipId")));
            require(wave != nullptr, String::fromUTF8("参考片段必须是音频片段"));
            refFile = wave->getCurrentSourceFile();
            refName = wave->getName();
            refFirstSec = wave->getPosition().offset.inSeconds();
            refEndSec = refFirstSec + wave->getPosition().getLength().inSeconds();
        } else if (p.hasProperty("referencePath") && p["referencePath"].toString().isNotEmpty()) {
            refFile = File(stringField(p, "referencePath"));
            refName = refFile.getFileName();
        }
        if (refFile != File()) {
            require(refFile.existsAsFile(), String::fromUTF8("找不到指定的参考音频文件: ") + refFile.getFullPathName());
            AudioFormatManager fm;
            fm.registerBasicFormats();
            std::unique_ptr<AudioFormatReader> rr(fm.createReaderFor(refFile));
            require(rr && rr->lengthInSamples > 0 && rr->numChannels >= 1 && rr->numChannels <= 8,
                    String::fromUTF8("无法解码参考音频文件"));
            refFingerprint = refFile.getFullPathName() + ":" + String(refFile.getSize()) + ":"
                + String(refFile.getLastModificationTime().toMilliseconds());
        }

        // Determine audible tracks and analysis range
        const auto allTracks = te::getAudioTracks(*edit);
        bool anySolo = false;
        for (auto* tr : allTracks) if (tr->isSolo(false)) anySolo = true;

        // Count how many tracks share each return bus
        std::map<String, int> returnSenderCounts;
        for (auto* tr : allTracks) {
            for (const auto& s : sendSnapshot(*tr))
                if ((bool)s["enabled"]) returnSenderCounts[s["returnId"].toString()] += 1;
        }

        double earliestSec = 1.0e9, latestSec = 0.0;
        Array<var> trackSpecs;
        for (auto* tr : allTracks) {
            if (isVcaTrack(*tr)) continue;
            if (isFolderTrack(*tr) && !isSummingFolder(*tr)) continue;
            if (isReturnTrack(*tr)) continue;
            if (isInstrumentOutputTrack(*tr) && !activeInstrumentOutput(*tr)) continue;
            if (tr->isMuted(false) || (anySolo && !tr->isSolo(false) && !isGroupTrack(*tr) && !isSummingFolder(*tr)))
                continue;
            const auto id = tr->itemID.toString();
            if (!requestedTracks.empty() && !requestedTracks.contains(id)) continue;

            for (auto* c : tr->getClips()) {
                if (c->isMuted()) continue;
                earliestSec = std::min(earliestSec, c->getPosition().getStart().inSeconds());
                latestSec = std::max(latestSec, c->getPosition().getEnd().inSeconds());
            }

            const bool isGrp = isGroupTrack(*tr) || isSummingFolder(*tr);
            bool hasContent = isGrp || isInstrumentOutputTrack(*tr);
            for (auto* c : tr->getClips()) if (!c->isMuted()) hasContent = true;
            if (!hasContent) continue;

            auto* vol = tr->getVolumePlugin();
            const auto* dest = tr->getOutput().getDestinationTrack();
            const String kind = isGrp ? "group" : isInstrumentTrack(*tr) ? "instrument" : "audio";

            // Inspect tail built-in plugins for potential safe parameter reuse / macro / automation status
            String existingEqId, existingGateId, existingMbId, existingSatId, existingCompId, existingDeessId;
            bool eqAuto = false, gateAuto = false, mbAuto = false, satAuto = false, compAuto = false, deessAuto = false;
            Array<var> existingEqVals;
            auto users = userPlugins(tr->pluginList);
            for (auto* up : users) {
                bool anyAutoOrMacro = false;
                for (auto* ap : up->getAutomatableParameters()) {
                    if (ap->hasAutomationPoints() || controllingMacro(*up, ap->paramID).isNotEmpty())
                        anyAutoOrMacro = true;
                }
                const auto ptype = up->getPluginType();
                if (ptype == "afm_spectral_eq") {
                    existingEqId = up->itemID.toString();
                    eqAuto = anyAutoOrMacro;
                    existingEqVals.clear();
                    for (auto* ap : up->getAutomatableParameters()) existingEqVals.add((double)ap->getCurrentExplicitValue());
                } else if (ptype == "afm_gate") {
                    existingGateId = up->itemID.toString();
                    gateAuto = anyAutoOrMacro;
                } else if (ptype == "afm_multiband") {
                    existingMbId = up->itemID.toString();
                    mbAuto = anyAutoOrMacro;
                } else if (ptype == "afm_saturator") {
                    existingSatId = up->itemID.toString();
                    satAuto = anyAutoOrMacro;
                } else if (ptype == "afm_compressor") {
                    existingCompId = up->itemID.toString();
                    compAuto = anyAutoOrMacro;
                } else if (ptype == "afm_deesser") {
                    existingDeessId = up->itemID.toString();
                    deessAuto = anyAutoOrMacro;
                }
            }

            Array<var> sends;
            for (const auto& s : sendSnapshot(*tr)) {
                const auto retId = s["returnId"].toString();
                sends.add(object({
                    {"returnId", retId},
                    {"returnName", s["returnName"]},
                    {"db", s["db"]},
                    {"preFader", s["preFader"]},
                    {"enabled", s["enabled"]},
                    {"automated", s["automated"]},
                    {"sharedSenderCount", std::max(1, returnSenderCounts[retId])}
                }));
            }

            bool vcaControlled = false;
            for (auto* plug : tr->pluginList)
                if (plug->state[te::IDs::type].toString() == "afm_vca_gain") vcaControlled = true;

            trackSpecs.add(object({
                {"trackId", id},
                {"name", tr->getName()},
                {"kind", kind},
                {"outputRoute", dest ? dest->itemID.toString() : String("master")},
                {"requestedRole", roleOverrides.contains(id) ? roleOverrides[id] : String("auto")},
                {"gainDb", staticGain(vol)},
                {"pan", staticPan(vol)},
                {"polarityInverted", vol ? vol->polarity.get() : false},
                {"gainAutomated", vol && vol->volParam->hasAutomationPoints()},
                {"panAutomated", vol && vol->panParam->hasAutomationPoints()},
                {"frozen", isFrozenTrack(*tr)},
                {"vcaControlled", vcaControlled},
                {"canInsertPlugins", !isFrozenTrack(*tr) && tr->pluginList.canInsertPlugin()},
                {"existingEqId", String()}, // Insert clean incremental corrective EQ at tail so preFader render stays exact!
                {"eqAutomatedOrMacro", eqAuto && !existingEqId.isEmpty()},
                {"existingGateId", existingGateId},
                {"gateAutomatedOrMacro", gateAuto},
                {"existingMultibandId", existingMbId},
                {"multibandAutomatedOrMacro", mbAuto},
                {"existingSaturatorId", existingSatId},
                {"saturatorAutomatedOrMacro", satAuto},
                {"existingCompressorId", existingCompId},
                {"compressorAutomatedOrMacro", compAuto},
                {"existingDeesserId", existingDeessId},
                {"deesserAutomatedOrMacro", deessAuto},
                {"sends", sends}
            }));
        }

        require(!trackSpecs.isEmpty() && trackSpecs.size() <= 64,
                String::fromUTF8("工程中没有可分析的有声轨道（请至少包含一条未静音的有内容轨道，最多 64 轨）"));

        double startSec = 0.0, endSec = 0.0;
        if (p.hasProperty("startBeat") || p.hasProperty("endBeat")) {
            const double sb = p.hasProperty("startBeat") ? numberField(p, "startBeat", 0.0, 1000000.0) : 0.0;
            const double eb = numberField(p, "endBeat", sb + 0.25, 1000000.0);
            startSec = beatTime(*edit, sb).inSeconds();
            endSec = beatTime(*edit, eb).inSeconds();
        } else if (edit->getTransport().looping.get()) {
            const auto loop = edit->getTransport().getLoopRange();
            if (loop.getLength().inSeconds() >= 0.5 && loop.getLength().inSeconds() <= 180.0) {
                startSec = loop.getStart().inSeconds();
                endSec = loop.getEnd().inSeconds();
            }
        }
        if (endSec <= startSec) {
            require(latestSec > earliestSec + 0.1, String::fromUTF8("未找到可分析的音频或 MIDI 片段区间"));
            startSec = std::max(0.0, earliestSec);
            endSec = std::min(latestSec, startSec + 90.0);
        }
        const double durationSec = endSec - startSec;
        require(durationSec >= 0.25 && durationSec <= 180.0,
                String::fromUTF8("单次混音分析选区长度需在 0.25 至 180 秒之间"));

        auto masterVol = edit->getMasterVolumePlugin();
        String masterLimiterId;
        for (auto* mp : userPlugins(edit->getMasterPluginList()))
            if (mp->getPluginType() == "afm_limiter") masterLimiterId = mp->itemID.toString();

        auto masterSpec = object({
            {"gainDb", staticGain(masterVol.get())},
            {"gainAutomated", masterVol && masterVol->volParam->hasAutomationPoints()},
            {"canInsertPlugins", edit->getMasterPluginList().canInsertPlugin()},
            {"existingLimiterId", masterLimiterId}
        });

        auto job = std::make_unique<Job>();
        job->id = Uuid().toString();
        job->kind = "mix";
        job->mix = std::make_unique<MixJob>();
        auto& mj = *job->mix;
        mj.expectedRevision = revision;
        mj.sourceFingerprint = computeMixSourceFingerprint(*this);
        mj.referenceFingerprint = refFingerprint;
        mj.directory = root.getChildFile(".runtime/mix").getChildFile(job->id);
        require(mj.directory.createDirectory().wasOk(), "Cannot create mix workspace");

        mj.snapshotFile = mj.directory.getChildFile("snapshot.tracktionedit");
        mj.configFile = mj.directory.getChildFile("config.json");
        mj.progressFile = mj.directory.getChildFile("progress.json");
        mj.cancelFile = mj.directory.getChildFile("cancel");
        job->resultFile = mj.directory.getChildFile("result.json");

        // Write pure read-only copy of Edit state without touching live edit->state or UndoManager
        auto stateCopy = edit->state.createCopy();
        stateCopy.removeChild(stateCopy.getChildWithName(te::IDs::INPUTDEVICES), nullptr);
        resolveMediaPathsInCopy(*edit, stateCopy);
        snapshotExternalParametersInCopy(*edit, stateCopy);
        auto xml = stateCopy.createXml();
        require(xml && xml->writeTo(mj.snapshotFile), "Cannot write mix render snapshot");

        auto config = object({
            {"jobId", job->id},
            {"snapshotFile", mj.snapshotFile.getFullPathName()},
            {"pluginsXmlFile", root.getChildFile(".runtime/plugins.xml").getFullPathName()},
            {"outputDir", mj.directory.getFullPathName()},
            {"progressFile", mj.progressFile.getFullPathName()},
            {"cancelFile", mj.cancelFile.getFullPathName()},
            {"sampleRate", 48000.0},
            {"startSeconds", startSec},
            {"durationSeconds", durationSec},
            {"projectRevision", String(revision)},
            {"sourceFingerprint", mj.sourceFingerprint},
            {"referenceFingerprint", mj.referenceFingerprint},
            {"referencePath", refFile.getFullPathName()},
            {"referenceName", refName},
            {"referenceFirstSeconds", refFirstSec},
            {"referenceEndSeconds", refEndSec},
            {"goal", mix::goalId(goal)},
            {"ceilingDbTp", ceilingDbTp},
            {"hasTargetLoudness", targetLufs.has_value()},
            {"targetLoudnessLufs", targetLufs.value_or(-14.0)},
            {"maxEvaluations", maxEvaluations},
            {"seed", (juce::int64)seed},
            {"tracks", trackSpecs},
            {"master", masterSpec},
            {"returns", [&] {
                // Existing reverb / delay returns, so the space plan reuses them instead of adding more.
                Array<var> rows;
                for (auto* tr : te::getAudioTracks(*edit)) {
                    if (!isReturnTrack(*tr)) continue;
                    const auto name = tr->getName().toLowerCase();
                    bool reverb = name.contains(String::fromUTF8("混响")) || name.contains("reverb") || name.contains("verb") || name.contains("room") || name.contains("hall") || name.contains("plate");
                    bool delay = name.contains(String::fromUTF8("延迟")) || name.contains("delay") || name.contains("echo");
                    for (auto* up : userPlugins(tr->pluginList)) {
                        const auto type = up->getPluginType();
                        const auto device = up->getName().toLowerCase();
                        reverb |= type == "afm_reverb" || type == "afm_convolution" || device.contains("reverb") || device.contains("verb");
                        delay |= type == "afm_delay" || device.contains("delay") || device.contains("echo");
                    }
                    rows.add(object({{"returnId", tr->itemID.toString()}, {"name", tr->getName()}, {"reverb", reverb}, {"delay", delay}}));
                }
                return var(rows);
            }()}
        });
        require(mj.configFile.replaceWithText(JSON::toString(config, false)), "Cannot write mix worker config");

        mj.worker = std::make_unique<ChildProcess>();
        require(mj.worker->start(StringArray{
            File::getSpecialLocation(File::currentExecutableFile).getFullPathName(),
            "--mix-worker",
            mj.configFile.getFullPathName(),
            job->resultFile.getFullPathName()
        }, 0), "Cannot start mix worker process");

        const auto id = job->id;
        if (jobs.size() >= 10) {
            if (jobs.front()->mix && jobs.front()->id != mixAssistant->latestJobId)
                jobs.front()->mix->directory.deleteRecursively();
            jobs.erase(jobs.begin());
        }
        jobs.push_back(std::move(job));
        return object({
            {"jobId", id},
            {"expectedRevision", revision},
            {"sourceFingerprint", computeMixSourceFingerprint(*this)},
            {"tapPosition", "post_insert_pre_fader"},
            {"startSeconds", startSec},
            {"durationSeconds", durationSec}
        });
    }

    if (method == "mix.apply") {
        require(!edit->getTransport().isRecording(), String::fromUTF8("录音期间无法应用混音方案"));
        stopMixAudition();

        const auto reqId = p.hasProperty("jobId") ? stringField(p, "jobId") : String();
        auto* job = findCompletedMixJob(reqId);
        require(job && job->collected && (bool)job->result["ok"], String::fromUTF8("没有可应用的已完成智能混音方案"));

        const auto currentFp = computeMixSourceFingerprint(*this);
        const bool fpMatch = currentFp == job->mix->sourceFingerprint;
        const auto appFpIt = mixAssistant->appliedFingerprints.find(job->id);
        const auto appRevIt = mixAssistant->appliedRevisions.find(job->id);
        const bool alreadyApplied = appFpIt != mixAssistant->appliedFingerprints.end()
            && currentFp == appFpIt->second
            && (!fpMatch || (appRevIt != mixAssistant->appliedRevisions.end() && revision == appRevIt->second));
        require(!alreadyApplied,
                String::fromUTF8("该混音方案已经应用，请撤销或重新分析"));
        require(fpMatch,
                String::fromUTF8("工程已发生变更，混音方案已过期；请重新运行智能混音分析"));

        const auto plan = job->result["plan"];
        const auto* allChanges = plan["changes"].getArray();
        require(allChanges != nullptr && !allChanges->isEmpty(), String::fromUTF8("当前混音方案没有可应用的修改项"));

        std::set<String> selectedIds;
        const bool filterIds = p.hasProperty("changeIds") && !p["changeIds"].isVoid();
        if (filterIds) {
            const auto* arr = p["changeIds"].getArray();
            require(arr && !arr->isEmpty(), String::fromUTF8("请至少勾选一项要应用的混音建议"));
            for (const auto& item : *arr) {
                require(item.isString(), "changeIds must contain change ID strings");
                selectedIds.insert(item.toString());
            }
        }

        // Determine which groups have at least one selected parameter change
        std::set<String> groupsWithSelectedParams;
        for (const auto& ch : *allChanges) {
            const auto cid = ch["changeId"].toString();
            if (!filterIds || selectedIds.contains(cid)) {
                // A new return is created when any of its settings or sends is applied.
                if (ch["actionKind"].toString() == "plugin_param" || ch["actionKind"].toString() == "send_level")
                    groupsWithSelectedParams.insert(ch["groupId"].toString());
            }
        }

        std::vector<var> toApply;
        for (const auto& ch : *allChanges) {
            const auto cid = ch["changeId"].toString();
            const auto kind = ch["actionKind"].toString();
            const auto gid = ch["groupId"].toString();
            if (kind == "insert_builtin" || kind == "create_return") {
                if (groupsWithSelectedParams.contains(gid)) toApply.push_back(ch);
            } else if (!filterIds || selectedIds.contains(cid)) {
                toApply.push_back(ch);
            }
        }
        require(!toApply.empty(), String::fromUTF8("所选混音建议中没有有效的参数修改"));

        // Pre-validate every target track, return, and existing plugin before mutating state
        for (const auto& ch : toApply) {
            const auto tid = ch["trackId"].toString();
            const auto kind = ch["actionKind"].toString();
            if (tid.startsWith("new:")) {
                require(kind == "create_return" || kind == "plugin_param", "Unexpected change on a new return");
            } else if (tid != "master") {
                auto* tr = track(tid);
                if (kind == "insert_builtin")
                    require(!isFrozenTrack(*tr) && tr->pluginList.canInsertPlugin(),
                            String::fromUTF8("目标轨道已冻结或插槽已满: ") + tr->getName());
            } else if (kind == "insert_builtin") {
                require(edit->getMasterPluginList().canInsertPlugin(), String::fromUTF8("总输出母线插件插槽已满"));
            }
            if (kind == "send_level" && !ch["returnId"].toString().startsWith("new:")) {
                auto* ret = track(ch["returnId"].toString());
                require(isReturnTrack(*ret), String::fromUTF8("返回母线不存在: ") + ch["returnId"].toString());
            }
            if (kind == "plugin_param" && ch["deviceId"].toString().isNotEmpty()) {
                auto* plug = plugin(ch["deviceId"].toString());
                auto ap = plug->getAutomatableParameterByID(ch["parameterId"].toString());
                require(ap != nullptr, "Target plugin parameter missing");
                require(controllingMacro(*plug, ap->paramID).isEmpty(), String::fromUTF8("目标参数受轨道宏控制，无法直接覆写"));
            }
        }

        // Apply all selected changes inside Session::request's single Undo transaction!
        auto* undo = &edit->getUndoManager();
        beginParameterEdit(*edit, {}, nullptr);

        std::map<String, String> createdDevicesByGroup, createdReturns;
        Array<var> insertedDevices;
        int appliedCount = 0;

        for (const auto& ch : toApply) {
            const auto tid = ch["trackId"].toString();
            const auto kind = ch["actionKind"].toString();
            const auto gid = ch["groupId"].toString();
            const double afterVal = (double)ch["afterValue"];

            if (kind == "track_polarity") {
                auto* vol = tid == "master" ? edit->getMasterVolumePlugin().get() : track(tid)->getVolumePlugin();
                require(vol != nullptr, "Volume plugin unavailable");
                vol->polarity.setValue(afterVal >= 0.5, undo);
                ++appliedCount;
            } else if (kind == "track_gain") {
                auto* vol = tid == "master" ? edit->getMasterVolumePlugin().get() : track(tid)->getVolumePlugin();
                require(vol != nullptr, "Volume plugin unavailable");
                vol->setVolumeDb((float)juce::jlimit(-100.0, 12.0, afterVal));
                vol->state.setProperty("AFM_STATIC_VOLUME", vol->volParam->getCurrentExplicitValue(), undo);
                ++appliedCount;
            } else if (kind == "track_pan") {
                auto* vol = tid == "master" ? edit->getMasterVolumePlugin().get() : track(tid)->getVolumePlugin();
                require(vol != nullptr, "Volume plugin unavailable");
                vol->setPan((float)juce::jlimit(-1.0, 1.0, afterVal));
                vol->state.setProperty("AFM_STATIC_PAN", vol->panParam->getCurrentExplicitValue(), undo);
                ++appliedCount;
            } else if (kind == "send_level") {
                auto returnId = ch["returnId"].toString();
                if (returnId.startsWith("new:")) {
                    require(createdReturns.contains(returnId), "The new return for this send was not created");
                    returnId = createdReturns[returnId];
                }
                executeRouting("routing.send_set", object({
                    {"trackId", tid},
                    {"returnId", returnId},
                    {"db", juce::jlimit(-100.0, 6.0, afterVal)}
                }));
                ++appliedCount;
            } else if (kind == "create_return") {
                const auto created = execute("track.add", object({{"kind", "return"}, {"name", ch["trackName"].toString()}}));
                const auto returnId = created["trackId"].toString();
                createdReturns[tid] = returnId;
                auto inserted = executePlugins("plugin.builtin", object({{"trackId", returnId}, {"type", ch["deviceType"].toString()}}));
                createdDevicesByGroup[gid] = inserted["instanceId"].toString();
                insertedDevices.add(inserted);
                ++appliedCount;
            } else if (kind == "insert_builtin") {
                auto inserted = executePlugins("plugin.builtin", object({
                    {"trackId", tid},
                    {"type", ch["deviceType"].toString()}
                }));
                const auto instId = inserted["instanceId"].toString();
                createdDevicesByGroup[gid] = instId;
                insertedDevices.add(inserted);
            } else if (kind == "plugin_param") {
                const auto devId = ch["deviceId"].toString().isNotEmpty()
                    ? ch["deviceId"].toString()
                    : createdDevicesByGroup[gid];
                require(devId.isNotEmpty(), "Target device was not created for group " + gid);
                auto* plug = plugin(devId);
                auto ap = plug->getAutomatableParameterByID(ch["parameterId"].toString());
                require(ap != nullptr, "Parameter unavailable: " + ch["parameterId"].toString());
                const float norm = juce::jlimit(0.0f, 1.0f, ap->valueRange.convertTo0to1((float)afterVal));
                ap->parameterChangeGestureBegin();
                ap->setNormalisedParameter(norm, sendNotification);
                ap->parameterChangeGestureEnd();
                ++appliedCount;
            }
        }

        mixAssistant->appliedRevisions[job->id] = revision + 1;
        mixAssistant->appliedFingerprints[job->id] = computeMixSourceFingerprint(*this);
        return object({
            {"jobId", job->id},
            {"appliedChanges", appliedCount},
            {"insertedDevices", insertedDevices}
        });
    }

    throw std::runtime_error("Unknown mix assistant method: " + method.toStdString());
}

var runMixWorkerProcess(const File& configFile, const File& settingsDir) {
    Process::setPriority(Process::LowPriority);
    const auto started = std::chrono::steady_clock::now();
    const auto config = JSON::parse(configFile);
    const File cancelFile(config["cancelFile"].toString());
    const File progressFile(config["progressFile"].toString());

    double lastProg = -1.0;
    String lastMsg;
    auto publishProgress = [&](double value, const String& msg) {
        if (cancelFile.existsAsFile()) throw std::runtime_error("Mix analysis cancelled");
        value = std::max(lastProg, juce::jlimit(0.0, 1.0, value));
        if (value >= lastProg + 0.005 || value >= 1.0 || msg != lastMsg) {
            TemporaryFile tmp(progressFile);
            tmp.getFile().replaceWithText(JSON::toString(object({
                {"progress", value},
                {"message", msg},
                {"workerPid", (juce::int64)GetCurrentProcessId()}
            }), false));
            tmp.overwriteTargetFileWithTemporary();
            lastProg = value;
            lastMsg = msg;
        }
    };

    try {
        require(config.isObject(), "Invalid mix worker configuration");
        const File snapshotFile(config["snapshotFile"].toString());
        const File pluginsXmlFile(config["pluginsXmlFile"].toString());
        const File outputDir(config["outputDir"].toString());
        const double sampleRate = (double)config["sampleRate"];
        const double startSeconds = (double)config["startSeconds"];
        const double durationSeconds = (double)config["durationSeconds"];

        publishProgress(0.02, String::fromUTF8("正在启动离线渲染环境..."));

        const File isolatedSettings = settingsDir != File()
            ? settingsDir
            : outputDir.getChildFile("worker-settings");
        Session offlineSession(snapshotFile.getParentDirectory(), false, false, isolatedSettings);
        if (pluginsXmlFile.existsAsFile()) readWorkerPluginCatalog(offlineSession.engine, pluginsXmlFile);

        auto renderTarget = [&](const String& mode, const String& targetId, AudioBuffer<float>& outAudio) {
            if (cancelFile.existsAsFile()) throw std::runtime_error("Mix analysis cancelled");
            auto edit = te::loadEditFromFile(offlineSession.engine, snapshotFile, te::Edit::EditRole::forRendering);
            require(edit != nullptr, "Could not load mix render snapshot");
            te::Edit::UndoTransactionInhibitor inhibit(*edit);
            prepareTrackOutputs(*edit);
            refreshVcaControls(*edit);

            if (mode == "track_fx") {
                te::AudioTrack* target = nullptr;
                const auto tracks = te::getAudioTracks(*edit);
                for (auto* tr : tracks) if (tr->itemID.toString() == targetId) target = tr;
                require(target != nullptr, "Mix target track not found in snapshot: " + targetId);

                target->getOutput().setOutputToDefaultDevice(false);
                for (auto* tr : tracks) {
                    if (tr == target) tr->setMute(false);
                    tr->setSolo(false);
                }
                const auto plugs = target->pluginList.getPlugins();
                for (auto* plug : plugs) {
                    if (dynamic_cast<te::AuxSendPlugin*>(plug) || dynamic_cast<te::VolumeAndPanPlugin*>(plug)
                        || plug->state[te::IDs::type].toString() == "afm_vca_gain")
                        plug->deleteFromParent();
                }
                edit->ensureNumberOfAudioTracks(tracks.size() + 1);
                const auto allAfter = te::getAudioTracks(*edit);
                auto* sink = allAfter.getLast();
                sink->getVolumePlugin()->setSliderPos(0.0f);
                for (auto* tr : tracks)
                    if (tr != target && tr->getOutput().getDestinationTrack() == nullptr)
                        tr->getOutput().setOutputToTrack(sink);
                edit->dispatchPendingUpdatesSynchronously();
            } else if (mode == "master_pre_fader") {
                if (auto mv = edit->getMasterVolumePlugin()) {
                    mv->setVolumeDb(0.0f);
                    mv->setPan(0.0f);
                    mv->polarity.setValue(false, nullptr);
                }
            }

            edit->initialiseAllPlugins();
            const double waitStart = Time::getMillisecondCounterHiRes();
            for (;;) {
                bool busy = false;
                for (auto* p : te::getAllPlugins(*edit, true)) {
                    if (p->isInitialising() || (dynamic_cast<te::ExternalPlugin*>(p) && dynamic_cast<te::ExternalPlugin*>(p)->isInitialisingAsync()))
                        busy = true;
                }
                busy |= prepareOfflineAudioProxies(*edit);
                if (!busy) break;
                if (cancelFile.existsAsFile()) throw std::runtime_error("Mix analysis cancelled");
                require(Time::getMillisecondCounterHiRes() - waitStart < 60000.0, "Plugin or audio proxy initialization timed out");
                MessageManager::getInstance()->runDispatchLoopUntil(10);
            }

            for (auto* p : te::getAllPlugins(*edit, true)) {
                if (auto* ext = dynamic_cast<te::ExternalPlugin*>(p)) {
                    if (ext->getAudioPluginInstance() == nullptr) ext->setEnabled(false);
                    else applyNativeParameters(*ext, ext->state.getChildWithName("AFM_NATIVE_PARAMETERS"));
                }
            }
            for (auto* tr : te::getAudioTracks(*edit))
                for (const auto& at : automationTargets(*tr))
                    at.parameter->setAutomationReadEnabled(automationMode(*tr) != "off");

            const File tempWav = outputDir.getChildFile("tmp-" + mode + "-" + targetId + ".wav");
            tempWav.deleteFile();
            WavAudioFormat wav;
            te::Renderer::Parameters rParams(*edit);
            const bool preroll = (mode == "track_fx") && startSeconds > 0.0;
            rParams.destFile = tempWav;
            rParams.audioFormat = &wav;
            rParams.bitDepth = 32;
            rParams.sampleRateForAudio = sampleRate;
            rParams.blockSizeForAudio = kOfflineBlockSize;
            rParams.tracksToDo = te::toBitSet(te::getAllTracks(*edit));
            rParams.time = {te::TimePosition::fromSeconds(preroll ? 0.0 : startSeconds),
                            te::TimePosition::fromSeconds(startSeconds + durationSeconds)};
            rParams.usePlugins = true;
            rParams.useMasterPlugins = (mode != "track_fx");
            rParams.canRenderInMono = false;
            rParams.channelConfig = te::ChannelConfiguration::stereo();

            te::Renderer::RenderTask task("MixStem", rParams, nullptr, nullptr);
            while (task.runJob() == ThreadPoolJob::jobNeedsRunningAgain) {
                if (cancelFile.existsAsFile()) {
                    tempWav.deleteFile();
                    throw std::runtime_error("Mix analysis cancelled");
                }
            }
            require(task.errorMessage.isEmpty() && tempWav.existsAsFile(), "Offline mix render failed: " + task.errorMessage);

            double readSr = sampleRate;
            require(readStereoBuffer(tempWav, outAudio, readSr, preroll ? startSeconds : 0.0,
                                     preroll ? (startSeconds + durationSeconds) : -1.0, sampleRate),
                    "Could not decode rendered mix stem");
            tempWav.deleteFile();
            edit.reset();
            te::deleteQueuedPlugins();
        };

        const auto* trackSpecs = config["tracks"].getArray();
        require(trackSpecs != nullptr && !trackSpecs->isEmpty(), "No tracks in mix worker configuration");

        mix::MixSolveRequest solveReq;
        solveReq.sampleRate = sampleRate;
        solveReq.startSeconds = startSeconds;
        solveReq.projectRevision = config["projectRevision"].toString();
        solveReq.sourceFingerprint = config["sourceFingerprint"].toString();
        solveReq.referenceFingerprint = config["referenceFingerprint"].toString();
        solveReq.goal = mix::parseGoal(config["goal"].toString());
        solveReq.ceilingDbTp = (double)config["ceilingDbTp"];
        if ((bool)config["hasTargetLoudness"]) solveReq.targetLoudnessLufs = (double)config["targetLoudnessLufs"];
        solveReq.maxEvaluations = (int)config["maxEvaluations"];
        solveReq.seed = (uint32_t)(juce::int64)config["seed"];

        const int totalRenders = trackSpecs->size() + 1;
        int expectedFrames = std::max(1, (int)std::llround(durationSeconds * sampleRate));

        for (int i = 0; i < trackSpecs->size(); ++i) {
            const auto& ts = (*trackSpecs)[i];
            const auto tid = ts["trackId"].toString();
            const auto tname = ts["name"].toString();
            publishProgress(0.04 + 0.36 * ((double)i / (double)totalRenders),
                            String::fromUTF8("正在离线渲染分轨「") + tname + String::fromUTF8("」..."));

            mix::TrackSolveInput ti;
            ti.trackId = tid;
            ti.name = tname;
            ti.kind = ts["kind"].toString();
            ti.outputRoute = ts["outputRoute"].toString();
            ti.requestedRole = mix::parseRole(ts["requestedRole"].toString());
            ti.gainDb = (double)ts["gainDb"];
            ti.pan = (double)ts["pan"];
            ti.polarityInverted = (bool)ts["polarityInverted"];
            ti.gainAutomated = (bool)ts["gainAutomated"];
            ti.panAutomated = (bool)ts["panAutomated"];
            ti.frozen = (bool)ts["frozen"];
            ti.vcaControlled = (bool)ts["vcaControlled"];
            ti.canInsertPlugins = (bool)ts["canInsertPlugins"];
            ti.existingEqId = ts["existingEqId"].toString();
            ti.eqAutomatedOrMacro = (bool)ts["eqAutomatedOrMacro"];
            ti.existingGateId = ts["existingGateId"].toString();
            ti.gateAutomatedOrMacro = (bool)ts["gateAutomatedOrMacro"];
            ti.existingMultibandId = ts["existingMultibandId"].toString();
            ti.multibandAutomatedOrMacro = (bool)ts["multibandAutomatedOrMacro"];
            ti.existingSaturatorId = ts["existingSaturatorId"].toString();
            ti.saturatorAutomatedOrMacro = (bool)ts["saturatorAutomatedOrMacro"];
            ti.existingCompressorId = ts["existingCompressorId"].toString();
            ti.compressorAutomatedOrMacro = (bool)ts["compressorAutomatedOrMacro"];
            ti.existingDeesserId = ts["existingDeesserId"].toString();
            ti.deesserAutomatedOrMacro = (bool)ts["deesserAutomatedOrMacro"];

            if (const auto* sArr = ts["sends"].getArray()) {
                for (const auto& sv : *sArr) {
                    ti.sends.push_back({
                        sv["returnId"].toString(),
                        sv["returnName"].toString(),
                        (double)sv["db"],
                        (bool)sv["preFader"],
                        (bool)sv["enabled"],
                        (bool)sv["automated"],
                        (int)sv["sharedSenderCount"]
                    });
                }
            }

            renderTarget("track_fx", tid, ti.preFaderAudio);
            expectedFrames = std::max(expectedFrames, ti.preFaderAudio.getNumSamples());
            solveReq.tracks.push_back(std::move(ti));
        }

        publishProgress(0.40, String::fromUTF8("正在渲染当前母线混音与返回母线残差..."));
        AudioBuffer<float> masterPreFader;
        renderTarget("master_pre_fader", "master", masterPreFader);
        expectedFrames = std::max(expectedFrames, masterPreFader.getNumSamples());

        if (const auto* returns = config["returns"].getArray())
            for (const auto& r : *returns)
                solveReq.returns.push_back({r["returnId"].toString(), r["name"].toString(), (bool)r["reverb"], (bool)r["delay"]});
        const auto masterCfg = config["master"];
        solveReq.master.gainDb = (double)masterCfg["gainDb"];
        solveReq.master.gainAutomated = (bool)masterCfg["gainAutomated"];
        solveReq.master.canInsertPlugins = (bool)masterCfg["canInsertPlugins"];
        solveReq.master.existingLimiterId = masterCfg["existingLimiterId"].toString();

        // Pad all buffers to uniform expectedFrames and compute exact return/bus residual
        masterPreFader.setSize(2, expectedFrames, true, true, true);
        AudioBuffer<float> residual(2, expectedFrames);
        residual.makeCopyOf(masterPreFader);

        std::set<String> trackIdSet;
        for (const auto& t : solveReq.tracks) trackIdSet.insert(t.trackId);

        for (auto& t : solveReq.tracks) {
            t.preFaderAudio.setSize(2, expectedFrames, true, true, true);
            const bool directMaster = t.outputRoute.isEmpty() || t.outputRoute == "master" || !trackIdSet.contains(t.outputRoute);
            if (directMaster) {
                AudioBuffer<float> post;
                post.makeCopyOf(t.preFaderAudio);
                const float g = (t.gainDb <= -100.0 ? 0.0f : std::pow(10.0f, (float)(t.gainDb / 20.0)))
                              * (t.polarityInverted ? -1.0f : 1.0f);
                const float p = juce::jlimit(-1.0f, 1.0f, (float)t.pan);
                const float gl = g * (p <= 0.0f ? 1.0f : (1.0f - p));
                const float gr = g * (p >= 0.0f ? 1.0f : (1.0f + p));
                residual.addFrom(0, 0, post, 0, 0, expectedFrames, -gl);
                residual.addFrom(1, 0, post, 1, 0, expectedFrames, -gr);
            }
        }
        solveReq.master.residualAudio = std::move(residual);
        solveReq.master.currentMasterAudio = std::move(masterPreFader);

        // Optional reference audio
        const auto refPath = config["referencePath"].toString();
        if (refPath.isNotEmpty()) {
            double refSr = sampleRate;
            AudioBuffer<float> refBuf;
            require(readStereoBuffer(File(refPath), refBuf, refSr,
                                     (double)config["referenceFirstSeconds"],
                                     (double)config["referenceEndSeconds"], sampleRate),
                    "Could not decode reference audio");
            solveReq.hasReference = true;
            solveReq.referenceName = config["referenceName"].toString();
            solveReq.referenceAudio = std::move(refBuf);
            solveReq.referenceSampleRate = refSr;
        }

        const auto solved = mix::solveMixPlan(solveReq, [&](double p, const String& msg) {
            publishProgress(0.45 + 0.50 * p, msg);
        });
        solveReq.tracks.clear();
        solveReq.tracks.shrink_to_fit();
        solveReq.master.residualAudio.setSize(0, 0);
        solveReq.master.currentMasterAudio.setSize(0, 0);
        solveReq.referenceAudio.setSize(0, 0);

        publishProgress(0.97, String::fromUTF8("正在写入固定响度匹配 A/B 试听缓存..."));
        require(writeFloatWav(outputDir.getChildFile("before.wav"), solved.beforeMixAudio, sampleRate),
                "Cannot write before.wav preview");
        require(writeFloatWav(outputDir.getChildFile("after.wav"), solved.afterMixAudio, sampleRate),
                "Cannot write after.wav preview");
        if (solved.hasReference && solved.referenceMatchedAudio.getNumSamples() > 0)
            writeFloatWav(outputDir.getChildFile("reference.wav"), solved.referenceMatchedAudio, sampleRate);

        const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        auto planVar = mix::serializeMixPlan(solved);
        planVar.getDynamicObject()->setProperty("elapsedSeconds", elapsed);

        publishProgress(1.0, String::fromUTF8("智能混音与母带方案已生成"));
        return object({
            {"ok", true},
            {"jobId", config["jobId"]},
            {"elapsedSeconds", elapsed},
            {"plan", planVar}
        });
    } catch (const std::exception& e) {
        return object({
            {"ok", false},
            {"cancelled", cancelFile.existsAsFile()},
            {"error", String::fromUTF8(e.what())}
        });
    }
}

} // namespace afm
