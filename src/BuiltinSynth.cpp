#include "BuiltinSynth.h"
#include "Commands.h"
#include "SynthDSP.h"
#include <limits>
#include <thread>

namespace afm {
using namespace juce;
namespace {
class SynthPlugin final : public te::Plugin {
public:
    static constexpr auto xmlTypeName = synth::typeName;
    explicit SynthPlugin(te::PluginCreationInfo info) : Plugin(info) {
        const auto specs = synth::parameterSpecs();
        parameters.reserve(specs.size());
        for (const auto& spec : specs)
            parameters.emplace_back(*this, spec.id, Identifier(spec.id), String::fromUTF8(spec.name), spec.initial,
                NormalisableRange<float>(spec.minimum, spec.maximum, spec.step), [spec](float value) {
                    const auto options = StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "");
                    if (!options.isEmpty()) return options[jlimit(0, options.size() - 1, roundToInt(value))];
                    const auto unit = String::fromUTF8(spec.unit);
                    return String(value, spec.step >= 1 ? 0 : std::abs(value) >= 100 ? 0 : 2) + (unit.isEmpty() ? "" : " " + unit);
                });
        refreshTables();  // a loaded project may already carry custom wavetables
    }
    ~SynthPlugin() override {
        *alive = false;
        cancelMatch();
        notifyListenersOfDeletion();
        parameters.clear();
    }
    static Identifier tableKey(int oscillator) { return Identifier("AFM_WAVETABLE_" + String(oscillator)); }
    static Identifier curveKey(int lfo) { return Identifier("AFM_LFO_SHAPE_" + String(lfo)); }
    inline static const Identifier tuningKey{"AFM_TUNING"}, tuningRootKey{"AFM_TUNING_ROOT"}, tuningFrequencyKey{"AFM_TUNING_FREQUENCY"};
    inline static const Identifier fxOrderKey{"AFM_FX_ORDER"};
    static int packOrder(const synth::FxOrder& order) {
        int packed = 0;
        for (size_t i = 0; i < order.size(); ++i) packed |= order[i] << (4 * (int)i);
        return packed;
    }
    static synth::FxOrder unpackOrder(int packed) {
        synth::FxOrder order{};
        for (size_t i = 0; i < order.size(); ++i) order[i] = (packed >> (4 * (int)i)) & 15;
        return order;
    }
    synth::FxOrder fxOrder() const { return unpackOrder(fxOrderPacked.load(std::memory_order_relaxed)); }
    /** Writes every parameter that differs, as one undo step. */
    void applySettings(const synth::Settings& values, UndoManager* undo, const String& name) {
        if (undo) undo->beginNewTransaction(name);
        // Undo restores the stored values; this refresh makes the parameters follow them (as plugin.parameter_set does).
        beginParameterEdit(edit, {}, this);
        for (size_t i = 0; i < parameters.size() && i < values.size(); ++i)
            if (std::abs(parameters[i].getCurrentValue() - values[i]) > 1.0e-6f) parameters[i].setParameter(values[i], sendNotification);
    }
    synth::UserTables userTables() {
        const SpinLock::ScopedLockType guard(tableLock);
        return current;
    }
    // ---- sound matching (background thread; applied on the message thread) ----
    struct MatchJob {
        synth::MatchProgress progress;
        std::atomic<bool> finished{false};
        synth::MatchResult result;
        String error, source;
        bool applied = false;
    };
    static constexpr float noPreview = -1000;
    std::atomic<float> previewBend{noPreview}, previewWheel{noPreview};
    void cancelMatch() {
        if (matchJob) matchJob->progress.cancel.store(true);
        if (matcher.joinable()) matcher.join();
    }
    var matchStatus() const {
        if (!matchJob) return var();
        const auto& job = *matchJob;
        const bool done = job.finished.load();
        auto status = object({{"running", !done}, {"progress", job.progress.progress.load()},
            {"distance", job.progress.distance.load()}, {"source", job.source}, {"applied", job.applied}});
        auto* fields = status.getDynamicObject();
        if (done && job.error.isNotEmpty()) fields->setProperty("error", job.error);
        if (done && job.error.isEmpty()) {
            fields->setProperty("startDistance", job.result.startDistance);
            fields->setProperty("note", job.result.note);
            fields->setProperty("frequency", job.result.frequency);
            fields->setProperty("cents", job.result.cents);
            fields->setProperty("holdSeconds", job.result.holdSeconds);
            fields->setProperty("evaluations", job.result.evaluations);
            fields->setProperty("startedFrom", String::fromUTF8(job.result.seed.c_str()));
        }
        return status;
    }
    void startMatch(std::vector<float> mono, double rate, synth::MatchOptions options, String source, UndoManager* undo) {
        cancelMatch();
        auto job = std::make_shared<MatchJob>();
        job->source = source;
        matchJob = job;
        matcher = std::thread([this, job, mono = std::move(mono), rate, options, undo, token = alive] {
            try {
                job->result = synth::matchSound(mono.data(), (int)mono.size(), rate, options, &job->progress);
            } catch (const std::exception& error) {
                job->error = String::fromUTF8(error.what());
            }
            job->finished.store(true);
            if (job->error.isNotEmpty() || job->progress.cancel.load()) return;
            MessageManager::callAsync([this, job, undo, token] {
                if (!*token || matchJob != job) return;
                applySettings(job->result.settings, undo, String::fromUTF8("声音匹配"));
                job->applied = true;
            });
        });
    }
    std::shared_ptr<const synth::Tuning> currentTuning() {
        const SpinLock::ScopedLockType guard(tableLock);
        return tuning;
    }
    /** Parses stored breakpoints ("x,y,bend;x,y,bend;..."). */
    static std::shared_ptr<const synth::LfoCurve> parseCurve(const String& text) {
        std::vector<synth::CurvePoint> points;
        for (const auto& item : StringArray::fromTokens(text, ";", "")) {
            const auto parts = StringArray::fromTokens(item, ",", "");
            if (parts.size() != 3) return nullptr;
            points.push_back({parts[0].getFloatValue(), parts[1].getFloatValue(), parts[2].getFloatValue()});
        }
        try { return synth::LfoCurve::fromPoints(std::move(points)); } catch (const std::invalid_argument&) { return nullptr; }
    }
    static String formatCurve(const synth::LfoCurve& curve) {
        StringArray items;
        for (const auto& p : curve.points()) items.add(String(p.x, 6) + "," + String(p.y, 6) + "," + String(p.bend, 6));
        return items.joinIntoString(";");
    }
    std::shared_ptr<const synth::LfoCurve> lfoCurve(int index) {
        const SpinLock::ScopedLockType guard(tableLock);
        return curves[(size_t)index];
    }
    static Identifier tableNameKey(int oscillator) { return Identifier("AFM_WAVETABLE_NAME_" + String(oscillator)); }
    /** Message thread: decode stored tables whose text changed and hand them to the audio thread. */
    void refreshTables() {
        bool changed = false;
        for (int o = 0; o < synth::oscillators; ++o) {
            const auto stored = state[tableKey(o)].toString();
            if (stored == storedTables[(size_t)o]) continue;
            storedTables[(size_t)o] = stored;
            std::shared_ptr<const synth::UserWavetable> table;
            if (stored.isNotEmpty()) {
                MemoryOutputStream bytes;
                if (Base64::convertFromBase64(bytes, stored) && bytes.getDataSize() == (size_t)synth::tableFrames * synth::tableSize * 2) {
                    try {
                        table = synth::UserWavetable::decode(static_cast<const int16_t*>(bytes.getData()), bytes.getDataSize() / 2,
                            state[tableNameKey(o)].toString().toStdString());
                    } catch (const std::invalid_argument&) {}
                }
            }
            const SpinLock::ScopedLockType guard(tableLock);
            // Keep replaced tables alive here so the audio thread never frees one.
            retired.push_back(current[(size_t)o]);
            if (retired.size() > 12) retired.erase(retired.begin());
            current[(size_t)o] = std::move(table);
            changed = true;
        }
        for (int l = 0; l < synth::lfos; ++l) {
            const auto stored = state[curveKey(l)].toString();
            if (stored == storedCurves[(size_t)l]) continue;
            storedCurves[(size_t)l] = stored;
            auto curve = stored.isEmpty() ? nullptr : parseCurve(stored);
            const SpinLock::ScopedLockType guard(tableLock);
            retiredCurves.push_back(curves[(size_t)l]);
            if (retiredCurves.size() > 16) retiredCurves.erase(retiredCurves.begin());
            curves[(size_t)l] = std::move(curve);
            changed = true;
        }
        const auto tuningText = state[tuningKey].toString() + "|" + state[tuningRootKey].toString() + "|" + state[tuningFrequencyKey].toString();
        if (tuningText != storedTuning) {
            storedTuning = tuningText;
            std::shared_ptr<const synth::Tuning> next;
            if (state[tuningKey].toString().isNotEmpty()) {
                try {
                    next = synth::Tuning::fromScala(state[tuningKey].toString().toStdString(), (int)state.getProperty(tuningRootKey, 60),
                                                    (double)state.getProperty(tuningFrequencyKey, 261.6255653));
                } catch (const std::invalid_argument&) {}
            }
            const SpinLock::ScopedLockType guard(tableLock);
            retiredTunings.push_back(tuning);
            if (retiredTunings.size() > 8) retiredTunings.erase(retiredTunings.begin());
            tuning = std::move(next);
            changed = true;
        }
        synth::FxOrder order = synth::defaultFxOrder;
        synth::parseFxOrder(state[fxOrderKey].toString().toStdString(), order);
        fxOrderPacked.store(packOrder(order), std::memory_order_relaxed);
        if (changed) tablesDirty.store(true, std::memory_order_release);
    }
    std::shared_ptr<const synth::UserWavetable> userTable(int oscillator) {
        const SpinLock::ScopedLockType guard(tableLock);
        return current[(size_t)oscillator];
    }
    String getName() const override { return String::fromUTF8(synth::displayName); }
    String getPluginType() override { return xmlTypeName; }
    String getVendor() override { return "AI for Music"; }
    String getSelectableDescription() override { return getName(); }
    bool isSynth() override { return true; }
    bool takesMidiInput() override { return true; }
    bool takesAudioInput() override { return false; }
    bool producesAudioWhenNoAudioInput() override { return true; }
    bool canBeAddedToClip() override { return false; }
    int getNumOutputChannelsGivenInputs(int) override { return 2; }
    BusLayout getBusses() const override {
        BusLayout layout;
        layout.outputs.push_back(te::ChannelConfiguration::stereo());
        return layout;
    }
    void getChannelNames(StringArray* inputs, StringArray* outputs) override {
        if (inputs) inputs->clear();
        if (outputs) { outputs->clear(); outputs->add("L"); outputs->add("R"); }
    }
    double getTailLength() const override {
        const auto s = settings();
        double tail = s[(size_t)synth::env(0, synth::envRelease)] * .001;
        if (s[(size_t)synth::fx(synth::reverbOn)] >= .5f) tail += s[(size_t)synth::fx(synth::reverbDecay)] * 1.25;
        if (s[(size_t)synth::fx(synth::delayOn)] >= .5f) tail += 4;
        return tail;
    }
    synth::Settings settings() const noexcept {
        synth::Settings result{};
        for (size_t i = 0; i < parameters.size() && i < result.size(); ++i) result[i] = parameters[i].getCurrentValue();
        return result;
    }
    void initialise(const te::PluginInitialisationInfo& info) override {
        voiceEngine.prepare(info.sampleRate, std::max(16, info.blockSizeSamples));
        preparedRate.store(info.sampleRate, std::memory_order_relaxed);
    }
    void deinitialise() override {}
    void reset() override { resetPending.store(true, std::memory_order_relaxed); }
    void midiPanic() override { reset(); }
    void applyToBuffer(const te::PluginRenderContext& context) override {
        auto* buffer = context.destBuffer;
        if (!buffer || buffer->getNumChannels() == 0) return;
        if (resetPending.exchange(false, std::memory_order_relaxed)) voiceEngine.reset();
        if (tablesDirty.exchange(false, std::memory_order_acquire)) {
            const SpinLock::ScopedTryLockType guard(tableLock);
            if (guard.isLocked()) {
                for (int o = 0; o < synth::oscillators; ++o) voiceEngine.setUserTable(o, current[(size_t)o]);
                for (int l = 0; l < synth::lfos; ++l) voiceEngine.setLfoCurve(l, curves[(size_t)l]);
                voiceEngine.setTuning(tuning);
            } else tablesDirty.store(true, std::memory_order_release);
        }
        const auto s = settings();
        voiceEngine.setFxOrder(fxOrder());
        // On-screen pitch and mod wheels (plugin.synth_controls) act like MIDI channel 1.
        if (const auto bend = previewBend.exchange(noPreview, std::memory_order_relaxed); bend != noPreview) voiceEngine.pitchBend(bend, 1);
        if (const auto wheel = previewWheel.exchange(noPreview, std::memory_order_relaxed); wheel != noPreview) voiceEngine.modWheel(wheel);
        synth::SynthContext clock;
        const auto start = context.editTime.getStart();
        clock.bpm = edit.tempoSequence.getBpmAt(start);
        clock.beat = edit.tempoSequence.toBeats(start).inBeats();
        clock.playing = context.isPlaying;
        const auto first = context.bufferStartSample;
        auto* left = buffer->getWritePointer(0, first);
        auto* right = buffer->getNumChannels() > 1 ? buffer->getWritePointer(1, first) : nullptr;
        scratch.resize((size_t)context.bufferNumSamples);
        auto* rightOut = right ? right : scratch.data();
        auto* midi = context.bufferForMidiMessages;
        if (midi && midi->isAllNotesOff) voiceEngine.allNotesOff();
        int rendered = 0;
        const auto renderTo = [&](int at) {
            if (at <= rendered) return;
            auto segment = clock;
            segment.beat += rendered / preparedRate.load(std::memory_order_relaxed) * clock.bpm / 60.0;
            voiceEngine.render(left + rendered, rightOut + rendered, at - rendered, s, segment);
            rendered = at;
        };
        if (midi && midi->size() > 1) midi->sortByTimestamp();
        if (midi) for (const auto& message : *midi) {
            const auto at = jlimit(rendered, context.bufferNumSamples,
                roundToInt((message.getTimeStamp() - context.midiBufferOffset) * preparedRate.load(std::memory_order_relaxed)));
            renderTo(at);
            const auto channel = message.getChannel();
            if (message.isNoteOn()) voiceEngine.noteOn(message.getNoteNumber(), message.getFloatVelocity(), s, channel);
            else if (message.isNoteOff()) voiceEngine.noteOff(message.getNoteNumber(), s, channel);
            else if (message.isAllSoundOff()) voiceEngine.reset();
            else if (message.isAllNotesOff()) voiceEngine.allNotesOff();
            else if (message.isPitchWheel()) voiceEngine.pitchBend((message.getPitchWheelValue() - 8192) / 8192.0f, channel);
            else if (message.isController()) {
                const auto number = message.getControllerNumber();
                if (number == 1) voiceEngine.modWheel(message.getControllerValue() / 127.0f);
                else if (number == 64) voiceEngine.sustainPedal(message.getControllerValue() >= 64, s);
                else if (number == 74) voiceEngine.slide(message.getControllerValue() / 127.0f, channel);
                else if (number == 123) voiceEngine.allNotesOff();
            } else if (message.isChannelPressure()) voiceEngine.aftertouch(message.getChannelPressureValue() / 127.0f, channel);
            else if (message.isAftertouch()) voiceEngine.aftertouch(message.getAfterTouchValue() / 127.0f, channel);
        }
        renderTo(context.bufferNumSamples);
        if (!right) for (int i = 0; i < context.bufferNumSamples; ++i) left[i] = (left[i] + scratch[(size_t)i]) * .5f;
        // The newest output, mono, for the window's oscilloscope (statistics -> synth::scopeTrace).
        auto written = scopeWritten.load(std::memory_order_relaxed);
        for (int i = 0; i < context.bufferNumSamples; ++i, ++written)
            scopeRing[written & (scopeSize - 1)].store(right ? .5f * (left[i] + right[i]) : left[i], std::memory_order_relaxed);
        scopeWritten.store(written, std::memory_order_release);
        for (int c = 2; c < buffer->getNumChannels(); ++c) buffer->clear(c, first, context.bufferNumSamples);
        voices.store(voiceEngine.activeVoices(), std::memory_order_relaxed);
        peak.store(voiceEngine.peak(), std::memory_order_relaxed);
        const auto envelopes = voiceEngine.envelopeLevels();
        const auto lfoValues = voiceEngine.lfoValues(), lfoPhases = voiceEngine.lfoPhases();
        for (size_t i = 0; i < envelopes.size(); ++i) envelopeLevels[i].store(envelopes[i], std::memory_order_relaxed);
        for (size_t i = 0; i < lfoValues.size(); ++i) {
            lfoLevels[i].store(lfoValues[i], std::memory_order_relaxed);
            lfoPhase[i].store(lfoPhases[i], std::memory_order_relaxed);
        }
        const auto stages = voiceEngine.envelopeStages(), stageTimes = voiceEngine.envelopeTimes();
        for (size_t i = 0; i < stages.size(); ++i) {
            envelopeStage[i].store(stages[i], std::memory_order_relaxed);
            envelopeTime[i].store(stageTimes[i], std::memory_order_relaxed);
        }
        const auto positions = voiceEngine.oscillatorPositions();
        for (size_t i = 0; i < positions.size(); ++i) oscillatorPosition[i].store(positions[i], std::memory_order_relaxed);
        const auto cutoffs = voiceEngine.filterCutoffs();
        for (size_t i = 0; i < cutoffs.size(); ++i) filterCutoff[i].store(cutoffs[i], std::memory_order_relaxed);
        arpNote.store(voiceEngine.arpNote(), std::memory_order_relaxed);
    }
    void restorePluginStateFromValueTree(const ValueTree& source) override {
        for (auto& p : parameters) p.setFromValueTree(source);
        for (int o = 0; o < synth::oscillators; ++o) {
            state.setProperty(tableKey(o), source[tableKey(o)], nullptr);
            state.setProperty(tableNameKey(o), source[tableNameKey(o)], nullptr);
        }
        for (int l = 0; l < synth::lfos; ++l) state.setProperty(curveKey(l), source[curveKey(l)], nullptr);
        for (const auto& key : {tuningKey, tuningRootKey, tuningFrequencyKey, fxOrderKey}) state.setProperty(key, source[key], nullptr);
        refreshTables();
    }
    void valueTreeChanged() override {
        Plugin::valueTreeChanged();
        refreshTables();
    }
    var statistics(const var& request) {
        if (request.hasProperty("wavetable")) {
            const auto table = jlimit(0, synth::customTable, (int)request["wavetable"]);
            const auto oscillator = jlimit(0, synth::oscillators - 1, (int)request.getProperty("oscillator", 0));
            const auto user = table == synth::customTable ? userTable(oscillator) : nullptr;
            const auto frames = jlimit(2, synth::tableFrames, (int)request.getProperty("frames", 16));
            const auto points = jlimit(16, 512, (int)request.getProperty("points", 128));
            const auto& tables = synth::Wavetables::get();
            juce::Array<var> rows;
            for (int f = 0; f < frames; ++f) {
                juce::Array<var> row;
                const auto position = (float)f / (float)(frames - 1);
                for (int i = 0; i < points; ++i) {
                    const auto phase = (float)i / (float)points;
                    row.add(user ? user->read(position, 2, phase) : tables.read(table == synth::customTable ? 0 : table, position, 2, phase));
                }
                rows.add(row);
            }
            const auto name = user ? String::fromUTF8(user->name().c_str()) : String::fromUTF8(synth::Wavetables::name(table));
            return object({{"table", table}, {"oscillator", oscillator}, {"name", name}, {"custom", user != nullptr}, {"frames", rows}});
        }
        const auto s = settings();
        const bool light = (bool)request.getProperty("light", false);  // meter pushes skip the oscillator shapes
        juce::Array<var> shapes, envelopes, lfoValues, lfoPhases;
        juce::Array<var> userTables;
        for (int o = 0; o < synth::oscillators; ++o) {
            const auto user = userTable(o);
            userTables.add(user ? var(String::fromUTF8(user->name().c_str())) : var());
            if (light) continue;
            juce::Array<var> shape;
            for (const auto value : synth::oscillatorShape(s, o, 128, user.get())) shape.add(value);
            shapes.add(shape);
        }
        for (const auto& value : envelopeLevels) envelopes.add(value.load(std::memory_order_relaxed));
        juce::Array<var> scope;
        double scopeHz = 0;
        {
            std::vector<float> recent(scopeSpan);
            const auto end = scopeWritten.load(std::memory_order_acquire);
            for (uint32_t i = 0; i < (uint32_t)scopeSpan; ++i)
                recent[i] = scopeRing[(end - (uint32_t)scopeSpan + i) & (scopeSize - 1)].load(std::memory_order_relaxed);
            const auto trace = synth::scopeTrace(recent.data(), scopeSpan, preparedRate.load(std::memory_order_relaxed), 192);
            for (const auto value : trace.values) scope.add(std::round((double)value * 1000.0) / 1000.0);  // 3 decimals (in double, so JSON prints them short)
            scopeHz = std::round((double)trace.hz * 10.0) / 10.0;
        }
        for (size_t i = 0; i < lfoLevels.size(); ++i) {
            lfoValues.add(lfoLevels[i].load(std::memory_order_relaxed));
            lfoPhases.add(lfoPhase[i].load(std::memory_order_relaxed));
        }
        // What the newest voice is doing, so the displays follow the keys being played (with or without the transport).
        juce::Array<var> stages, stageTimes, positions, cutoffs;
        for (size_t i = 0; i < envelopeStage.size(); ++i) {
            stages.add(roundToInt(envelopeStage[i].load(std::memory_order_relaxed)));
            stageTimes.add(std::round((double)envelopeTime[i].load(std::memory_order_relaxed) * 1000.0) / 1000.0);
        }
        for (const auto& value : oscillatorPosition) positions.add(std::round((double)value.load(std::memory_order_relaxed) * 1000.0) / 1000.0);
        for (const auto& value : filterCutoff) cutoffs.add(std::round((double)value.load(std::memory_order_relaxed)));
        return object({{"instanceId", itemID.toString()}, {"type", getPluginType()}, {"sampleRate", preparedRate.load(std::memory_order_relaxed)},
            {"latencySamples", 0}, {"voices", voices.load(std::memory_order_relaxed)}, {"peak", peak.load(std::memory_order_relaxed)},
            {"envelopes", envelopes}, {"lfos", lfoValues}, {"lfoPhases", lfoPhases}, {"oscillatorShapes", shapes},
            {"scope", scope}, {"scopeHz", scopeHz}, {"envelopeStages", stages}, {"envelopeTimes", stageTimes},
            {"oscillatorPositions", positions}, {"filterCutoffs", cutoffs}, {"arpNote", arpNote.load(std::memory_order_relaxed)},
            {"userTables", userTables}, {"fxOrder", [this] {
                juce::Array<var> ids;
                for (const auto unit : fxOrder()) ids.add(String(synth::fxUnitId(unit)));
                return ids;
            }()}, {"match", matchStatus()}, {"tuning", [this] {
                const auto current = currentTuning();
                return current ? object({{"name", String::fromUTF8(current->name().c_str())}, {"degrees", current->degrees()},
                    {"rootNote", (int)state.getProperty(tuningRootKey, 60)},
                    {"rootFrequency", (double)state.getProperty(tuningFrequencyKey, 261.6255653)}}) : var();
            }()}, {"lfoCurves", [this] {
                juce::Array<var> rows;
                for (int l = 0; l < synth::lfos; ++l) {
                    const auto curve = lfoCurve(l);
                    if (!curve) { rows.add(var()); continue; }
                    juce::Array<var> points;
                    for (const auto& p : curve->points()) points.add(juce::Array<var>{p.x, p.y, p.bend});
                    rows.add(points);
                }
                return rows;
            }()}});
    }
private:
    std::vector<te::ParameterWithStateValue> parameters;
    synth::SynthEngine voiceEngine;
    std::vector<float> scratch;
    std::atomic<double> preparedRate{48000};
    std::atomic<bool> resetPending{false};
    std::atomic<int> voices{0};
    std::atomic<float> peak{0};
    std::array<std::atomic<float>, synth::envelopes> envelopeLevels{};
    std::array<std::atomic<float>, synth::lfos> lfoLevels{}, lfoPhase{};
    std::array<std::atomic<float>, synth::envelopes> envelopeStage{}, envelopeTime{};
    std::array<std::atomic<float>, synth::oscillators> oscillatorPosition{};
    std::array<std::atomic<float>, synth::filters> filterCutoff{};
    std::atomic<int> arpNote{-1};
    static constexpr uint32_t scopeSize = 8192;  // power of two: the write index wraps with a mask
    static constexpr int scopeSpan = 4096;       // newest samples handed to scopeTrace (it uses ~43 ms of them)
    std::array<std::atomic<float>, scopeSize> scopeRing{};
    std::atomic<uint32_t> scopeWritten{0};
    synth::UserTables current;
    std::vector<std::shared_ptr<const synth::UserWavetable>> retired;
    std::array<String, synth::oscillators> storedTables;
    synth::LfoCurves curves;
    std::vector<std::shared_ptr<const synth::LfoCurve>> retiredCurves;
    std::array<String, synth::lfos> storedCurves;
    std::shared_ptr<const synth::Tuning> tuning;
    std::vector<std::shared_ptr<const synth::Tuning>> retiredTunings;
    String storedTuning;
    SpinLock tableLock;
    std::atomic<bool> tablesDirty{false};
    std::atomic<int> fxOrderPacked{packOrder(synth::defaultFxOrder)};
    std::shared_ptr<MatchJob> matchJob;
    std::thread matcher;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
};
}

void registerBuiltinSynth(te::Engine& engine) {
    synth::Wavetables::get();  // build the shared tables off the audio thread
    engine.getPluginManager().createBuiltInType<SynthPlugin>();
}
bool isBuiltinSynth(const te::Plugin& plugin) { return dynamic_cast<const SynthPlugin*>(&plugin) != nullptr; }
bool isBuiltinSynthType(const String& type) { return type == synth::typeName; }
var builtinSynthStatistics(te::Plugin& plugin, const var& request) {
    auto* instance = dynamic_cast<SynthPlugin*>(&plugin);
    require(instance != nullptr, "Choose an AI for Music synthesizer");
    return instance->statistics(request);
}
var builtinSynthWavetable(te::Plugin& plugin, const var& p, UndoManager* undo) {
    auto* instance = dynamic_cast<SynthPlugin*>(&plugin);
    require(instance != nullptr, "Choose an AI for Music synthesizer");
    const auto which = p["oscillator"];
    const auto oscillator = which.isString() ? String("abc").indexOf(which.toString().toLowerCase()) : (int)which;
    require(isPositiveAndBelow(oscillator, synth::oscillators) && (!which.isString() || which.toString().length() == 1),
        "oscillator must be a, b or c (or 0..2)");
    const auto action = p.getProperty("action", "set").toString();
    const auto key = SynthPlugin::tableKey(oscillator), nameKey = SynthPlugin::tableNameKey(oscillator);
    if (action == "clear") {
        instance->state.removeProperty(key, undo);
        instance->state.removeProperty(nameKey, undo);
        return object({{"oscillator", oscillator}, {"cleared", true}});
    }
    const auto matrix = [](const var& rows, const char* field) {
        std::vector<std::vector<float>> result;
        if (rows.isVoid()) return result;
        require(rows.isArray(), String(field) + " must be an array of arrays");
        for (const auto& row : *rows.getArray()) {
            require(row.isArray(), String(field) + " must be an array of arrays");
            std::vector<float> values;
            for (const auto& v : *row.getArray()) {
                require(v.isDouble() || v.isInt() || v.isInt64(), String(field) + " values must be numbers");
                values.push_back((float)(double)v);
            }
            result.push_back(std::move(values));
        }
        return result;
    };
    std::shared_ptr<const synth::UserWavetable> table;
    auto report = object({});
    String name = p.getProperty("name", "").toString().trim().substring(0, 64);
    try {
        if (action == "import") {
            const auto path = stringField(p, "path");
            require(File::isAbsolutePath(path), "Use an absolute audio path");
            const File file(path);
            std::unique_ptr<AudioFormatReader> reader(te::AudioFileUtils::createReaderFor(instance->engine, file));
            require(reader && reader->numChannels >= 1 && reader->sampleRate >= 8000 && reader->sampleRate <= 192000
                && reader->lengthInSamples >= 64 && reader->lengthInSamples <= (int64)(reader->sampleRate * 60),
                "Choose an audio file from 64 samples to 60 seconds long");
            AudioBuffer<float> audio((int)reader->numChannels, (int)reader->lengthInSamples);
            require(reader->read(&audio, 0, audio.getNumSamples(), 0, true, true), "Could not decode the audio");
            std::vector<float> mono((size_t)audio.getNumSamples());
            for (int c = 0; c < audio.getNumChannels(); ++c)
                for (int i = 0; i < audio.getNumSamples(); ++i) mono[(size_t)i] += audio.getSample(c, i) / (float)audio.getNumChannels();
            const auto mode = p.getProperty("mode", "pitched").toString();
            require(mode == "pitched" || mode == "windows", "mode must be pitched or windows");
            synth::UserWavetable::AudioReport info;
            if (name.isEmpty()) name = file.getFileNameWithoutExtension().substring(0, 64);
            table = synth::UserWavetable::fromAudio(mono.data(), (int)mono.size(), reader->sampleRate,
                mode == "windows" ? synth::UserWavetable::Import::windows : synth::UserWavetable::Import::pitched,
                p.hasProperty("windowSamples") ? integerField(p, "windowSamples", 16, 65536) : 0,
                p.hasProperty("frequency") ? numberField(p, "frequency", 1, 20000) : 0.0, name.toStdString(), &info);
            report = object({{"mode", mode}, {"detectedFrequency", info.frequency}, {"confidence", info.confidence},
                {"windowSamples", info.windowSamples}, {"fellBackToWindows", info.fellBack}});
        } else {
            require(action == "set", "action must be import, set or clear");
            const auto cycles = matrix(p["cycles"], "cycles");
            const auto harmonics = matrix(p["harmonics"], "harmonics");
            require(cycles.empty() != harmonics.empty(), "Supply exactly one of cycles or harmonics");
            if (name.isEmpty()) name = cycles.empty() ? "harmonics" : "cycles";
            table = cycles.empty() ? synth::UserWavetable::fromHarmonics(harmonics, matrix(p["phases"], "phases"), name.toStdString())
                                   : synth::UserWavetable::fromCycles(cycles, name.toStdString());
        }
    } catch (const std::invalid_argument& error) {
        require(false, String(error.what()));
    }
    const auto encoded = table->encode();
    instance->state.setProperty(nameKey, name, undo);
    instance->state.setProperty(key, Base64::toBase64(encoded.data(), encoded.size() * sizeof(int16_t)), undo);
    if ((bool)p.getProperty("select", true))
        if (auto parameter = instance->getAutomatableParameterByID(String("abc").substring(oscillator, oscillator + 1) + ".table"))
            parameter->setParameter((float)synth::customTable, sendNotification);
    report.getDynamicObject()->setProperty("oscillator", oscillator);
    report.getDynamicObject()->setProperty("name", name);
    report.getDynamicObject()->setProperty("frames", synth::tableFrames);
    return report;
}

var builtinSynthLfoShape(te::Plugin& plugin, const var& p, UndoManager* undo) {
    auto* instance = dynamic_cast<SynthPlugin*>(&plugin);
    require(instance != nullptr, "Choose an AI for Music synthesizer");
    const auto lfo = integerField(p, "lfo", 1, synth::lfos) - 1;
    const auto key = SynthPlugin::curveKey(lfo);
    if ((bool)p.getProperty("clear", false)) {
        instance->state.removeProperty(key, undo);
        return object({{"lfo", lfo + 1}, {"cleared", true}});
    }
    std::shared_ptr<const synth::LfoCurve> curve;
    try {
        require(p.hasProperty("points") != p.hasProperty("steps"), "Supply exactly one of points or steps");
        if (p.hasProperty("steps")) {
            require(p["steps"].isArray(), "steps must be an array");
            std::vector<float> steps;
            for (const auto& v : *p["steps"].getArray()) steps.push_back((float)(double)v);
            curve = synth::LfoCurve::fromSteps(steps, p.hasProperty("glide") ? (float)numberField(p, "glide", 0, 1) : 0.0f);
        } else {
            require(p["points"].isArray(), "points must be an array of [x, y, bend]");
            std::vector<synth::CurvePoint> points;
            for (const auto& row : *p["points"].getArray()) {
                const auto* values = row.getArray();
                require(values && (values->size() == 2 || values->size() == 3), "Each point is [x, y] or [x, y, bend]");
                points.push_back({(float)(double)(*values)[0], (float)(double)(*values)[1], values->size() == 3 ? (float)(double)(*values)[2] : 0.0f});
            }
            curve = synth::LfoCurve::fromPoints(std::move(points));
        }
    } catch (const std::invalid_argument& error) {
        require(false, String(error.what()));
    }
    instance->state.setProperty(key, SynthPlugin::formatCurve(*curve), undo);
    if ((bool)p.getProperty("select", true))
        if (auto parameter = instance->getAutomatableParameterByID("lfo" + String(lfo + 1) + ".shape"))
            parameter->setParameter((float)synth::customLfoShape, sendNotification);
    return object({{"lfo", lfo + 1}, {"points", (int)curve->points().size()}});
}

var builtinSynthTuning(te::Plugin& plugin, const var& p, UndoManager* undo) {
    auto* instance = dynamic_cast<SynthPlugin*>(&plugin);
    require(instance != nullptr, "Choose an AI for Music synthesizer");
    if ((bool)p.getProperty("clear", false)) {
        for (const auto& key : {SynthPlugin::tuningKey, SynthPlugin::tuningRootKey, SynthPlugin::tuningFrequencyKey})
            instance->state.removeProperty(key, undo);
        return object({{"cleared", true}});
    }
    const auto root = p.hasProperty("rootNote") ? integerField(p, "rootNote", 0, 127) : 60;
    const auto frequency = p.hasProperty("rootFrequency") ? numberField(p, "rootFrequency", 1, 20000) : 261.6255653;
    const int sources = (int)p.hasProperty("scala") + (int)p.hasProperty("path") + (int)p.hasProperty("edo");
    require(sources == 1, "Supply exactly one of scala, path or edo");
    String text;
    std::shared_ptr<const synth::Tuning> tuning;
    try {
        if (p.hasProperty("edo")) {
            tuning = synth::Tuning::equal(integerField(p, "edo", 1, 1024), p.hasProperty("period") ? numberField(p, "period", 1.0001, 16) : 2.0,
                                          root, frequency);
            const auto divisions = (int)p["edo"];
            const auto period = p.hasProperty("period") ? (double)p["period"] : 2.0;
            text = String::fromUTF8(tuning->name().c_str()) + "\n" + String(divisions) + "\n";
            for (int k = 1; k <= divisions; ++k) text += String(1200.0 * std::log2(period) * k / divisions, 6) + "\n";
        } else {
            if (p.hasProperty("path")) {
                const File file(stringField(p, "path"));
                require(File::isAbsolutePath(stringField(p, "path")) && file.existsAsFile() && file.getSize() <= 256 * 1024,
                    "Choose a Scala .scl file of up to 256 KiB");
                text = file.loadFileAsString();
            } else text = stringField(p, "scala");
            require(text.length() <= 256 * 1024, "Scala text is too long");
            tuning = synth::Tuning::fromScala(text.toStdString(), root, frequency);
        }
    } catch (const std::invalid_argument& error) {
        require(false, String(error.what()));
    }
    instance->state.setProperty(SynthPlugin::tuningRootKey, root, undo);
    instance->state.setProperty(SynthPlugin::tuningFrequencyKey, frequency, undo);
    instance->state.setProperty(SynthPlugin::tuningKey, text, undo);
    return object({{"name", String::fromUTF8(tuning->name().c_str())}, {"degrees", tuning->degrees()}, {"rootNote", root},
        {"rootFrequency", frequency}, {"note69Hz", 440.0 * std::exp2((tuning->pitch(69) - 69) / 12.0)}});
}

var builtinSynthFxOrder(te::Plugin& plugin, const var& p, UndoManager* undo) {
    auto* instance = dynamic_cast<SynthPlugin*>(&plugin);
    require(instance != nullptr, "Choose an AI for Music synthesizer");
    if ((bool)p.getProperty("reset", false)) instance->state.removeProperty(SynthPlugin::fxOrderKey, undo);
    else {
        const auto order = p["order"];
        StringArray ids;
        if (order.isArray()) for (const auto& item : *order.getArray()) ids.add(item.toString().trim());
        else ids = StringArray::fromTokens(order.toString(), ",", "");
        synth::FxOrder parsed{};
        require(synth::parseFxOrder(ids.joinIntoString(",").toStdString(), parsed),
            "order must list dist, comp, eq, chorus, phaser, delay and reverb once each");
        instance->state.setProperty(SynthPlugin::fxOrderKey, String(synth::formatFxOrder(parsed)), undo);
    }
    juce::Array<var> result;
    for (const auto unit : instance->fxOrder()) result.add(String(synth::fxUnitId(unit)));
    return object({{"order", result}});
}

var builtinSynthControls(te::Plugin& plugin, const var& p) {
    auto* instance = dynamic_cast<SynthPlugin*>(&plugin);
    require(instance != nullptr, "Choose an AI for Music synthesizer");
    require(p.hasProperty("bend") || p.hasProperty("modWheel"), "Supply bend (-1..1) and/or modWheel (0..1)");
    if (p.hasProperty("bend")) instance->previewBend.store((float)numberField(p, "bend", -1, 1), std::memory_order_relaxed);
    if (p.hasProperty("modWheel")) instance->previewWheel.store((float)numberField(p, "modWheel", 0, 1), std::memory_order_relaxed);
    return object({{"ok", true}});
}

var builtinSynthRandomize(te::Plugin& plugin, const var& p, UndoManager* undo) {
    auto* instance = dynamic_cast<SynthPlugin*>(&plugin);
    require(instance != nullptr, "Choose an AI for Music synthesizer");
    synth::RandomOptions options;
    options.amount = p.hasProperty("amount") ? (float)numberField(p, "amount", 0, 1) : 1.0f;
    options.seed = p.hasProperty("seed") ? (uint32_t)integerField(p, "seed", 1, std::numeric_limits<int>::max())
                                         : (uint32_t)Random::getSystemRandom().nextInt(std::numeric_limits<int>::max()) | 1u;
    const auto style = p.getProperty("style", "any").toString();
    const std::pair<const char*, synth::RandomStyle> styles[]{{"any", synth::RandomStyle::any}, {"bass", synth::RandomStyle::bass},
        {"lead", synth::RandomStyle::lead}, {"pad", synth::RandomStyle::pad}, {"pluck", synth::RandomStyle::pluck},
        {"keys", synth::RandomStyle::keys}, {"fx", synth::RandomStyle::fx}};
    bool known = false;
    for (const auto& [name, value] : styles) if (style == name) { options.style = value; known = true; }
    require(known, "style must be any, bass, lead, pad, pluck, keys or fx");
    if (p.hasProperty("groups")) {
        require(p["groups"].isArray(), "groups must be an array");
        const std::pair<const char*, unsigned> groups[]{{"osc", synth::groupOsc}, {"filter", synth::groupFilter}, {"env", synth::groupEnv},
            {"lfo", synth::groupLfo}, {"matrix", synth::groupMatrix}, {"fx", synth::groupFx}, {"voice", synth::groupVoice}};
        options.groups = 0;
        for (const auto& item : *p["groups"].getArray()) {
            bool found = false;
            for (const auto& [name, bit] : groups) if (item.toString() == name) { options.groups |= bit; found = true; }
            require(found, "groups are osc, filter, env, lfo, matrix, fx and voice");
        }
        require(options.groups != 0, "Choose at least one group");
    }
    const auto tables = instance->userTables();
    const auto next = synth::randomize(instance->settings(), options, &tables);
    instance->applySettings(next, undo, String::fromUTF8("随机音色"));
    return object({{"seed", (int)options.seed}, {"style", style}, {"amount", options.amount},
        {"master", next[synth::master]}});
}

var builtinSynthMatch(te::Plugin& plugin, const var& p, UndoManager* undo) {
    auto* instance = dynamic_cast<SynthPlugin*>(&plugin);
    require(instance != nullptr, "Choose an AI for Music synthesizer");
    const auto action = p.getProperty("action", "start").toString();
    if (action == "status") return instance->matchStatus();
    if (action == "cancel") { instance->cancelMatch(); return instance->matchStatus(); }
    require(action == "start", "action must be start, status or cancel");
    const auto path = stringField(p, "path");
    require(File::isAbsolutePath(path), "Use an absolute audio path");
    const File file(path);
    std::unique_ptr<AudioFormatReader> reader(te::AudioFileUtils::createReaderFor(instance->engine, file));
    require(reader && reader->numChannels >= 1 && reader->sampleRate >= 8000 && reader->sampleRate <= 192000
        && reader->lengthInSamples >= (int64)(reader->sampleRate * .2), "Choose an audio file of at least 0.2 seconds");
    synth::MatchOptions options;
    options.maxSeconds = p.hasProperty("seconds") ? numberField(p, "seconds", .3, 6) : 3.0;
    options.evaluations = p.hasProperty("evaluations") ? integerField(p, "evaluations", 16, 6000) : 2000;
    if (p.hasProperty("note")) options.note = integerField(p, "note", 0, 127);
    if (p.hasProperty("seed")) options.seed = (uint32_t)integerField(p, "seed", 1, std::numeric_limits<int>::max());
    const auto length = (int)std::min<int64>(reader->lengthInSamples, (int64)(reader->sampleRate * (options.maxSeconds + 1)));
    AudioBuffer<float> audio((int)reader->numChannels, length);
    require(reader->read(&audio, 0, length, 0, true, true), "Could not decode the audio");
    std::vector<float> mono((size_t)length);
    for (int c = 0; c < audio.getNumChannels(); ++c)
        for (int i = 0; i < length; ++i) mono[(size_t)i] += audio.getSample(c, i) / (float)audio.getNumChannels();
    instance->startMatch(std::move(mono), reader->sampleRate, options, file.getFileName(), undo);
    return instance->matchStatus();
}

void addBuiltinSynthParameterMetadata(te::Plugin& plugin, const String& id, DynamicObject& row) {
    if (!isBuiltinSynth(plugin)) return;
    const auto index = synth::parameterIndex(id.toStdString());
    if (index < 0) return;
    const auto& spec = synth::parameterSpecs()[(size_t)index];
    row.setProperty("minimum", spec.minimum); row.setProperty("maximum", spec.maximum);
    row.setProperty("defaultValue", spec.initial); row.setProperty("step", spec.step);
    row.setProperty("unit", spec.unit);
    juce::Array<var> options;
    for (const auto& option : StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "")) options.add(option);
    row.setProperty("choices", options);
}
}
