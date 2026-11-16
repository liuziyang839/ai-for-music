#include "MidiMapping.h"
#include "Commands.h"
#include "TrackMacros.h"
#include "ProjectRecovery.h"
#include "AutomationModes.h"
#include "MidiControllers.h"
#include "RealtimeLatencyProbe.h"
#include "VcaControls.h"
#include <array>
#include <optional>

namespace afm {
using namespace juce;
namespace {
constexpr int maxMappings = 1024, queueSize = 8192;
const Identifier mapsType("AFM_MIDI_MAPS"), rowType("MAP");
constexpr auto globalsKey = "AFM_MIDI_GLOBAL_MAPS";
double nowMs() { return Time::getMillisecondCounterHiRes(); }
var clone(const var& v) { return JSON::parse(JSON::toString(v, true)); }
bool oneOf(const String& value, std::initializer_list<const char*> choices) {
    for (auto choice : choices) if (value == choice) return true;
    return false;
}
String choice(const var& p, const char* key, const char* fallback, std::initializer_list<const char*> choices) {
    const auto value = p.hasProperty(key) ? stringField(p, key) : String(fallback);
    require(oneOf(value, choices), String::fromUTF8("无效的 MIDI 映射选项：") + key);
    return value;
}
bool optionalBool(const var& p, const char* key, bool fallback) { return p.hasProperty(key) ? boolField(p, key) : fallback; }
bool buttonTarget(const String& method) {
    return oneOf(method, {"track.mute", "track.solo", "track.arm", "track.select", "transport.play", "transport.stop",
        "transport.toggle", "transport.record", "transport.loop", "transport.metronome", "transport.seek", "marker.jump"});
}
var validateTarget(const var& target) {
    require(target.isObject() && target["params"].isObject(), "target requires method and params");
    const auto method = stringField(target, "method");
    const auto p = target["params"];
    require(buttonTarget(method) || oneOf(method, {"track.gain", "track.pan", "vca.gain", "routing.send_set", "cue.send_set",
        "plugin.parameter_set", "macro.set", "focus.macro", "focus.gain", "focus.pan", "focus.send", "focus.plugin", "bank.gain"}), "Unsupported MIDI target");
    if (method == "bank.gain") integerField(p, "index", 0, 7);
    else if (method.startsWith("focus.")) {
        if (method == "focus.macro" || method == "focus.plugin" || method == "focus.send")
            integerField(p, "index", 0, method == "focus.send" ? 1 : 7);
    } else if (method.startsWith("track.") || method == "macro.set" || method == "routing.send_set" || method == "cue.send_set") {
        stringField(p, "trackId");
        if (method == "macro.set") stringField(p, "macroId");
        if (method == "routing.send_set") stringField(p, "returnId");
        if (method == "cue.send_set") {
            stringField(p, "cueId");
            if (p.hasProperty("parameter")) {
                const auto param = stringField(p, "parameter");
                require(param == "db" || param == "pan", "Cue send MIDI parameter must be db or pan");
            }
        }
    } else if (method == "vca.gain") stringField(p, "vcaId");
    else if (method == "plugin.parameter_set") { stringField(p, "instanceId"); stringField(p, "parameterId"); }
    else if (method == "marker.jump") stringField(p, "markerId");
    else if (method == "transport.seek") numberField(p, "beat", 0, 1000000);
    return clone(target);
}
var validateSource(const var& p) {
    require(p.isObject(), "source must be an object");
    const auto type = choice(p, "type", "cc", {"cc", "cc14", "nrpn", "pitch", "pressure", "note"});
    const auto device = p.hasProperty("device") ? stringField(p, "device") : String("*");
    require(device.length() <= 256, "MIDI device ID too long");
    const int channel = p.hasProperty("channel") ? integerField(p, "channel", 1, 16) : 1;
    const int number = type == "pitch" || type == "pressure" ? 0 : integerField(p, "number", 0, type == "nrpn" ? 16383 : type == "cc14" ? 31 : 127);
    const auto encoding = choice(p, "encoding", "absolute", {"absolute", "twos_complement", "offset_64", "sign_magnitude"});
    require(type == "cc" || encoding == "absolute", "Relative encoding requires 7-bit CC");
    return object({{"type", type}, {"device", device}, {"channel", channel}, {"number", number}, {"encoding", encoding}});
}
var validateRow(const var& p, String id = {}) {
    require(p.isObject(), "mapping must be an object");
    const auto target = validateTarget(p["target"]);
    const auto method = target["method"].toString();
    const bool cuePan = method == "cue.send_set" && target["params"]["parameter"].toString() == "pan";
    const bool gain = method.contains("gain") || method == "routing.send_set" || (method == "cue.send_set" && !cuePan);
    const bool pan = method.contains("pan") || cuePan;
    double low = gain ? -60 : pan ? -1 : 0, high = gain ? 6 : 1;
    if (p.hasProperty("min")) low = numberField(p, "min", gain ? -100 : pan ? -1 : 0, gain ? 12 : 1);
    if (p.hasProperty("max")) high = numberField(p, "max", gain ? -100 : pan ? -1 : 0, gain ? 12 : 1);
    require(low < high, "Mapping min must be less than max; use invert to reverse");
    require(method != "routing.send_set" || high <= 6, "Send maximum is +6 dB");
    if (id.isEmpty()) id = Uuid().toString();
    const auto name = p.hasProperty("name") ? stringField(p, "name").substring(0, 128) : method;
    return object({{"id", id}, {"name", name}, {"source", validateSource(p["source"])}, {"target", target},
        {"scope", choice(p, "scope", "project", {"project", "global"})}, {"min", low}, {"max", high},
        {"takeover", choice(p, "takeover", "pickup", {"pickup", "jump", "scaling"})},
        {"buttonMode", choice(p, "buttonMode", "toggle", {"toggle", "momentary", "trigger"})},
        {"curve", choice(p, "curve", "linear", {"linear", "log"})}, {"invert", optionalBool(p, "invert", false)},
        {"forward", optionalBool(p, "forward", false)}, {"enabled", optionalBool(p, "enabled", true)},
        {"timeoutMs", p.hasProperty("timeoutMs") ? integerField(p, "timeoutMs", 50, 5000) : 500}});
}
bool sourcesOverlap(const var& a, const var& b) {
    return a["type"] == b["type"] && a["channel"] == b["channel"] && a["number"] == b["number"]
        && (a["device"] == b["device"] || a["device"].toString() == "*" || b["device"].toString() == "*");
}
}

struct MidiMapping::Impl {
    Session& session;
    MidiMapping& owner;
    SpinLock lock;
    struct Row {
        var config, target;
        std::optional<Session::LiveGesture> resolved;
        std::unique_ptr<te::AutomatableParameter::ScopedActiveParameter> activeProcessor;
        String error, gesture;
        bool missing = false, conflict = false, acquired = false, pressed = false;
        int direction = 0;
        std::optional<double> hardware;
        double anchorHardware = 0, anchorValue = 0, lastValue = 0, lastChange = 0;
        bool realtimeActive = false;
        bool touchDown = false;
        double realtimeValue = 0;
    };
    std::vector<Row> rows;
    Array<var> globals;
    Array<var> runtimeMappings;
    String focusTrack, focusPlugin;
    int bankOffset = 0, selectionSerial = 0;
    uint64_t generation = 0;
    struct Channel {
        std::array<int, 32> msb{};
        uint32_t seenMsb = 0;
        int nrpnMsb = -1, nrpnLsb = -1, dataMsb = -1;
    };
    struct Port { String id; std::array<Channel, 16> channels; bool enabled = true; };
    std::vector<Port> ports;
    struct Event { uint64_t generation; int row, raw, resolution; double stamp, seconds, value = 0; int phase = 0; };
    std::array<Event, queueSize> events{};
    int read = 0, write = 0;
    uint64_t dropped = 0, received = 0, forwarded = 0;
    double maxDispatchMicros = 0;
    struct Learning {
        bool active = false;
        var options;
        String device, type;
        int channel = 0, number = 0, count = 0;
        std::array<int, 256> values{};
        double last = 0;
    } learning;
    String learnedId, learnError;
    bool test = false, latencyTest = false, draining = false;
    std::atomic<bool> inputWork{false};
    struct TestEvent { String device; MidiMessage message; int64 due; double wall = 0; };
    std::deque<TestEvent> testEvents;
    std::deque<TestEvent> testForward;
    int64 testFrame = 0;
    MidiBuffer filtered;
    struct TestMidiThread final : Thread {
        Impl& state;
        explicit TestMidiThread(Impl& s) : Thread("Test MIDI input"), state(s) {}
        void run() override {
            while (!threadShouldExit()) {
                std::optional<TestEvent> next;
                {
                    const SpinLock::ScopedLockType guard(state.lock);
                    if (!state.testEvents.empty() && state.testEvents.front().wall <= nowMs()) {
                        next = std::move(state.testEvents.front()); state.testEvents.pop_front();
                    }
                }
                if (!next) { wait(1); continue; }
                if (!state.owner.input(next->device, next->message, true)) {
                    const SpinLock::ScopedLockType guard(state.lock);
                    if (state.testForward.size() < 8192) state.testForward.push_back(std::move(*next));
                    else ++state.dropped;
                }
            }
        }
    };
    std::unique_ptr<TestMidiThread> testThread;
    std::unique_ptr<RealtimeLatencyProbe> latencyProbe;

    Impl(Session& s, MidiMapping& o) : session(s), owner(o) {
        const auto stored = JSON::parse(s.engine.getPropertyStorage().getPropertiesFile().getValue(globalsKey, "[]"));
        if (auto* list = stored.getArray()) for (const auto& item : *list) {
            try { if (globals.size() < maxMappings) globals.add(validateRow(item, item["id"].toString())); }
            catch (const std::exception&) {} // A corrupt preference cannot prevent host startup.
        }
    }
    double normalized(const Row& r, double value) const {
        if ((bool)r.config["nativeFader"]) return jlimit(0.0, 1.0, (double)te::decibelsToVolumeFaderPosition((float)value));
        double n = jlimit(0.0, 1.0, (value - (double)r.config["min"]) / ((double)r.config["max"] - (double)r.config["min"]));
        if (r.config["curve"].toString() == "log") n = std::log1p(n * 9) / std::log(10.0);
        return (bool)r.config["invert"] ? 1 - n : n;
    }
    double mapped(const Row& r, double value) const {
        if ((bool)r.config["nativeFader"]) return te::volumeFaderPositionToDB((float)value);
        double n = jlimit(0.0, 1.0, (bool)r.config["invert"] ? 1 - value : value);
        if (r.config["curve"].toString() == "log") n = (std::pow(10.0, n) - 1) / 9;
        return (double)r.config["min"] + n * ((double)r.config["max"] - (double)r.config["min"]);
    }
    double current(const Row& r) const {
        const auto& g = *r.resolved;
        const auto value = g.parameter->getCurrentValue();
        return g.field == "normalized" ? g.parameter->valueRange.convertTo0to1(value)
            : g.field == "pan" ? value : te::volumeFaderPositionToDB(value);
    }
    var resolveFocus(const var& target) {
        const auto method = target["method"].toString();
        if (method == "bank.gain") {
            const auto tracks = session.midiControllers->bankTracks();
            const int index = bankOffset + (int)target["params"]["index"];
            require(index < tracks.size(), "Bank track unavailable");
            return object({{"method", "track.gain"}, {"params", object({{"trackId", tracks[index]->itemID.toString()}})}});
        }
        if (!method.startsWith("focus.")) return target;
        const int index = target["params"]["index"];
        if (method == "focus.plugin") {
            auto* plugin = session.plugin(focusPlugin);
            const auto parameters = plugin->getAutomatableParameters();
            require(index < parameters.size(), "Selected plugin parameter unavailable");
            return object({{"method", "plugin.parameter_set"}, {"params", object({{"instanceId", focusPlugin}, {"parameterId", parameters[index]->paramID}})}});
        }
        auto* track = session.track(focusTrack);
        if (method == "focus.macro") {
            const auto macros = trackMacros(*track);
            require(index < macros.size(), "Selected track macro unavailable");
            return object({{"method", "macro.set"}, {"params", object({{"trackId", focusTrack}, {"macroId", macros[index]->paramID}})}});
        }
        if (method == "focus.send") {
            const auto sends = sendSnapshot(*track);
            require(index < sends.size(), "Selected track send unavailable");
            return object({{"method", "routing.send_set"}, {"params", object({{"trackId", focusTrack}, {"returnId", sends[index]["returnId"]}})}});
        }
        return object({{"method", method == "focus.pan" ? "track.pan" : "track.gain"}, {"params", object({{"trackId", focusTrack}})}});
    }
    void close(Row& r, bool cancel = false, bool release = true) {
        if (r.gesture.isEmpty()) return;
        double lastChange;
        { const SpinLock::ScopedLockType guard(lock); lastChange = r.lastChange; }
        if (session.liveGestures.contains(r.gesture)) {
            session.executeLiveParameter(object({{"gestureId", r.gesture}, {"phase", cancel ? "cancel" : "end"}, {"value", r.lastValue}}));
            if (!cancel) {
                ++session.revision;
                session.syncHeaderDirty = true;
                if (session.recovery) session.recovery->edited = true;
            }
        }
        r.gesture.clear();
        if (r.resolved && release) {
            bool released = false;
            {
                const SpinLock::ScopedLockType guard(lock);
                if (r.lastChange == lastChange) {
                    r.realtimeActive = false;
                    r.resolved->parameter->setRealtimeLiveParameter(0, false);
                    released = true;
                }
            }
            if (released) r.resolved->parameter->updateToFollowCurve(session.edit->getTransport().getPosition());
        }
    }
    void persistGlobals() {
        auto& storage = session.engine.getPropertyStorage();
        storage.getPropertiesFile().setValue(globalsKey, JSON::toString(globals, true));
        require(storage.getPropertiesFile().saveIfNeeded(), "Could not save global MIDI mappings");
    }
    void saveRow(const var& value, bool remove = false) {
        const auto id = value["id"].toString();
        bool globalChanged = false;
        for (int i = globals.size(); --i >= 0;) if (globals[i]["id"].toString() == id) { globals.remove(i); globalChanged = true; }
        auto tree = session.edit->state.getChildWithName(mapsType);
        auto old = tree.getChildWithProperty("id", id);
        if (old.isValid()) tree.removeChild(old, &session.edit->getUndoManager());
        if (!remove) {
            if (value["scope"].toString() == "global") { globals.add(value); globalChanged = true; }
            else {
                tree = session.edit->state.getOrCreateChildWithName(mapsType, &session.edit->getUndoManager());
                auto child = te::createValueTree(rowType, "id", id, "json", JSON::toString(value, true));
                tree.addChild(child, -1, &session.edit->getUndoManager());
            }
        }
        if (globalChanged) persistGlobals();
    }
    void enqueue(int row, int raw, int resolution, int phase = 0) {
        const int next = (write + 1) % queueSize;
        if (next == read) { ++dropped; return; }
        Event event{generation, row, raw, resolution, nowMs(), te::AutomatableParameter::nativeEdit
            ? te::AutomatableParameter::nativeEdit->seconds : session.automationModes ? session.automationModes->clockPosition() : 0};
        event.phase = phase;
        auto& r = rows[(size_t)row];
        if (phase != 0) { r.touchDown = phase == 1; r.lastChange = event.stamp; }
        else if (!buttonTarget(r.target["method"].toString()) && !accept(r, event)) return;
        events[(size_t)write] = event;
        write = next;
    }
    bool parse(const String& device, const MidiMessage& m, bool enabled) {
        if (!enabled || m.getChannel() < 1 || m.getChannel() > 16) return false;
        const SpinLock::ScopedLockType guard(lock);
        if (rows.empty() && !learning.active) return false;
        auto port = std::find_if(ports.begin(), ports.end(), [&](auto& p) { return p.id == device; });
        if (port == ports.end() || !port->enabled) return false;
        ++received;
        auto& ch = port->channels[(size_t)(m.getChannel() - 1)];
        const bool cc = m.isController();
        const int number = cc ? m.getControllerNumber() : m.isNoteOnOrOff() ? m.getNoteNumber() : 0;
        const int raw = cc ? m.getControllerValue() : m.isPitchWheel() ? m.getPitchWheelValue()
            : m.isChannelPressure() ? m.getChannelPressureValue() : m.isNoteOn() ? (int)m.getVelocity() : 0;
        if (cc) {
            if (number < 32) { ch.msb[(size_t)number] = raw; ch.seenMsb |= 1u << number; }
            if (number == 99) { ch.nrpnMsb = raw; ch.dataMsb = -1; }
            if (number == 98) { ch.nrpnLsb = raw; ch.dataMsb = -1; }
            if (number == 101 || number == 100) { ch.nrpnMsb = ch.nrpnLsb = -1; }
            if (number == 6) ch.dataMsb = raw;
        }
        if (learning.active && (cc || m.isPitchWheel() || m.isChannelPressure() || m.isNoteOnOrOff())) {
            auto& l = learning;
            if (l.device.isEmpty()) {
                if (m.isNoteOff()) return true;
                l.device = device; l.channel = m.getChannel(); l.number = number;
                l.type = cc ? "cc" : m.isPitchWheel() ? "pitch" : m.isChannelPressure() ? "pressure" : "note";
            }
            if (l.device == device && l.channel == m.getChannel()) {
                if (cc && ch.nrpnMsb >= 0 && ch.nrpnLsb >= 0 && (number == 6 || number == 38)) {
                    l.type = "nrpn"; l.number = ch.nrpnMsb * 128 + ch.nrpnLsb;
                } else if (cc && l.type == "cc" && l.number < 32 && number == l.number + 32) l.type = "cc14";
                if ((cc && number == l.number) || l.type != "cc") {
                    if (l.count < (int)l.values.size()) l.values[(size_t)l.count++] = raw;
                    l.last = nowMs();
                } else if (cc && (number == 98 || number == 99)) l.last = nowMs();
            }
            return true;
        }
        // Resolve project priority for this actual port, including wildcard globals.
        bool consumed = false;
        std::array<int, 8> selected{}; int selectedCount = 0;
        for (int i = 0; i < (int)rows.size(); ++i) {
            const auto& config = rows[(size_t)i].config;
            if (!(bool)config["enabled"]) continue;
            const auto source = config["source"];
            if (source["device"].toString() != "*" && source["device"].toString() != device) continue;
            if (config.hasProperty("touchNote") && m.getChannel() == 1 && m.isNoteOnOrOff() && number == (int)config["touchNote"]) {
                const bool down = m.isNoteOn() && raw > 0;
                if (rows[(size_t)i].touchDown != down) enqueue(i, raw, 127, down ? 1 : 2);
                consumed = true; continue;
            }
            if ((int)source["channel"] != m.getChannel()) continue;
            const auto type = source["type"].toString();
            const int wanted = source["number"];
            bool match = false, emit = true;
            int value = raw, resolution = 127;
            if (type == "cc") match = cc && number == wanted;
            else if (type == "note") match = m.isNoteOnOrOff() && number == wanted;
            else if (type == "pitch") { match = m.isPitchWheel(); resolution = 16383; }
            else if (type == "pressure") match = m.isChannelPressure();
            else if (type == "cc14" && cc) {
                match = number == wanted || number == wanted + 32;
                emit = number == wanted + 32 && (ch.seenMsb & (1u << wanted));
                value = ch.msb[(size_t)wanted] * 128 + raw; resolution = 16383;
            } else if (type == "nrpn" && cc) {
                const bool parameter = ch.nrpnMsb >= 0 && ch.nrpnLsb >= 0 && ch.nrpnMsb * 128 + ch.nrpnLsb == wanted;
                match = number == 99 || number == 98 || (parameter && (number == 6 || number == 38));
                emit = parameter && number == 38 && ch.dataMsb >= 0;
                value = ch.dataMsb * 128 + raw; resolution = 16383;
            }
            if (!match) continue;
            bool shadowed = false;
            for (int j = 0; j < selectedCount; ++j)
                if (sourcesOverlap(source, rows[(size_t)selected[(size_t)j]].config["source"])) shadowed = true;
            if (shadowed) continue;
            if (selectedCount < (int)selected.size()) selected[(size_t)selectedCount++] = i;
            consumed |= !(bool)config["forward"];
            if (emit && (!config.hasProperty("touchNote") || rows[(size_t)i].touchDown)) enqueue(i, value, resolution);
        }
        if (!consumed) ++forwarded;
        return consumed;
    }
    void apply(Row& r, const Event& event) {
        if (r.missing || !(bool)r.config["enabled"]) return;
        const auto method = r.target["method"].toString();
        if (buttonTarget(method)) {
            const bool down = event.raw > 0;
            const auto mode = r.config["buttonMode"].toString();
            if (r.pressed == down) return;
            r.pressed = down;
            if (mode != "momentary" && !down) return;
            auto args = clone(r.target["params"]);
            bool value = down;
            if (mode == "toggle") {
                if (method.startsWith("track.")) {
                    auto* track = session.track(args["trackId"].toString());
                    value = method == "track.mute" ? !track->isMuted(false) : method == "track.solo" ? !track->isSolo(false) : !(bool)track->state["AFM_ARMED"];
                } else if (method == "transport.loop") value = !session.edit->getTransport().looping.get();
                else if (method == "transport.metronome") value = !(bool)session.edit->state.getChildWithName(te::IDs::CLICKTRACK)[te::IDs::active];
            }
            if (method == "track.select") { focusTrack = args["trackId"].toString(); ++selectionSerial; owner.refresh(); return; }
            if (method == "track.mute" || method == "track.solo" || method == "track.arm" || method == "transport.loop" || method == "transport.metronome")
                args.getDynamicObject()->setProperty("enabled", value);
            auto& undo = session.edit->getUndoManager();
            undo.beginNewTransaction("MIDI " + method);
            session.execute(method, args);
            undo.beginNewTransaction();
            ++session.revision;
            session.syncHeaderDirty = true;
            if (session.recovery) session.recovery->edited = true;
            return;
        }
        if (!r.resolved) return;
        const ScopedValueSetter<std::optional<te::AutomatableParameter::NativeEdit>> sourceTime(
            te::AutomatableParameter::nativeEdit, te::AutomatableParameter::NativeEdit{event.seconds, true, false});
        if (event.phase == 2) { close(r); return; }
        const auto value = event.value;
        if (r.gesture.isEmpty()) {
            r.gesture = "midi-" + r.config["id"].toString();
            try { session.executeLiveParameter(object({{"gestureId", r.gesture}, {"phase", "begin"}, {"target", r.target}}), &*r.resolved); }
            catch (...) { r.gesture.clear(); throw; }
            r.lastValue = current(r);
        }
        if (event.phase == 1) return;
        session.executeLiveParameter(object({{"gestureId", r.gesture}, {"phase", "update"}, {"value", value}}));
        r.lastValue = value;
    }
    // Runs under the input lock: cached target/range only, no edit writes or
    // plugin calls. The audio graph reads the published atomic override.
    bool accept(Row& r, Event& event) {
        if (r.missing || !r.resolved) return false;
        double next = (double)event.raw / event.resolution;
        const auto encoding = r.config["source"]["encoding"].toString();
        if (encoding != "absolute") {
            const int raw = event.raw;
            const int delta = encoding == "twos_complement" ? (raw < 64 ? raw : raw - 128)
                : encoding == "offset_64" ? raw - 64 : (raw & 64) ? -(raw & 63) : raw & 63;
            if (!delta) return false;
            next = jlimit(0.0, 1.0, normalized(r, r.realtimeActive ? r.realtimeValue : current(r)) + delta / 127.0);
            r.acquired = true;
        } else {
            const auto policy = r.config["takeover"].toString();
            const auto value = normalized(r, current(r));
            // A software/automation move after release re-arms pickup.
            if (policy == "pickup" && !r.realtimeActive && r.hardware && std::abs(value - *r.hardware) > 1.5 / event.resolution) r.acquired = false;
            if (!r.acquired && policy == "pickup") {
                const bool crossed = r.hardware && (next - value) * (*r.hardware - value) <= 0;
                if (!crossed && std::abs(next - value) > 1.0 / event.resolution) {
                    r.hardware = next; r.direction = next < value ? 1 : -1; return false;
                }
            }
            if (!r.hardware || (!r.acquired && policy == "scaling")) { r.anchorHardware = next; r.anchorValue = value; }
            r.hardware = next;
            r.acquired = true; r.direction = 0;
            if (policy == "scaling") next = next >= r.anchorHardware
                ? r.anchorValue + (next - r.anchorHardware) * (1 - r.anchorValue) / std::max(1e-9, 1 - r.anchorHardware)
                : r.anchorValue + (next - r.anchorHardware) * r.anchorValue / std::max(1e-9, r.anchorHardware);
        }
        const auto value = mapped(r, next);
        auto& g = *r.resolved;
        const float native = g.field == "normalized" ? g.parameter->valueRange.convertFrom0to1((float)value)
            : g.field == "pan" ? (float)value : te::decibelsToVolumeFaderPosition((float)value);
        RealtimeLatencyProbe::publish(*g.parameter, native, value, RealtimeLatencyProbe::midiIngressTicks, true);
        if (std::abs(value - (r.realtimeActive ? r.realtimeValue : current(r))) < 1e-8) return false;
        g.parameter->setRealtimeLiveParameter(native, true);
        r.realtimeValue = event.value = value;
        r.realtimeActive = true; r.lastChange = event.stamp;
        return true;
    }
};

MidiMapping::MidiMapping(Session& s) : impl(std::make_unique<Impl>(s, *this)) {}
MidiMapping::~MidiMapping() {
    stopTimer();
    detach(true);
}
bool MidiMapping::testing() const { return impl->test; }
bool MidiMapping::hasInputWork() const { return impl->inputWork.load(); }
bool MidiMapping::inputEnabled(const String& device) const {
    const SpinLock::ScopedLockType guard(impl->lock);
    for (const auto& port : impl->ports) if (port.id == device) return port.enabled;
    return false;
}
bool MidiMapping::replayInput(const String& device, const MidiMessage& message, double seconds) {
    const ScopedValueSetter<std::optional<te::AutomatableParameter::NativeEdit>> sourceTime(
        te::AutomatableParameter::nativeEdit, te::AutomatableParameter::NativeEdit{seconds, true, false});
    return impl->parse(device, message, true);
}
void MidiMapping::setRuntimeMappings(const Array<var>& values) {
    require(values.size() <= 512, "Controller mapping limit reached");
    Array<var> rows;
    for (const auto& value : values) {
        auto row = validateRow(value, value["id"].toString());
        row.getDynamicObject()->setProperty("runtime", true);
        for (auto key : {"touchNote", "nativeFader"}) if (value.hasProperty(key)) row.getDynamicObject()->setProperty(key, value[key]);
        rows.add(row);
    }
    impl->runtimeMappings = std::move(rows);
    refresh();
}
void MidiMapping::setBankOffset(int value) { impl->bankOffset = value; }
var MidiMapping::focus() const { return object({{"trackId", impl->focusTrack}, {"instanceId", impl->focusPlugin}, {"selectionSerial", impl->selectionSerial}}); }
void MidiMapping::enableTest() {
#if !AFM_ENABLE_MIDI_TESTS
    require(false, "This build does not enable MIDI test injection");
#endif
    impl->test = true;
    refresh();
    impl->testThread = std::make_unique<Impl::TestMidiThread>(*impl);
    impl->testThread->startThread();
    startTimer(1);
}
void MidiMapping::enableLatencyTest() { impl->latencyTest = true; }
void MidiMapping::clearLatencyObservation() { impl->latencyProbe.reset(); }
void MidiMapping::detach(bool stopInput) {
    if (!impl) return;
    if (stopInput && impl->testThread) {
        impl->testThread->signalThreadShouldExit(); impl->testThread->notify(); impl->testThread->stopThread(-1);
        impl->testThread.reset();
    }
    if (stopInput && impl->session.midiControllers) impl->session.midiControllers->detach();
    std::vector<Impl::Row> old;
    {
        const SpinLock::ScopedLockType guard(impl->lock);
        ++impl->generation; old.swap(impl->rows); impl->read = impl->write = 0;
        impl->inputWork.store(false);
        for (auto& row : old) if (row.resolved) row.resolved->parameter->setRealtimeLiveParameter(0, false);
        impl->testEvents.clear(); impl->testForward.clear();
        impl->learning = {}; impl->focusTrack.clear(); impl->focusPlugin.clear();
    }
    for (auto& row : old) impl->close(row, false, false);
}
void MidiMapping::refresh() {
    auto& s = impl->session;
    if (!s.edit) return;
    std::vector<Impl::Row> rows;
    const auto add = [&](var config) {
        Impl::Row row; row.config = config;
        try {
            row.target = impl->resolveFocus(config["target"]);
            if (buttonTarget(row.target["method"].toString())) {
                const auto args = row.target["params"];
                if (row.target["method"].toString().startsWith("track.")) s.track(args["trackId"].toString());
                if (row.target["method"].toString() == "marker.jump") songMarker(*s.edit, args["markerId"].toString());
            } else {
                row.resolved = s.resolveLiveTarget(row.target);
                // A parameter without an automation curve otherwise never
                // enters Tracktion's per-block source update list. Register on
                // the message thread, before any input callback can publish.
                row.activeProcessor = std::make_unique<te::AutomatableParameter::ScopedActiveParameter>(*row.resolved->parameter);
            }
        } catch (const std::exception& e) { row.missing = true; row.error = String::fromUTF8(e.what()); }
        rows.push_back(std::move(row));
    };
    for (const auto& config : impl->runtimeMappings) add(config);
    const auto limit = maxMappings + rows.size();
    for (const auto& child : s.edit->state.getChildWithName(mapsType)) {
        try { if (rows.size() < limit) add(validateRow(JSON::parse(child["json"].toString()), child["id"].toString())); }
        catch (const std::exception&) {}
    }
    for (const auto& config : impl->globals) if (rows.size() < limit) add(config);
    for (size_t i = 0; i < rows.size(); ++i) for (size_t j = i + 1; j < rows.size(); ++j)
        if ((bool)rows[i].config["enabled"] && (bool)rows[j].config["enabled"] && sourcesOverlap(rows[i].config["source"], rows[j].config["source"]))
            rows[i].conflict = rows[j].conflict = true;
    {
        const SpinLock::ScopedLockType guard(impl->lock);
        for (auto& row : impl->rows) if (row.resolved) row.resolved->parameter->setRealtimeLiveParameter(0, false);
        ++impl->generation; impl->rows.swap(rows); impl->read = impl->write = 0;
        impl->inputWork.store(!impl->rows.empty() || impl->learning.active);
    }
    for (auto& row : rows) impl->close(row, false, false);
    refreshInputs();
    if (!impl->rows.empty() || impl->test || impl->learning.active) startTimer(1); else stopTimer();
}
void MidiMapping::refreshInputs() {
    std::vector<std::pair<String, bool>> connected;
    if (impl->test) for (int i = 1; i <= 4; ++i) connected.emplace_back("test:" + String(i), true);
    for (auto device : impl->session.engine.getDeviceManager().getMidiInDevices())
        if (!device->isTrackDevice() && connected.size() < 64) connected.emplace_back(device->getDeviceID(), device->isEnabled());
    const SpinLock::ScopedLockType guard(impl->lock);
    std::vector<Impl::Port> ports;
    for (const auto& [id, enabled] : connected) {
        auto found = std::find_if(impl->ports.begin(), impl->ports.end(), [&](auto& p) { return p.id == id; });
        if (found != impl->ports.end()) ports.push_back(*found); else ports.push_back({id});
        ports.back().enabled = enabled;
    }
    impl->ports = std::move(ports);
}
bool MidiMapping::input(const String& device, const MidiMessage& message, bool enabled) {
    const ScopedValueSetter<int64> stamp(RealtimeLatencyProbe::midiIngressTicks,
        RealtimeLatencyProbe::enabled() ? Time::getHighResolutionTicks() : 0);
    if (impl->test && device == "MIDI Input") return false; // Already filtered on the test MIDI callback.
    if (enabled && impl->session.midiControllers && impl->session.midiControllers->input(device, message)) return true;
    return impl->parse(device, message, enabled);
}
void MidiMapping::processTestInput(MidiBuffer& buffer) {
    if (!impl->test) return;
    impl->filtered.clear();
    for (const auto event : buffer) if (!input("test:1", event.getMessage(), true)) impl->filtered.addEvent(event.getMessage(), event.samplePosition);
    std::deque<Impl::TestEvent> due;
    {
        const SpinLock::ScopedLockType guard(impl->lock);
        while (!impl->testForward.empty()) {
            due.push_back(std::move(impl->testForward.front())); impl->testForward.pop_front();
        }
    }
    for (const auto& event : due)
        impl->filtered.addEvent(event.message, jlimit(0, 479, (int)(event.due - impl->testFrame)));
    buffer.swapWith(impl->filtered);
    { const SpinLock::ScopedLockType guard(impl->lock); impl->testFrame += 480; }
}
void MidiMapping::drain() {
    const juce::MessageManager::ScopedTaskObservation task("midi.drain");
    auto& state = *impl;
    if (state.draining || !state.session.edit) return;
    const ScopedValueSetter<bool> draining(state.draining, true);
    std::array<Impl::Event, 512> batch;
    int count = 0;
    {
        const SpinLock::ScopedLockType guard(state.lock);
        while (state.read != state.write && count < (int)batch.size()) {
            batch[(size_t)count++] = state.events[(size_t)state.read]; state.read = (state.read + 1) % queueSize;
        }
    }
    for (int i = 0; i < count; ++i) {
        const auto& event = batch[(size_t)i];
        if (event.generation != state.generation || event.row >= (int)state.rows.size()) continue;
        auto& row = state.rows[(size_t)event.row];
        const auto started = nowMs();
        try { state.apply(row, event); }
        catch (const std::exception& e) { row.error = String::fromUTF8(e.what()); if (row.gesture.isNotEmpty()) state.close(row, true); }
        state.maxDispatchMicros = std::max(state.maxDispatchMicros, (nowMs() - started) * 1000.0);
    }
    if (state.session.midiControllers) state.session.midiControllers->drain();
    for (auto& row : state.rows) if (row.gesture.isNotEmpty() && !row.config.hasProperty("touchNote")) {
        bool expired;
        { const SpinLock::ScopedLockType guard(state.lock); expired = nowMs() - row.lastChange >= (int)row.config["timeoutMs"]; }
        if (expired) state.close(row);
    }
    Impl::Learning learned;
    {
        const SpinLock::ScopedLockType guard(state.lock);
        if (state.learning.active && state.learning.count > 0 && nowMs() - state.learning.last >= 250) {
            learned = state.learning; state.learning = {};
        }
    }
    if (learned.active) {
        auto options = clone(learned.options);
        String encoding = "absolute";
        if (learned.type == "cc" && learned.count >= 2) {
            bool small = false, high = false, midLow = false, midHigh = false, allSmallHigh = true, allMid = true;
            for (int i = 0; i < learned.count; ++i) {
                const int v = learned.values[(size_t)i];
                small |= v > 0 && v <= 8; high |= v >= 120;
                midLow |= v >= 56 && v < 64; midHigh |= v > 64 && v <= 72;
                allSmallHigh &= v <= 8 || v >= 120; allMid &= v >= 56 && v <= 72;
            }
            if (small && high && allSmallHigh) encoding = "twos_complement";
            else if (midLow && midHigh && allMid) encoding = "offset_64";
            else if (small && midHigh) encoding = "sign_magnitude";
        }
        options.getDynamicObject()->setProperty("source", object({{"device", learned.device}, {"channel", learned.channel},
            {"type", learned.type}, {"number", learned.number}, {"encoding", encoding}}));
        try {
            const auto value = validateRow(options);
            state.session.edit->getUndoManager().beginNewTransaction("MIDI learn");
            state.saveRow(value);
            state.session.edit->getUndoManager().beginNewTransaction();
            state.learnedId = value["id"].toString();
            ++state.session.revision; state.session.syncHeaderDirty = true;
            if (state.session.recovery) state.session.recovery->edited = true;
            refresh();
        } catch (const std::exception& e) { state.learnError = String::fromUTF8(e.what()); }
    }
}
void MidiMapping::timerCallback() {
    if (!impl->session.isRequestActive()) drain();
}
var MidiMapping::command(const String& method, const var& p) {
    auto& state = *impl;
    if (method.startsWith("test.realtime.")) {
        require(state.latencyTest, "Latency test commands require --headless --test-inputs --test-latency");
        if (method == "test.realtime.start") {
            require(!state.latencyProbe, "Latency observation already started; use a new private host");
            auto* track = state.session.track(stringField(p, "trackId"));
            auto* volume = track->getVolumePlugin();
            require(volume != nullptr, "Track has no gain processor");
            auto& device = state.session.engine.getDeviceManager();
            state.latencyProbe = std::make_unique<RealtimeLatencyProbe>(*volume->volParam, isVcaTrack(*track),
                device.getSampleRate(), device.getBlockSize());
            return true;
        }
        require(method == "test.realtime.get", "Unknown realtime observation command");
        require(state.latencyProbe != nullptr, "Start latency observation first");
        return state.latencyProbe->snapshot();
    }
    if (method.startsWith("test.midi.")) {
        require(state.test, "MIDI test commands require --headless --test-inputs --test-midi");
        if (method == "test.midi.latency_start") {
            require(!state.latencyProbe, "Latency observation already started; use a new private host");
            auto* volume = state.session.track(stringField(p, "trackId"))->getVolumePlugin();
            require(volume != nullptr, "Track has no gain processor");
            state.latencyProbe = std::make_unique<RealtimeLatencyProbe>(*volume->volParam);
            return true;
        }
        if (method == "test.midi.latency") {
            require(state.latencyProbe != nullptr, "Start latency observation first");
            return state.latencyProbe->snapshot();
        }
        if (method == "test.midi.quiesce") { detach(true); return true; }
        if (method == "test.midi.block_message") {
            // Deliberately stall only the private fixture's message thread, so
            // captured audio can prove that input publication is independent.
            Thread::sleep(integerField(p, "milliseconds", 1, 1000));
            return true;
        }
        if (method == "test.midi.capture") {
            const SpinLock::ScopedLockType guard(state.lock);
            return object({{"output", state.session.midiControllers->capture(optionalBool(p, "clear", true))}, {"received", (int64)state.received},
                {"forwarded", (int64)state.forwarded}, {"droppedEvents", (int64)state.dropped}, {"maxDispatchMicros", state.maxDispatchMicros}, {"frames", state.testFrame}});
        }
        require(method == "test.midi.inject", "Unknown MIDI test command");
        require(state.testThread != nullptr, "MIDI test input stopped");
        const auto* messages = p["messages"].getArray();
        require(messages && !messages->isEmpty() && messages->size() <= 4096, "messages must contain 1 to 4096 MIDI messages");
        const auto port = p.hasProperty("device") ? stringField(p, "device") : String("test:1");
        require(port == "test:1" || port == "test:2" || port == "test:3" || port == "test:4", "Unknown test MIDI port");
        std::deque<Impl::TestEvent> batch;
        int64 start;
        { const SpinLock::ScopedLockType guard(state.lock); start = state.testFrame; }
        for (const auto& entry : *messages) {
            auto* bytes = entry["bytes"].getArray();
            require(bytes && bytes->size() >= 2 && bytes->size() <= 256, "Use a channel message or a bounded complete SysEx message");
            const bool sysex = (*bytes)[0].isInt() && (int)(*bytes)[0] == 240;
            std::vector<uint8> raw((size_t)bytes->size());
            for (int i = 0; i < bytes->size(); ++i) {
                const bool end = sysex && i == bytes->size()-1;
                const int b = integerField(object({{"byte", (*bytes)[i]}}), "byte", end ? 247 : i == 0 ? 128 : 0, end ? 247 : i == 0 ? (sysex ? 240 : 239) : 127);
                raw[(size_t)i] = (uint8)b;
            }
            const int expected = (raw[0] & 0xf0) == 0xc0 || (raw[0] & 0xf0) == 0xd0 ? 2 : 3;
            require(sysex ? bytes->size() >= 3 : bytes->size() == expected, "Wrong MIDI message length");
            const auto delay = entry.hasProperty("delayMs") ? numberField(entry, "delayMs", 0, 60000) : 0;
            batch.push_back({port, MidiMessage(raw.data(), bytes->size(), 0), start + (int64)std::llround(delay * 48), nowMs() + delay});
        }
        const SpinLock::ScopedLockType guard(state.lock);
        require(state.testEvents.size() + batch.size() <= 8192, "MIDI test queue full");
        for (auto& event : batch) state.testEvents.push_back(std::move(event));
        std::stable_sort(state.testEvents.begin(), state.testEvents.end(), [](auto& a, auto& b) { return a.wall < b.wall; });
        if (state.testThread) state.testThread->notify();
        return object({{"queued", messages->size()}, {"firstFrame", start}});
    }
    if (method == "midi_map.list") {
        Array<var> list, inputs;
        for (const auto& row : state.rows) {
            if ((bool)row.config["runtime"]) continue;
            auto value = clone(row.config); auto* fields = value.getDynamicObject();
            fields->setProperty("missing", row.missing); fields->setProperty("conflict", row.conflict);
            int direction;
            { const SpinLock::ScopedLockType guard(state.lock); direction = row.direction; }
            fields->setProperty("status", row.missing ? String::fromUTF8("目标缺失") : direction ? String::fromUTF8("等待接管") : String::fromUTF8("就绪"));
            fields->setProperty("direction", direction); fields->setProperty("error", row.error);
            fields->setProperty("active", row.gesture.isNotEmpty()); fields->setProperty("resolvedTarget", row.target);
            list.add(value);
        }
        int64 dropped;
        { const SpinLock::ScopedLockType guard(state.lock);
          dropped = (int64)state.dropped;
          for (const auto& port : state.ports) inputs.add(object({{"id", port.id}, {"enabled", port.enabled}})); }
        return object({{"mappings", list}, {"inputs", inputs}, {"learning", state.learning.active}, {"learnedId", state.learnedId},
            {"learnError", state.learnError}, {"focus", focus()},
            {"droppedEvents", dropped}});
    }
    if (method == "midi_map.focus") {
        if (p.hasProperty("trackId")) {
            require(p["trackId"].isString(), "trackId must be string");
            if (p["trackId"].toString().isNotEmpty()) state.session.track(p["trackId"].toString());
        }
        if (p.hasProperty("instanceId")) {
            require(p["instanceId"].isString(), "instanceId must be string");
            if (p["instanceId"].toString().isNotEmpty()) state.session.plugin(p["instanceId"].toString());
        }
        const auto track = p.hasProperty("trackId") ? p["trackId"].toString() : state.focusTrack;
        const auto plugin = p.hasProperty("instanceId") ? p["instanceId"].toString() : state.focusPlugin;
        if (track != state.focusTrack || plugin != state.focusPlugin) { state.focusTrack = track; state.focusPlugin = plugin; refresh(); }
        return true;
    }
    if (method == "midi_map.learn") {
        if (optionalBool(p, "cancel", false)) { const SpinLock::ScopedLockType guard(state.lock); state.learning = {}; state.inputWork.store(!state.rows.empty()); return true; }
        auto options = clone(p);
        validateTarget(p["target"]);
        // Validate the entire options before arming learning, using a placeholder source.
        options.getDynamicObject()->setProperty("source", object({{"type", "cc"}, {"number", 0}}));
        options = validateRow(options);
        { const SpinLock::ScopedLockType guard(state.lock); state.learning = {}; state.learning.active = true; state.learning.options = options; state.inputWork.store(true); }
        state.learnedId.clear(); state.learnError.clear(); startTimer(1); return true;
    }
    require(oneOf(method, {"midi_map.create", "midi_map.update", "midi_map.delete", "midi_map.set_enabled"}), "Unknown MIDI mapping command");
    var value;
    if (method == "midi_map.create") {
        require(std::count_if(state.rows.begin(), state.rows.end(), [](auto& r) { return !(bool)r.config["runtime"]; }) < maxMappings, "MIDI mapping limit reached");
        value = validateRow(p);
    } else {
        const auto id = stringField(p, "id");
        auto found = std::find_if(state.rows.begin(), state.rows.end(), [&](const auto& row) { return row.config["id"].toString() == id; });
        require(found != state.rows.end(), "MIDI mapping not found");
        require(!(bool)found->config["runtime"], "Edit controller bindings in controller settings");
        value = clone(found->config);
        if (method == "midi_map.set_enabled") value.getDynamicObject()->setProperty("enabled", boolField(p, "enabled"));
        else if (method == "midi_map.update") {
            for (const auto& field : p.getDynamicObject()->getProperties()) if (field.name != Identifier("id")) value.getDynamicObject()->setProperty(field.name, field.value);
        }
        value = validateRow(value, id);
    }
    state.saveRow(value, method == "midi_map.delete");
    refresh();
    return method == "midi_map.delete" ? var(true) : value;
}
}
