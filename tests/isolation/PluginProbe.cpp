#include "Probe.h"
#include <mutex>

namespace isolation {
// Non-real-time prototype control framing: LE uint32 length + UTF-8 JSON.
// The Python supervisor bounds every control transaction's process lifetime.
static void transfer(HANDLE pipe, void* data, DWORD bytes, bool write) {
    auto* p = static_cast<char*>(data);
    while (bytes) { DWORD n = 0;
        check((write ? WriteFile(pipe, p, bytes, &n, nullptr) : ReadFile(pipe, p, bytes, &n, nullptr)) && n, "pipe I/O");
        bytes -= n; p += n;
    }
}
static void send(HANDLE pipe, const var& v) {
    const auto json = JSON::toString(v, true); uint32_t length = uint32_t(json.getNumBytesAsUTF8());
    require(length <= 16 * 1024 * 1024, "control frame too large");
    transfer(pipe, &length, 4, true); transfer(pipe, const_cast<char*>(json.toRawUTF8()), length, true);
}
static var receive(HANDLE pipe) {
    DWORD available = 0;
    for (;;) {
        check(PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) != 0, "peek response");
        if (available) break;
        MessageManager::getInstance()->runDispatchLoopUntil(1);
    }
    uint32_t n = 0; transfer(pipe, &n, 4, false); require(n && n <= 16 * 1024 * 1024, "invalid frame length");
    std::vector<char> data(n + 1); transfer(pipe, data.data(), n, false); auto v = JSON::parse(String::fromUTF8(data.data(), int(n)));
    require(v.isObject() && int(v["version"]) == 1, "control protocol version"); return v;
}
static void pump(int milliseconds) { MessageManager::getInstance()->runDispatchLoopUntil(milliseconds); }
struct Plugin {
    VST3PluginFormat format;
    PluginDescription description;
    std::unique_ptr<AudioPluginInstance> instance;
    AudioBuffer<float> buffer;
    MidiBuffer midi;
    explicit Plugin(const String& path) {
        OwnedArray<PluginDescription> types; format.findAllTypesForFile(types, path); require(!types.isEmpty(), "VST3 scan failed: " + path);
        description = *types[0];
        String error; instance = format.createInstanceFromDescription(*types[0], 48000, 256, error);
        require(instance != nullptr, "VST3 load failed: " + error);
        auto layout = instance->getBusesLayout();
        for (int i = 0; i < layout.inputBuses.size(); ++i) layout.inputBuses.getReference(i) = i == 0 && !types[0]->isInstrument ? AudioChannelSet::stereo() : AudioChannelSet::disabled();
        for (int i = 0; i < layout.outputBuses.size(); ++i) layout.outputBuses.getReference(i) = i == 0 ? AudioChannelSet::stereo() : AudioChannelSet::disabled();
        require(instance->setBusesLayout(layout), "stereo buses rejected");
        instance->setRateAndBufferSizeDetails(48000, 256); instance->prepareToPlay(48000, 256);
        buffer.setSize(std::max({2, instance->getTotalNumInputChannels(), instance->getTotalNumOutputChannels()}), 256);
        midi.ensureSize(4096);
    }
    ~Plugin() { instance->releaseResources(); }
    void process(Shared& s) {
        buffer.clear();
        for (int c = 0; c < std::min(2, instance->getTotalNumInputChannels()); ++c) buffer.copyFrom(c, 0, s.input[c], int(s.frames));
        midi.clear();
        if (s.midiNote >= 0) midi.addEvent(MidiMessage::noteOn(1, s.midiNote, uint8(100)), 0);
        if (s.midiNote == -2) midi.addEvent(MidiMessage::noteOff(1, 60), 0);
        instance->processBlock(buffer, midi);
        for (int c = 0; c < 2; ++c) std::memcpy(s.output[c], buffer.getReadPointer(c), s.frames * sizeof(float));
    }
    var metadata() {
        Array<var> params, buses;
        for (auto* p : instance->getParameters()) {
            auto* id = dynamic_cast<HostedAudioProcessorParameter*>(p);
            params.add(object({{"index", p->getParameterIndex()}, {"id", id ? id->getParameterID() : String(p->getParameterIndex())},
                {"name", p->getName(256)}, {"value", p->getValue()}, {"default", p->getDefaultValue()}, {"steps", p->getNumSteps()}, {"automatable", p->isAutomatable()}}));
        }
        for (bool input : {true, false}) for (int i = 0; i < instance->getBusCount(input); ++i) {
            auto* b = instance->getBus(input, i);
            buses.add(object({{"input", input}, {"index", i}, {"name", b->getName()}, {"channels", b->getNumberOfChannels()}, {"enabled", b->isEnabled()},
                {"default_layout", b->getDefaultLayout().getDescription()}, {"layout", b->getCurrentLayout().getDescription()}}));
        }
        return object({{"name", instance->getName()}, {"version", description.version}, {"manufacturer", description.manufacturerName},
            {"unique_id", description.uniqueId}, {"parameters", params}, {"buses", buses}, {"latency_samples", instance->getLatencySamples()},
            {"tail_seconds", instance->getTailLengthSeconds()}, {"accepts_midi", instance->acceptsMidi()}});
    }
};
struct ParameterListener final : AudioProcessorListener {
    std::atomic<int> index {-1}, count {0}; std::atomic<float> value {0};
    void audioProcessorParameterChanged(AudioProcessor*, int i, float v) override { index.store(i); value.store(v); ++count; }
    void audioProcessorChanged(AudioProcessor*, const ChangeDetails&) override {}
};
static std::atomic<int> keyMessages {0};
static WNDPROC oldEditorProc = nullptr;
static LRESULT CALLBACK editorProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_KEYDOWN || m == WM_CHAR) ++keyMessages;
    return CallWindowProcW(oldEditorProc, h, m, w, l);
}
struct Editor final : DocumentWindow {
    explicit Editor(AudioProcessorEditor* e) : DocumentWindow("Isolation probe - original VST3 editor", Colours::black, closeButton) {
        setUsingNativeTitleBar(true); setContentOwned(e, true); centreWithSize(e->getWidth(), e->getHeight());
        addToDesktop();
    }
    void closeButtonPressed() override { setVisible(false); }
};
int pluginChild(const File& config) {
    const auto c = load(config);
    Handle pipe(CreateFileW(wide(c["pipe"].toString()).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr));
    Slot slot(wide(c["slot"].toString()), false); Plugin plugin(c["path"].toString()); ParameterListener listener;
    plugin.instance->addListener(&listener);
    std::thread audio([&] { serveAudio(slot, 5, [&](Shared& s) { plugin.process(s); }); });
    std::unique_ptr<Editor> editor;
    try {
        bool run = true;
        while (run) {
            // A control pipe must never block the JUCE message thread: cross-process
            // owner minimisation can synchronously dispatch window messages here.
            DWORD available = 0;
            check(PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) != 0, "peek control pipe");
            if (!available) { pump(1); continue; }
            const auto message = receive(pipe); const auto type = message["type"].toString(); var payload; bool ok = true;
            try {
                if (type == "describe") payload = plugin.metadata();
                else if (type == "get_state") { MemoryBlock b; plugin.instance->getStateInformation(b); payload = b.toBase64Encoding(); }
                else if (type == "set_state") { MemoryBlock b; require(b.fromBase64Encoding(message["payload"].toString()), "bad state encoding"); plugin.instance->setStateInformation(b.getData(), int(b.getSize())); payload = int(b.getSize()); }
                else if (type == "set_parameter" || type == "child_parameter") {
                    const int index = message["payload"]["index"]; require(isPositiveAndBelow(index, plugin.instance->getParameters().size()), "parameter index");
                    auto* p = plugin.instance->getParameters()[index]; p->beginChangeGesture(); p->setValueNotifyingHost(float(message["payload"]["value"])); p->endChangeGesture(); pump(10);
                    payload = object({{"value", p->getValue()}, {"callback_count", listener.count.load()}, {"callback_index", listener.index.load()}, {"callback_value", listener.value.load()}});
                } else if (type == "get_parameter") {
                    const int index = message["payload"]; require(isPositiveAndBelow(index, plugin.instance->getParameters().size()), "parameter index"); payload = plugin.instance->getParameters()[index]->getValue();
                } else if (type == "open_editor") {
                    require(plugin.instance->hasEditor(), "no editor"); editor = std::make_unique<Editor>(plugin.instance->createEditorIfNeeded());
                    HWND hwnd = static_cast<HWND>(editor->getWindowHandle()); const auto owner = reinterpret_cast<HWND>(uintptr_t(int64(message["payload"])));
                    SetLastError(0); SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(owner)); const auto error = GetLastError();
                    oldEditorProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(editorProc)));
                    ShowWindow(hwnd, SW_SHOWNOACTIVATE); pump(100);
                    payload = object({{"hwnd", int64(reinterpret_cast<intptr_t>(hwnd))}, {"owner_matches", GetWindow(hwnd, GW_OWNER) == owner}, {"set_owner_error", int(error)}});
                } else if (type == "pump_editor") {
                    pump(int(message["payload"]));
                    auto h = editor ? static_cast<HWND>(editor->getWindowHandle()) : nullptr;
                    GUITHREADINFO info {}; info.cbSize = sizeof(info); GetGUIThreadInfo(GetCurrentThreadId(), &info);
                    payload = object({{"visible", h && IsWindowVisible(h) != 0}, {"iconic", h && IsIconic(h) != 0},
                        {"focus_hwnd", int64(reinterpret_cast<intptr_t>(info.hwndFocus))}, {"key_messages", keyMessages.load()}});
                } else if (type == "focus_editor") {
                    auto h = static_cast<HWND>(editor->getWindowHandle());
                    editor->toFront(true); SetFocus(h); PostMessageW(h, WM_KEYDOWN, VK_RIGHT, 0); PostMessageW(h, WM_KEYUP, VK_RIGHT, 0); PostMessageW(h, WM_CHAR, 'x', 0);
                    pump(50); GUITHREADINFO info {}; info.cbSize = sizeof(info); GetGUIThreadInfo(GetCurrentThreadId(), &info);
                    payload = object({{"focus_in_editor", info.hwndFocus == h || IsChild(h, info.hwndFocus) != 0}, {"key_messages", keyMessages.load()}});
                } else if (type == "close_editor") {
                    if (editor) { auto h = static_cast<HWND>(editor->getWindowHandle()); SetWindowLongPtrW(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(oldEditorProc)); editor.reset(); } payload = true;
                } else if (type == "shutdown") { run = false; payload = true; }
                else { throw std::runtime_error("unknown message type"); }
            } catch (const std::exception& e) { ok = false; payload = e.what(); }
            send(pipe, object({{"version", 1}, {"id", message["id"]}, {"ok", ok}, {"payload", payload}}));
        }
    } catch (...) {
        InterlockedExchange(&slot.s->stop, 1); SetEvent(slot.request); audio.join(); plugin.instance->removeListener(&listener); throw;
    }
    editor.reset(); InterlockedExchange(&slot.s->stop, 1); SetEvent(slot.request); audio.join(); plugin.instance->removeListener(&listener); return 0;
}
static var testOne(const String& path, bool window, const File& directory, bool deterministic = false) {
    const String unique = Uuid().toString(); const String pipeName = "\\\\.\\pipe\\AFMIsolation_" + unique;
    Handle pipe(CreateNamedPipeW(wide(pipeName).c_str(), PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
        1, 65536, 65536, 0, nullptr));
    Slot slot(wide("Local\\AFMPlugin_" + unique), true);
    slot.s->frames = 256;
    auto file = directory.getChildFile("plugin-child.json");
    save(file, object({{"path", path}, {"pipe", pipeName}, {"slot", String(slot.name.c_str())}}));
    Child child(executable(), L"--plugin-child \"" + wide(file.getFullPathName()) + L"\"");
    check(ConnectNamedPipe(pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED, "ConnectNamedPipe");
    int id = 0;
    LONG64 audioSequence = 0; Waiter audioWaiter;
    auto call = [&](const String& type, var payload = {}) {
        const int seq = ++id; send(pipe, object({{"version", 1}, {"id", seq}, {"type", type}, {"payload", payload}}));
        auto reply = receive(pipe); require(int(reply["id"]) == seq && bool(reply["ok"]), "control " + type + ": " + reply["payload"].toString());
        // VST3 controller changes may only reach the processor at the next block.
        // State snapshots need a processing barrier, otherwise getState can still
        // describe the old sound (and a later queued parameter can undo restore).
        if (type == "set_parameter" || type == "child_parameter" || type == "set_state") {
            slot.s->midiNote = -1; const auto generation = ++audioSequence;
            InterlockedExchange64(&slot.s->request, generation); SetEvent(slot.request);
            require(audioWaiter.wait(slot, child.process, generation, 5, 1.e6), "control audio barrier");
        }
        return reply["payload"];
    };
    auto metadata = call("describe");
    require(WaitForSingleObject(slot.done, 10000) == WAIT_OBJECT_0, "plugin audio startup");
    Plugin direct(path); auto directMetadata = direct.metadata();
    Array<var> deterministicChanges;
    if (path.containsIgnoreCase("Pro-Q")) for (const auto& p : *metadata["parameters"].getArray()) {
        const auto name = p["name"].toString();
        if (name == "Band 1 Used" || name == "Band 1 Gain") {
            auto change = object({{"index", p["index"]}, {"name", name}, {"value", name == "Band 1 Used" ? 1. : .65}});
            call("set_parameter", change); deterministicChanges.add(change);
        }
    }
    if (deterministic) for (const auto& p : *metadata["parameters"].getArray()) {
        const auto name = p["name"].toString();
        if (name.containsIgnoreCase("RandPhase") || name == "Noise Level") {
            auto change = object({{"index", p["index"]}, {"name", name}, {"value", 0.}});
            call("set_parameter", change); deterministicChanges.add(change);
        }
    }
    const auto original = call("get_state"); MemoryBlock state; require(state.fromBase64Encoding(original.toString()), "state decode");
    auto restored = call("set_state", original);
    direct.instance->setStateInformation(state.getData(), int(state.getSize()));
    int param = -1; for (auto* p : direct.instance->getParameters()) if (p->isAutomatable() && p->getNumSteps() > 2) { param = p->getParameterIndex(); break; }
    require(param >= 0, "no writable parameter");
    const auto originalValue = call("get_parameter", param);
    auto write = call("set_parameter", object({{"index", param}, {"value", .37}}));
    auto readBack = call("get_parameter", param);
    auto childChange = call("child_parameter", object({{"index", param}, {"value", .61}}));
    auto childReadBack = call("get_parameter", param);
    call("set_state", original); auto restoredParameter = call("get_parameter", param);
    Plugin twin(path); twin.instance->setStateInformation(state.getData(), int(state.getSize()));
    Shared silent; silent.frames = 256;
    // Let controller smoothing and free-running setup settle before the first
    // note. State blocks do not necessarily serialize those transient ramps.
    for (int b = 0; b < 512; ++b) {
        direct.process(silent); twin.process(silent);
        const auto generation = ++audioSequence;
        InterlockedExchange64(&slot.s->request, generation); SetEvent(slot.request);
        require(audioWaiter.wait(slot, child.process, generation, 5, 1.e6), "comparison preroll");
    }
    // Independent fresh instances restored from one child state. Both get identical
    // block order and MIDI sample offsets, without a hardware AudioDeviceManager.
    Mmcss mm; Waiter waiter; std::vector<double> roundtrip;
    int64_t unequal = 0, baselineUnequal = 0, samples = 0; double maxDiff = 0, baselineMaxDiff = 0, baselineDiffEnergy = 0, energy = 0, directEnergy = 0, diffEnergy = 0, inputDiffEnergy = 0;
    bool watchdog = false; Shared local, twinBlock;
    for (int b = 0; b < 384; ++b) {
        local.frames = 256; local.midiNote = b == 0 ? 60 : b == 300 ? -2 : -1; slot.s->midiNote = local.midiNote;
        for (int ch = 0; ch < 2; ++ch) for (int f = 0; f < 256; ++f) {
            const float x = float(.1 * std::sin((b * 256 + f) * (ch ? .037 : .023)));
            local.input[ch][f] = slot.s->input[ch][f] = x;
        }
        std::memcpy(&twinBlock, &local, sizeof(local)); direct.process(local); twin.process(twinBlock);
        const auto generation = ++audioSequence;
        const auto start = ticks(); InterlockedExchange64(&slot.s->request, generation); SetEvent(slot.request);
        if (!waiter.wait(slot, child.process, generation, 5, 1.e6)) { watchdog = true; break; }
        roundtrip.push_back(micros(ticks() - start));
        for (int ch = 0; ch < 2; ++ch) for (int f = 0; f < 256; ++f) {
            const double a = local.output[ch][f], v = slot.s->output[ch][f], d = std::abs(a - v);
            const double baselineDiff = std::abs(a - twinBlock.output[ch][f]); baselineUnequal += a != twinBlock.output[ch][f];
            baselineMaxDiff = std::max(baselineMaxDiff, baselineDiff); baselineDiffEnergy += baselineDiff * baselineDiff;
            require(std::isfinite(a) && std::isfinite(v), "nonfinite plugin output");
            unequal += a != v; maxDiff = std::max(maxDiff, d); energy += v*v; directEnergy += a*a; diffEnergy += d*d; ++samples;
            const auto inputDiff = v - local.input[ch][f]; inputDiffEnergy += inputDiff * inputDiff;
        }
    }
    auto finalMetadata = call("describe"); var windowResult;
    if (window) {
        // Dedicated probe host window: never attach to or minimise a user's window.
        const auto previousForeground = GetForegroundWindow();
        HWND owner = CreateWindowExW(0, L"STATIC", L"AI for Music - isolation phase 0 host", WS_OVERLAPPEDWINDOW,
            30, 30, 440, 180, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        require(owner != nullptr, "probe host window");
        ShowWindow(owner, SW_SHOWNOACTIVATE);
        try {
            auto opened = call("open_editor", int64(reinterpret_cast<intptr_t>(owner)));
            HWND editor = reinterpret_cast<HWND>(uintptr_t(int64(opened["hwnd"])));
            const auto before = call("pump_editor", 50);
            bool above = false; for (HWND h = GetWindow(owner, GW_HWNDPREV); h; h = GetWindow(h, GW_HWNDPREV)) if (h == editor) above = true;
            ShowWindow(owner, SW_MINIMIZE); pump(50); const bool ownerMinimized = IsIconic(owner) != 0; auto minimized = call("pump_editor", 100);
            ShowWindow(owner, SW_SHOWNOACTIVATE); pump(50); auto restoredWindow = call("pump_editor", 100);
            const auto focused = call("focus_editor"); call("close_editor");
            windowResult = object({{"opened", opened}, {"before", before}, {"above_owner", above}, {"owner_iconic_after_minimize", ownerMinimized},
                {"while_owner_minimized", minimized}, {"after_restore", restoredWindow}, {"focus", focused},
                {"editor_closed", IsWindow(editor) == 0}, {"host_kind", "dedicated native probe host, not production WebView window"},
                {"keyboard_method", "PostMessage WM_KEYDOWN/WM_CHAR to native editor frame; no physical input or field-edit assertion"}});
        } catch (...) { DestroyWindow(owner); throw; }
        DestroyWindow(owner); if (previousForeground && IsWindow(previousForeground)) SetForegroundWindow(previousForeground);
    }
    call("shutdown"); require(WaitForSingleObject(child.process, 10000) == WAIT_OBJECT_0, "plugin child shutdown");
    return object({{"path", path}, {"metadata", metadata}, {"direct_metadata", directMetadata}, {"final_metadata", finalMetadata},
        {"test_parameter_changes", deterministicChanges}, {"state_bytes", int(state.getSize())}, {"state_restore_bytes", restored}, {"parameter_index", param}, {"original_parameter", originalValue},
        {"parent_write", write}, {"parent_readback", readBack}, {"child_change", childChange}, {"child_readback", childReadBack}, {"restored_parameter", restoredParameter},
        {"samples", int64(samples)}, {"unequal_samples", int64(unequal)}, {"max_abs_difference", maxDiff},
        {"direct_vs_direct_unequal_samples", int64(baselineUnequal)}, {"direct_vs_direct_max_difference", baselineMaxDiff},
        {"direct_vs_direct_difference_rms", std::sqrt(baselineDiffEnergy / std::max<int64_t>(1, samples))},
        {"remote_rms", std::sqrt(energy / std::max<int64_t>(1, samples))}, {"direct_rms", std::sqrt(directEnergy / std::max<int64_t>(1, samples))},
        {"difference_rms", std::sqrt(diffEnergy / std::max<int64_t>(1, samples))}, {"roundtrip", describeStats(std::move(roundtrip), 256.e6/48000)},
        {"output_minus_input_rms", std::sqrt(inputDiffEnergy / std::max<int64_t>(1, samples))},
        {"watchdog", watchdog}, {"parent_mmcss_error", int(mm.error)}, {"child_mmcss_error", int(slot.s->mmcssError)}, {"window", windowResult}});
}
var pluginTest(const var& c) {
    const auto path = c["path"].toString(); const File directory(c["directory"].toString());
    auto result = testOne(path, bool(c["window"]), directory);
    if (path.containsIgnoreCase("Serum")) result.getDynamicObject()->setProperty("deterministic_validation", testOne(path, false, directory, true));
    return result;
}
}
