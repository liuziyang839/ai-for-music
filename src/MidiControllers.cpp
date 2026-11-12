#include "MidiControllers.h"
#include "MidiMapping.h"
#include "AutomationModes.h"
#include "Commands.h"
#include "Meters.h"
#include <array>
#include <cmath>

namespace afm {
using namespace juce;
namespace {
constexpr auto settingsKey = "AFM_MIDI_CONTROLLERS";
var source(const String& input, const String& type, int number = 0, int channel = 1, const String& encoding = "absolute") {
    return object({{"device", input}, {"type", type}, {"channel", channel}, {"number", number}, {"encoding", encoding}});
}
var target(const String& method, var params = object({})) { return object({{"method", method}, {"params", params}}); }
var row(const String& id, const var& from, const var& to) {
    return object({{"id", id}, {"name", id.isEmpty() ? to["method"].toString() : id}, {"source", from}, {"target", to}, {"takeover", "jump"}, {"buttonMode", "trigger"}});
}
bool special(const MidiMessage& m) {
    const auto* bytes = m.getRawData();
    const bool ready = m.isSysEx() && m.getRawDataSize() >= 7 && m.getRawDataSize() <= 256
        && bytes[1] == 0 && bytes[2] == 0 && bytes[3] == 0x66 && (bytes[4] == 0x14 || bytes[4] == 0x15) && bytes[5] == 1;
    return ready || (m.isController() && m.getControllerNumber() == 0x3c)
        || (m.isNoteOn() && ((m.getNoteNumber() >= 0x2e && m.getNoteNumber() <= 0x31) || m.getNoteNumber() == 0x5b || m.getNoteNumber() == 0x5c));
}
String cell(const String& text) {
    String result;
    for (auto c : text.substring(0, 6)) result += c >= 32 && c < 127 ? String::charToString(c) : "?";
    return result.paddedRight(' ', 6) + " ";
}
}

struct MidiControllers::Impl {
    Session& session;
    MidiControllers& owner;
    SpinLock lock;
    struct Unit {
        var config;
        std::unique_ptr<MidiOutput> output;
        std::atomic<unsigned> touched{0}, trackMask{0};
        std::array<int, 9> motors;
        std::array<int, 128> leds;
        std::array<int, 8> pots, levels;
        String lcd, error, controlError;
        bool connected = false, initialized = false;
        int offset = 0;
        Unit() { invalidate(); }
        void invalidate() { motors.fill(-1); leds.fill(-1); pots.fill(-1); levels.fill(-1); lcd.clear(); initialized = false; }
    };
    std::vector<std::shared_ptr<Unit>> units;
    Array<var> stored, captured;
    uint64 droppedOutput = 0, droppedInput = 0;
    int bank = 0;
    struct Event { String port; MidiMessage message; double seconds = 0; };
    std::array<Event, 8192> events;
    size_t read = 0, write = 0;
    bool pending = false;
    Meters meters;
    double lastPortCheck = 0;

    Impl(Session& s, MidiControllers& o) : session(s), owner(o) {
        auto parsed = JSON::parse(s.engine.getPropertyStorage().getPropertiesFile().getValue(settingsKey, "[]"));
        if (auto* values = parsed.getArray()) {
            try { stored = validate(*values, false); } catch (const std::exception&) {}
        }
        for (const auto& value : stored) { auto unit = std::make_shared<Unit>(); unit->config = value; units.push_back(std::move(unit)); }
    }
    Array<var> inputs() const {
        Array<var> result;
        if (session.midiMapping->testing()) for (int i = 1; i <= 4; ++i)
            result.add(object({{"id", "test:" + String(i)}, {"name", "测试 MIDI " + String(i)}, {"enabled", true}}));
        else for (auto input : session.engine.getDeviceManager().getMidiInDevices()) if (!input->isTrackDevice())
            result.add(object({{"id", input->getDeviceID()}, {"name", input->getName()}, {"enabled", input->isEnabled()}}));
        return result;
    }
    Array<var> outputs() const {
        Array<var> result;
        if (session.midiMapping->testing()) for (int i = 1; i <= 4; ++i)
            result.add(object({{"id", "test:out:" + String(i)}, {"name", "测试输出 " + String(i)}}));
        else if (session.audioDevicesInitialised) for (const auto& output : MidiOutput::getAvailableDevices())
            result.add(object({{"id", output.identifier}, {"name", output.name}}));
        return result;
    }
    Array<var> validate(const Array<var>& values, bool checkPorts) {
        require(values.size() <= 8, "At most eight MCU units are supported");
        const auto ins = inputs(), outs = outputs();
        Array<var> result;
        std::set<String> ids, usedInputs, usedOutputs;
        for (const auto& value : values) {
            auto id = value.hasProperty("id") ? stringField(value, "id") : Uuid().toString();
            require(id.length() <= 48 && id.containsOnly("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_"), "Invalid controller ID");
            const auto input = stringField(value, "input"), output = stringField(value, "output");
            require(ids.insert(id).second && usedInputs.insert(input).second && usedOutputs.insert(output).second, String::fromUTF8("控制器、输入和输出端口不能重复"));
            if (checkPorts) {
                auto known = [](const auto& list, const auto& port) { for (const auto& p : list) if (p["id"].toString() == port) return true; return false; };
                auto previous = [&](const char* key, const String& port) { for (const auto& p : stored) if (p[key].toString() == port) return true; return false; };
                require(known(ins, input) || previous("input", input), "Unknown MCU input port");
                require(known(outs, output) || previous("output", output), "Unknown MCU output port");
            }
            result.add(object({{"id", id}, {"name", value.hasProperty("name") ? stringField(value, "name").substring(0, 80) : String("MCU")},
                {"input", input}, {"output", output}, {"enabled", value.hasProperty("enabled") ? boolField(value, "enabled") : true},
                {"extender", value.hasProperty("extender") ? boolField(value, "extender") : result.size() > 0}}));
        }
        return result;
    }
    void send(Unit& unit, const std::vector<uint8>& bytes) {
        if (!unit.connected) return;
        if (session.midiMapping->testing()) {
            if (captured.size() >= 8192) { ++droppedOutput; return; }
            Array<var> data; for (auto b : bytes) data.add((int)b);
            captured.add(object({{"controllerId", unit.config["id"]}, {"device", unit.config["output"]}, {"bytes", data}}));
        } else if (unit.output) unit.output->sendMessageNow(MidiMessage(bytes.data(), (int)bytes.size(), 0));
    }
    void led(Unit& u, int note, bool lit) {
        const int value = lit ? 127 : 0;
        if (u.leds[(size_t)note] != value) { send(u, {0x90, (uint8)note, (uint8)value}); u.leds[(size_t)note] = value; }
    }
    void motor(Unit& u, int channel, te::VolumeAndPanPlugin* volume) {
        if ((u.touched.load() & (1u << channel)) != 0) return;
        const int raw = volume ? jlimit(0, 16383, roundToInt(volume->volParam->getCurrentValue() * 16383.0f)) : 0;
        if (u.motors[(size_t)channel] != raw) {
            send(u, {(uint8)(0xe0 + channel), (uint8)(raw & 127), (uint8)(raw >> 7)}); u.motors[(size_t)channel] = raw;
        }
    }
    void connect(Unit& u) {
        if (!u.config["enabled"]) return;
        const bool wasConnected = u.connected;
        const auto output = u.config["output"].toString();
        if (session.midiMapping->testing()) u.connected = output.startsWith("test:out:");
        else if (session.audioDevicesInitialised) {
            bool available = false;
            for (const auto& port : MidiOutput::getAvailableDevices()) if (port.identifier == output) available = true;
            if (!available) { u.output.reset(); u.connected = false; u.invalidate(); u.error = String::fromUTF8("输出端口未连接"); return; }
            if (!u.output) u.output = MidiOutput::openDevice(output);
            u.connected = u.output != nullptr;
            u.error = u.connected ? String() : String::fromUTF8("无法打开 MIDI 输出");
        }
        if (u.connected && !wasConnected) u.invalidate();
        if (u.connected && !u.initialized) {
            const uint8 model = u.config["extender"] ? 0x15 : 0x14;
            for (int i = 0; i < 8; ++i) send(u, {0xf0, 0, 0, 0x66, model, 0x20, (uint8)i, 3, 0xf7});
            send(u, {0xf0, 0, 0, 0x66, model, 0x21, 0, 0xf7});
            u.initialized = true;
        }
    }
    void feedback() {
        if (!session.edit || units.empty()) return;
        const auto tracks = owner.bankTracks();
        const auto levels = meters.sample(session, session.edit->getTransport().isPlaying())["tracks"];
        const auto focus = session.midiMapping->focus()["trackId"].toString();
        for (auto& pointer : units) {
            auto& u = *pointer;
            if (!(bool)u.config["enabled"]) continue;
            String top, bottom;
            for (int strip = 0; strip < 8; ++strip) {
                const int index = bank + u.offset + strip;
                auto* track = index < tracks.size() ? tracks[index] : nullptr;
                auto* volume = track ? track->getVolumePlugin() : nullptr;
                motor(u, strip, volume);
                led(u, strip, track && (bool)track->state["AFM_ARMED"]);
                led(u, 8+strip, track && track->isSolo(false));
                led(u, 16+strip, track && track->isMuted(false));
                led(u, 24+strip, track && focus == track->itemID.toString());
                const int pan = volume ? jlimit(1, 11, 6 + roundToInt(5*volume->getPan())) : 0;
                if (u.pots[(size_t)strip] != pan) { send(u, {0xb0, (uint8)(0x30+strip), (uint8)pan}); u.pots[(size_t)strip] = pan; }
                float peak = 0;
                if (track) if (auto* pair = levels[Identifier(track->itemID.toString())].getArray()) for (const auto& value : *pair) peak = std::max(peak, (float)value);
                const int level = jlimit(0, 13, roundToInt(13*peak));
                if (u.levels[(size_t)strip] != level) { send(u, {0xd0, (uint8)((strip<<4)|level)}); u.levels[(size_t)strip] = level; }
                top += cell(track ? track->getName() : String());
                const float db = volume ? volume->getVolumeDb() : -100;
                bottom += cell(!volume ? String() : db < -99 ? String("-inf") : String(std::abs(db) < .05f ? 0.0f : db, 1));
            }
            if (!(bool)u.config["extender"]) motor(u, 8, session.edit->getMasterVolumePlugin().get());
            auto& transport = session.edit->getTransport();
            led(u, 0x5d, !transport.isPlaying()); led(u, 0x5e, transport.isPlaying()); led(u, 0x5f, transport.isRecording());
            led(u, 0x56, transport.looping); led(u, 0x59, (bool)session.edit->state.getChildWithName(te::IDs::CLICKTRACK)[te::IDs::active]);
            const auto text = top + bottom;
            int first = 0, last = text.length();
            if (u.lcd.length() == text.length()) {
                while (first < last && text[first] == u.lcd[first]) ++first;
                while (last > first && text[last-1] == u.lcd[last-1]) --last;
            }
            if (first < last) {
                std::vector<uint8> bytes{0xf0, 0, 0, 0x66, (uint8)(u.config["extender"] ? 0x15 : 0x14), 0x12, (uint8)first};
                for (int i = first; i < last; ++i) bytes.push_back((uint8)text[i]);
                bytes.push_back(0xf7); send(u, bytes); u.lcd = text;
            }
        }
    }
};

MidiControllers::MidiControllers(Session& s) : impl(std::make_unique<Impl>(s, *this)) {}
MidiControllers::~MidiControllers() { stopTimer(); }
Array<te::AudioTrack*> MidiControllers::bankTracks() const {
    Array<te::AudioTrack*> result;
    if (impl->session.edit) for (auto* track : te::getAudioTracks(*impl->session.edit))
        if (!(isFolderTrack(*track) && track->state["AFM_FOLDER_TYPE"].toString() == "organizational")) result.add(track);
    return result;
}
void MidiControllers::detach() {
    const SpinLock::ScopedLockType guard(impl->lock);
    impl->read = impl->write = 0; impl->pending = false;
    for (auto& u : impl->units) { u->touched.store(0); u->trackMask.store(0); u->invalidate(); }
}
void MidiControllers::refresh() {
    auto& s = impl->session;
    if (!s.edit) return;
    const auto tracks = bankTracks();
    if (std::none_of(impl->units.begin(), impl->units.end(), [](auto& u) { return (bool)u->config["enabled"]; })) impl->bank = 0;
    impl->bank = jlimit(0, std::max(0, tracks.size()-1), impl->bank);
    Array<var> maps;
    int offset = 0;
    for (auto& u : impl->units) {
        if (!(bool)u->config["enabled"]) continue;
        u->offset = offset; offset += 8;
        const auto input = u->config["input"].toString(), prefix = "mcu-" + u->config["id"].toString();
        unsigned mask = 0;
        auto fader = [&](int strip, const String& id) {
            auto value = row(prefix+"-f"+String(strip), source(input, "pitch", 0, strip+1), target("track.gain", object({{"trackId", id}})));
            value.getDynamicObject()->setProperty("touchNote", 104+strip);
            value.getDynamicObject()->setProperty("nativeFader", true); maps.add(value);
        };
        for (int strip = 0; strip < 8; ++strip) {
            const int index = impl->bank + u->offset + strip;
            if (index >= tracks.size()) continue;
            mask |= 1u << strip;
            const auto id = tracks[index]->itemID.toString();
            fader(strip, id);
            auto pan = row(prefix+"-p"+String(strip), source(input, "cc", 16+strip, 1, "sign_magnitude"), target("track.pan", object({{"trackId", id}})));
            maps.add(pan);
            for (int group = 0; group < 4; ++group) {
                auto value = row(prefix+"-b"+String(group*8+strip), source(input, "note", group*8+strip),
                    target(group == 0 ? "track.arm" : group == 1 ? "track.solo" : group == 2 ? "track.mute" : "track.select", object({{"trackId", id}})));
                value.getDynamicObject()->setProperty("buttonMode", group == 3 ? "trigger" : "toggle"); maps.add(value);
            }
        }
        u->trackMask.store(mask);
        if (!(bool)u->config["extender"]) fader(8, "master");
        for (const auto& pair : std::vector<std::pair<int, String>>{{0x56,"transport.loop"},{0x59,"transport.metronome"},{0x5d,"transport.stop"},{0x5e,"transport.play"},{0x5f,"transport.record"}}) {
            auto value = row(prefix+"-t"+String(pair.first), source(input,"note",pair.first),target(pair.second));
            if (pair.first == 0x56 || pair.first == 0x59) value.getDynamicObject()->setProperty("buttonMode", "toggle");
            maps.add(value);
        }
        u->invalidate(); impl->connect(*u);
    }
    s.midiMapping->setBankOffset(impl->bank);
    s.midiMapping->setRuntimeMappings(maps);
    if (offset == 0) stopTimer(); else { startTimer(50); impl->feedback(); }
}
bool MidiControllers::input(const String& port, const MidiMessage& message) {
    if (!impl->session.midiMapping->inputEnabled(port)) return false;
    const SpinLock::ScopedLockType guard(impl->lock);
    std::shared_ptr<Impl::Unit> unit;
    for (auto& u : impl->units) if ((bool)u->config["enabled"] && u->config["input"].toString() == port) { unit = u; break; }
    if (!unit) return false;
    if (message.getChannel() != 1 && !message.isPitchWheel() && !special(message)) return true;
    if (message.isNoteOnOrOff() && message.getNoteNumber() >= 104 && message.getNoteNumber() <= 112) {
        const unsigned bit = 1u << (message.getNoteNumber()-104);
        if (message.isNoteOn()) unit->touched.fetch_or(bit); else unit->touched.fetch_and(~bit);
    }
    if (impl->pending || special(message)) {
        const auto next = (impl->write+1) % impl->events.size();
        if (next == impl->read) { ++impl->droppedInput; return true; }
        impl->events[impl->write] = {port, message, impl->session.automationModes ? impl->session.automationModes->clockPosition() : 0};
        impl->write = next; impl->pending = true; return true;
    }
    if (message.isPitchWheel()) {
        const int strip = message.getChannel()-1;
        return strip > 8 || (strip == 8 ? (bool)unit->config["extender"] : !(unit->trackMask.load() & (1u<<strip)));
    }
    if (message.isController()) return message.getControllerNumber() < 16 || message.getControllerNumber() > 23
        || !(unit->trackMask.load() & (1u<<(message.getControllerNumber()-16)));
    if (message.isNoteOnOrOff()) {
        const int note = message.getNoteNumber();
        if (note < 32) return !(unit->trackMask.load() & (1u<<(note%8)));
        return !(note == 0x56 || note == 0x59 || (note >= 0x5d && note <= 0x5f) || (note >= 104 && note <= 112));
    }
    return true;
}
void MidiControllers::drain() {
    bool replayed = false;
    for (int count = 0; count < 512; ++count) {
        Impl::Event event;
        {
            const SpinLock::ScopedLockType guard(impl->lock);
            if (impl->read == impl->write) { impl->pending = false; break; }
            if (replayed && special(impl->events[impl->read].message)) break;
            event = impl->events[impl->read]; impl->read = (impl->read+1) % impl->events.size();
        }
        bool configured = false;
        for (const auto& u : impl->units) configured |= (bool)u->config["enabled"] && u->config["input"].toString() == event.port;
        if (!configured) continue;
        try {
            for (auto& u : impl->units) if (u->config["input"].toString() == event.port) u->controlError.clear();
            const auto& m = event.message;
            if (!special(m)) { impl->session.midiMapping->replayInput(event.port, m, event.seconds); replayed = true; continue; }
            if (m.isSysEx()) {
                for (auto& u : impl->units) if (u->config["input"].toString() == event.port) u->touched.store(0);
                refresh(); // Device-ready/reconnect requests a complete state resend.
            } else if (m.isNoteOn() && m.getNoteNumber() >= 0x2e && m.getNoteNumber() <= 0x31) {
                int width = 0; for (auto& u : impl->units) if ((bool)u->config["enabled"]) width += 8;
                const int note = m.getNoteNumber();
                impl->bank += note == 0x2e ? -width : note == 0x2f ? width : note == 0x30 ? -1 : 1;
                refresh();
            } else {
                int delta = m.isController() ? (m.getControllerValue() & 63) * ((m.getControllerValue() & 64) ? -1 : 1) : m.getNoteNumber() == 0x5b ? -16 : 16;
                const auto beat = impl->session.edit->tempoSequence.toBeats(impl->session.edit->getTransport().getPosition()).inBeats();
                auto& undo = impl->session.edit->getUndoManager();
                undo.beginNewTransaction("MCU navigation");
                impl->session.execute("transport.seek", object({{"beat", std::max(0.0, beat+delta*.25)}}));
                undo.beginNewTransaction();
                ++impl->session.revision; impl->session.syncHeaderDirty = true;
            }
        } catch (const std::exception& error) {
            for (auto& u : impl->units) if (u->config["input"].toString() == event.port)
                u->controlError = impl->session.edit->getTransport().isRecording()
                    ? String::fromUTF8("录音中不能移动播放头") : String::fromUTF8(error.what());
        }
    }
}
var MidiControllers::capture(bool clear) {
    auto result = var(impl->captured);
    if (clear) impl->captured.clear();
    return result;
}
void MidiControllers::timerCallback() {
    const juce::MessageManager::ScopedTaskObservation task("mcu.timer");
    if (impl->session.isRequestActive()) return;
    const auto now = Time::getMillisecondCounterHiRes();
    if (now - impl->lastPortCheck > 1000) { for (auto& u : impl->units) impl->connect(*u); impl->lastPortCheck = now; }
    impl->feedback();
}
var MidiControllers::command(const String& method, const var& p) {
    if (method == "midi_controller.list") {
        int64 droppedInput;
        { const SpinLock::ScopedLockType guard(impl->lock); droppedInput = (int64)impl->droppedInput; }
        Array<var> controllers;
        for (const auto& u : impl->units) {
            auto value = JSON::parse(JSON::toString(u->config));
            value.getDynamicObject()->setProperty("inputConnected", impl->session.midiMapping->inputEnabled(u->config["input"].toString()));
            value.getDynamicObject()->setProperty("outputConnected", u->connected);
            value.getDynamicObject()->setProperty("touched", (int)u->touched.load());
            value.getDynamicObject()->setProperty("offset", u->offset);
            value.getDynamicObject()->setProperty("error", u->controlError.isNotEmpty() ? u->controlError : u->error); controllers.add(value);
        }
        return object({{"controllers", controllers}, {"inputs", impl->inputs()}, {"outputs", impl->outputs()}, {"bank", impl->bank},
            {"templates", Array<var>{object({{"id","eight_knobs_transport"},{"name",String::fromUTF8("通用 8 旋钮 + 走带")}}), object({{"id","eight_faders"},{"name",String::fromUTF8("通用 8 推子")}})}},
            {"droppedInput", droppedInput}, {"droppedOutput", (int64)impl->droppedOutput}});
    }
    if (method == "midi_controller.apply_template") {
        const auto id = stringField(p, "templateId"), input = stringField(p, "input");
        require(id == "eight_knobs_transport" || id == "eight_faders", "Unknown controller template");
        require(impl->session.midiMapping->inputEnabled(input), "Choose an enabled MIDI input");
        require(impl->session.midiMapping->command("midi_map.list", object({}))["mappings"].size() + (id == "eight_faders" ? 8 : 14) <= 1024, "MIDI mapping limit reached");
        int count = 0;
        for (int i = 0; i < 8; ++i) {
            auto value = row({}, source(input,"cc",i), target(id == "eight_faders" ? "bank.gain" : "focus.macro",object({{"index",i}})));
            value.getDynamicObject()->setProperty("name", String::fromUTF8(id == "eight_faders" ? "通用推子 " : "焦点宏 ") + String(i+1));
            value.getDynamicObject()->setProperty("scope", "global"); value.getDynamicObject()->setProperty("takeover", "pickup");
            impl->session.midiMapping->command("midi_map.create", value); ++count;
        }
        if (id == "eight_knobs_transport") for (const auto& methodName : {"play","stop","record","loop","metronome","seek"}) {
            auto value = row({}, source(input,"cc",80+count-8), target("transport."+String(methodName), String(methodName) == "seek" ? object({{"beat",0}}) : object({})));
            value.getDynamicObject()->setProperty("scope", "global");
            if (String(methodName) == "loop" || String(methodName) == "metronome") value.getDynamicObject()->setProperty("buttonMode", "toggle");
            impl->session.midiMapping->command("midi_map.create", value); ++count;
        }
        return object({{"created",count}});
    }
    require(method == "midi_controller.configure", "Unknown controller command");
    auto* values = p["controllers"].getArray(); require(values != nullptr, "controllers must be an array");
    const auto config = impl->validate(*values, true);
    auto& file = impl->session.engine.getPropertyStorage().getPropertiesFile();
    const auto previous = file.getValue(settingsKey, "[]");
    file.setValue(settingsKey,JSON::toString(config));
    if (!file.saveIfNeeded()) { file.setValue(settingsKey,previous); require(false,"Could not save controller settings"); }
    std::vector<std::shared_ptr<Impl::Unit>> next;
    for (const auto& value : config) { auto u = std::make_shared<Impl::Unit>(); u->config = value; next.push_back(std::move(u)); }
    {
        const SpinLock::ScopedLockType guard(impl->lock);
        impl->units.swap(next); impl->pending = false; impl->read = impl->write = 0;
    }
    next.clear(); // Close this host's old handles before reopening the same ports.
    impl->stored = config;
    refresh();
    return command("midi_controller.list", object({}));
}
}
