#include "WebHost.h"
#include "TextSave.h"
#include <charconv>
#include <cmath>
#include <cstring>
#if JUCE_WINDOWS
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif
#include "ScoreFileSave.h"

namespace juce { void setWebView2ZoomFactor(double); } // defined by cmake/juce-webview-zoom.patch

namespace afm {
using namespace juce;
namespace {
// Meter frames contain thousands of doubles. JUCE's general decimal formatter
// dominates their cost. to_chars preserves round-trip precision without locale
// setup or temporary Strings. JUCE still handles string escaping and other types.
void writeMeterJSON(OutputStream& output, const var& value) {
    if (value.isDouble()) {
        const auto number = (double)value;
        if (!std::isfinite(number)) { output << "null"; return; }
        char digits[64];
        const auto converted = std::to_chars(std::begin(digits), std::end(digits), number);
        output.write(digits, (size_t)(converted.ptr - digits));
    } else if (const auto* array = value.getArray()) {
        output << '[';
        for (int index = 0; index < array->size(); ++index) {
            if (index) output << ',';
            writeMeterJSON(output, (*array)[index]);
        }
        output << ']';
    } else if (const auto* object = value.getDynamicObject()) {
        output << '{';
        const auto& properties = object->getProperties();
        for (int index = 0; index < properties.size(); ++index) {
            if (index) output << ',';
            JSON::writeToStream(output, properties.getName(index).toString(), true);
            output << ':';
            writeMeterJSON(output, properties.getValueAt(index));
        }
        output << '}';
    } else JSON::writeToStream(output, value, true);
}
double messageThreadCpuMicros() {
#if JUCE_WINDOWS
    FILETIME created{}, exited{}, kernel{}, user{};
    if (GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) {
        const auto ticks = [](FILETIME time) { return ((uint64)time.dwHighDateTime << 32) | time.dwLowDateTime; };
        return (ticks(kernel) + ticks(user)) * .1;
    }
#endif
    return -1;
}
}
WebHost::WebHost(Session& s, const String& url) : session(s), devUrl(url),
    uiFolder(File::getSpecialLocation(File::currentExecutableFile).getSiblingFile("ui")) {
    session.root.getChildFile(".runtime/webview").createDirectory();
    setOpaque(true);
    juce::setWebView2ZoomFactor(uiZoom());
    browser = std::make_unique<Browser>(*this, options());
    addAndMakeVisible(*browser);
    session.onQuitRequested = [this](const var& event) { browser->emitEventIfBrowserIsVisible("afm_quit_requested", event); };
    session.onActivity = [this](const var& event) { browser->emitEventIfBrowserIsVisible("afm_activity", event); };
    session.onStemModelProgress = [this](const var& event) { browser->emitEventIfBrowserIsVisible("afm_stem_model_progress", event); };
    browser->goToURL(devUrl.isEmpty() ? WebBrowserComponent::getResourceProviderRoot() : devUrl);
    startTimerHz(30);
}
double WebHost::uiZoom() const {
    const double v = session.engine.getPropertyStorage().getPropertiesFile().getDoubleValue("AFM_UI_ZOOM", 1.0);
    return v >= 0.5 && v <= 2.0 ? v : 1.0;
}
WebHost::~WebHost() { stopTimer(); session.onQuitRequested = {}; session.onActivity = {}; session.onStemModelProgress = {}; chooser.reset(); browser.reset(); }
void WebHost::resized() { if (browser) browser->setBounds(getLocalBounds()); }
void WebHost::paint(Graphics& g) { g.fillAll(Colour(0xff0e1014)); }
// JUCE forwards focus to WebView2 (MoveFocus) only on a focus *change*, and the
// controller is created asynchronously, so force a fresh transfer each time.
void WebHost::focusBrowser() {
    if (!browser || !browser->isShowing()) return;
    browser->setWantsKeyboardFocus(true);
    browser->giveAwayKeyboardFocus();
    browser->grabKeyboardFocus();
}
WebBrowserComponent::Options WebHost::options() {
    return WebBrowserComponent::Options()
        .withBackend(WebBrowserComponent::Options::Backend::webview2)
        .withWinWebView2Options(WebBrowserComponent::Options::WinWebView2()
            .withUserDataFolder(session.root.getChildFile(".runtime/webview"))
            .withBackgroundColour(Colour(0xff0e1014)).withStatusBarDisabled())
        .withKeepPageLoadedWhenBrowserIsHidden()
        .withNativeIntegrationEnabled()
        .withNativeFunction("afm_sync_stats", [this](const Array<var>&, Completion complete) {
            complete(object({{"calls", syncCalls}, {"milliseconds", syncMilliseconds},
                {"messages", syncMessages}, {"bytes", syncBytes}}));
        })
        .withNativeFunction("afm_analysis_stats", [this](const Array<var>&, Completion complete) {
            Array<var> frames;
            const auto first = std::max(int64(0), meterFrames - (int64)meterTimings.size());
            for (auto index = first; index < meterFrames; ++index) {
                const auto& frame = meterTimings[(size_t)(index % meterTimings.size())];
                frames.add(object({{"frame", index}, {"collectionMicros", frame.collection},
                    {"serializationAndEmitMicros", frame.emission}, {"totalMicros", frame.total}}));
            }
            complete(object({{"frames", frames}, {"count", meterFrames},
                {"threadCpuMicros", messageThreadCpuMicros()},
                {"monotonicMicros", Time::getMillisecondCounterHiRes() * 1000}}));
        })
        .withNativeFunction("afm_request", [this](const Array<var>& args, Completion complete) {
            const auto request = args.size() == 1 ? args[0] : var();
            if (request["method"].toString() == "file.save_text") { saveText(request, std::move(complete)); return; }
            if (request["method"].toString() == "file.save_binary" || request["method"].toString() == "file.save_score_batch") {
                saveScoreFiles(request, request["method"].toString() == "file.save_score_batch", std::move(complete)); return;
            }
            if (request["method"].toString() == "session.sync") incrementalState = true;
            const auto response = session.request(request, Session::Source::ui);
            // A module script can complete the initial handshake before the page's
            // load callback. Seed only that initial cursor, avoiding a second huge
            // full state; later command pulls and event cursors stay independent.
            if (incrementalState && stateRevision < 0 && (bool)response["ok"] && request["method"].toString() == "session.sync") {
                const auto update = response["result"];
                stateRevision = update["kind"].toString() == "full" ? (int64)update["state"]["syncRevision"]
                    : update["kind"].toString() == "patch" ? (int64)update["state"]["revision"] : (int64)update["revision"];
            }
            complete(response);
            if (!Session::isReadOnly(request["method"].toString())
                && (request["method"].toString() != "parameter.live" || request["params"]["phase"].toString() == "end")) pushState();
        })
        .withNativeFunction("afm_dialog", [this](const Array<var>& args, Completion complete) { dialog(args, std::move(complete)); })
        .withNativeFunction("afm_window", [this](const Array<var>& args, Completion complete) { windowAction(args, std::move(complete)); })
        .withResourceProvider([this](const String& path) { return resource(path); },
            devUrl.isEmpty() ? std::optional<String>{} : std::optional<String>{URL(devUrl).getScheme() + "://" + URL(devUrl).getDomain()
                + (URL(devUrl).getPort() != 0 ? ":" + String(URL(devUrl).getPort()) : "")});
}
void WebHost::Browser::pageFinishedLoading(const String&) {
    host.loaded = true; host.pushState();
    SafePointer<WebHost> safe(&host);
    MessageManager::callAsync([safe] { if (safe) safe->focusBrowser(); });
}
bool WebHost::Browser::pageAboutToLoad(const String& url) {
    const bool allowed = url == "about:blank" || url.startsWith(WebBrowserComponent::getResourceProviderRoot())
        || (host.devUrl.isNotEmpty() && URL(url).getScheme() == URL(host.devUrl).getScheme()
            && URL(url).getDomain() == URL(host.devUrl).getDomain() && URL(url).getPort() == URL(host.devUrl).getPort());
    if (allowed) {
        host.loaded = false; host.stateRevision = -1; host.incrementalState = false;
    }
    return allowed;
}
std::optional<WebBrowserComponent::Resource> WebHost::resource(const String& requested) const {
    auto path = URL::removeEscapeChars(requested.upToFirstOccurrenceOf("?", false, false));
    while (path.startsWithChar('/')) path = path.substring(1);
    if (path.isEmpty()) path = "index.html";
    if (path.containsChar(':') || path.containsChar('\\') || path.contains("..")) return {};
    auto file = uiFolder.getChildFile(path);
    if (!file.isAChildOf(uiFolder)) return {};
    if (!file.existsAsFile()) {
        if (path != "index.html") return {};
        const String fallback = "<!doctype html><html><meta charset='utf-8'><style>body{background:#0e1014;color:#d4d8df;font:16px system-ui;padding:40px}</style><h1>AI for Music</h1><p>The native host is ready. Build ui/ with scripts/build.ps1 or launch with --dev-ui http://localhost:5173.</p></html>";
        WebBrowserComponent::Resource result;
        result.mimeType = "text/html"; result.data.resize(fallback.getNumBytesAsUTF8());
        std::memcpy(result.data.data(), fallback.toRawUTF8(), result.data.size());
        return result;
    }
    static const std::map<String, String> mime{{".html", "text/html"}, {".js", "text/javascript"}, {".mjs", "text/javascript"},
        {".css", "text/css"}, {".svg", "image/svg+xml"}, {".woff2", "font/woff2"}, {".woff", "font/woff"},
        {".png", "image/png"}, {".json", "application/json"}, {".map", "application/json"}, {".jpg", "image/jpeg"}, {".ico", "image/x-icon"}};
    auto type = mime.find(file.getFileExtension().toLowerCase());
    MemoryBlock bytes;
    if (!file.loadFileAsData(bytes)) return {};
    WebBrowserComponent::Resource result;
    result.mimeType = type != mime.end() ? type->second : "application/octet-stream";
    result.data.resize(bytes.getSize());
    std::memcpy(result.data.data(), bytes.getData(), bytes.getSize());
    return result;
}
void WebHost::saveText(const var& request, Completion complete) {
    const auto p = request["params"];
    auto reply = [this, request, complete](bool ok, const var& result, const String& error = {}) {
        complete(object({{"id", request["id"]}, {"ok", ok}, {"revision", session.snapshot()["revision"]}, {"result", result}, {"error", error}}));
    };
    try {
        const auto extension = textSaveExtension(p);
        require(!chooser, "Another file dialog is open");
        const auto name = File::createLegalFileName(p["suggestedName"].toString());
        chooser = std::make_unique<FileChooser>("Save text export", session.projectFolder.getChildFile(name.isEmpty() ? "Score" : name).withFileExtension(extension), "*." + extension);
        SafePointer<WebHost> safe(this);
        chooser->launchAsync(FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::warnAboutOverwriting,
            [safe, p, reply](const FileChooser& fc) {
                if (!safe) return;
                try { reply(true, fc.getResult() == File() ? object({{"cancelled", true}}) : saveTextFile(safe->session, p, fc.getResult(), true)); }
                catch (const std::exception& e) { reply(false, var(), e.what()); }
                MessageManager::callAsync([safe] { if (safe) safe->chooser.reset(); });
            });
    } catch (const std::exception& e) { reply(false, var(), e.what()); }
}
void WebHost::saveScoreFiles(const var& request, bool batch, Completion complete) {
    auto reply = [this, request, complete](bool ok, const var& result, const String& error = {}) {
        complete(object({{"id", request["id"]}, {"ok", ok}, {"revision", session.revision}, {"result", result}, {"error", error}}));
    };
    try {
        require(!chooser, "Another file dialog is open");
        auto files = batch ? scoreFiles::decodeBatch(request["params"])
            : std::vector<scoreFiles::Export>{ scoreFiles::decode(request["params"], true) };
        chooser = std::make_unique<FileChooser>(batch ? "Choose score export folder" : "Save PDF score",
            batch ? session.projectFolder : session.projectFolder.getChildFile(scoreFiles::filename(files.front())), batch ? "*" : "*.pdf");
        const int flags = batch ? FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories
            : FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::warnAboutOverwriting;
        SafePointer<WebHost> safe(this);
        chooser->launchAsync(flags, [safe, batch, files = std::move(files), reply](const FileChooser& fc) {
            if (!safe) return;
            try {
                const auto file = fc.getResult();
                reply(true, file == File() ? object({{"cancelled", true}}) : batch
                    ? scoreFiles::saveBatch(safe->session, files, file, true)
                    : scoreFiles::save(safe->session, files.front(), file, true));
            } catch (const std::exception& error) { reply(false, var(), error.what()); }
            MessageManager::callAsync([safe] { if (safe) safe->chooser.reset(); });
        });
    } catch (const std::exception& error) { reply(false, var(), error.what()); }
}
void WebHost::dialog(const Array<var>& args, Completion complete) {
    if (args.size() != 1 || chooser) { complete(var()); return; }
    auto kind = args[0]["kind"].toString();
    String filter = "*", title = args[0]["title"].toString();
    int flags = FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles;
    if (kind == "open_project") filter = "*.aimusic";
    else if (kind == "import_audio") filter = "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg";
    else if (kind == "import_midi") filter = "*.mid;*.midi";
    else if (kind == "export_midi") { filter = "*.mid"; flags = FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles; }
    else if (kind == "choose_plugin") { filter = "*.vst3;*.dll"; flags |= FileBrowserComponent::canSelectDirectories; }
    else if (kind == "choose_plugin_folder" || kind == "choose_folder") flags = FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories;
    else if (kind == "open_archive") filter = "*.zip";
    else if (kind == "open_instrument") filter = "*.sfz;*.sf2";
    else if (kind == "save_archive") { filter = "*.zip"; flags = FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::warnAboutOverwriting; }
    else if (kind == "save_project_as") flags = FileBrowserComponent::saveMode | FileBrowserComponent::canSelectDirectories;
    else { complete(var()); return; }
    if (title.isEmpty()) title = kind.replaceCharacter('_', ' ');
    chooser = std::make_unique<FileChooser>(title, kind == "export_midi"
        ? session.projectFolder.getNonexistentChildFile("MIDI", ".mid", false) : session.projectFolder, filter);
    SafePointer<WebHost> safe(this);
    chooser->launchAsync(flags, [safe, complete = std::move(complete)](const FileChooser& fc) {
        auto file = fc.getResult();
        complete(file == File() ? var() : var(file.getFullPathName()));
        // Destroy the chooser after its own callback has unwound.
        MessageManager::callAsync([safe] { if (safe) safe->chooser.reset(); });
    });
}
void WebHost::windowAction(const Array<var>& args, Completion complete) {
    auto action = args.size() == 1 ? args[0]["action"].toString() : String();
    if (action == "zoom" || action == "get_zoom") {
        // Interface size (WebView2 zoom factor), stored with the engine settings so it applies at startup.
        if (action == "zoom") {
            const double factor = (double)args[0]["factor"];
            if (!(factor >= 0.5 && factor <= 2.0)) { complete(uiZoom()); return; }
            auto& props = session.engine.getPropertyStorage().getPropertiesFile();
            props.setValue("AFM_UI_ZOOM", factor);
            props.saveIfNeeded();
            juce::setWebView2ZoomFactor(factor);
        }
        complete(uiZoom());
        return;
    }
    if (action == "reveal_export") {
        try {
            const auto job = session.jobStatus(args[0]["jobId"].toString());
            const auto path = job["result"]["path"].toString();
            if (!(bool)job["running"] && (bool)job["result"]["ok"] && File::isAbsolutePath(path)) {
                const File file(path);
                if (file.exists()) {
                    complete(true);
                    MessageManager::callAsync([file] { file.revealToUser(); });
                    return;
                }
            }
        } catch (const std::exception&) {}
        complete(false);
        return;
    }
    complete(true);
    if (auto* window = findParentComponentOfClass<DocumentWindow>()) {
        if (action == "minimize") window->setMinimised(true);
        else if (action == "toggle_maximize") window->setFullScreen(!window->isFullScreen());
        else if (action == "close") MessageManager::callAsync([] { JUCEApplication::getInstance()->systemRequestedQuit(); });
    }
}
void WebHost::pushState() {
    const juce::MessageManager::ScopedTaskObservation task("webhost.push_state");
    if (session.isRequestActive() || !loaded || !browser->isShowing()) return;
    const auto started = Time::getMillisecondCounterHiRes();
    const ScopeGuard measure([&] { ++syncCalls; syncMilliseconds += Time::getMillisecondCounterHiRes() - started; });
    auto update = session.syncState(stateRevision);
    if (update["kind"].toString() == "unchanged") return;
    if (!incrementalState && update["kind"].toString() == "patch") update = session.syncState();
    const auto state = update["state"];
    const bool patch = update["kind"].toString() == "patch";
    stateRevision = patch ? (int64)state["revision"] : (int64)state["syncRevision"];
    ++syncMessages; syncBytes += (int64)JSON::toString(state, true).getNumBytesAsUTF8();
    browser->emitEventIfBrowserIsVisible(patch ? "afm_state_patch" : "afm_state", state);
}
/** Does any built-in device in a meter sample report sounding voices or a live scope trace? */
static bool instrumentsSounding(const var& levels) {
    if (const auto* devices = levels["plugins"].getDynamicObject())
        for (const auto& entry : devices->getProperties()) {
            if ((int)entry.value.getProperty("voices", 0) > 0) return true;
            if (const auto* trace = entry.value.getProperty("scope", var()).getArray(); trace && !trace->isEmpty()) return true;
        }
    return false;
}
void WebHost::timerCallback() {
    const juce::MessageManager::ScopedTaskObservation task("webhost.timer");
    if (session.isRequestActive()) return;
    const auto started = Time::getMillisecondCounterHiRes();
    auto transport = session.transportSnapshot();
    const bool playing = transport["playing"];
    auto levels = meters.sample(session, playing);
    const auto collected = Time::getMillisecondCounterHiRes();
    double emissionMicros = 0;
    // Built-in instruments played live (keyboard / MIDI input, transport stopped) keep their displays moving: meters
    // flow while any of them sounds and for half a second after, so envelopes and scopes settle back to rest.
    if (instrumentsSounding(levels)) liveTail = 15;
    else if (liveTail > 0) --liveTail;
    // An armed track keeps the stream going while stopped too: its header shows the input level before a take.
    const bool armedInputs = levels["recording"].isObject();
    const bool emitMeters = loaded && (playing || wasPlaying || liveTail > 0 || armedInputs) && browser->isVisible();
    if (loaded) {
        browser->emitEventIfBrowserIsVisible("afm_transport", transport);
        if (emitMeters) {
            const auto beforeEmit = Time::getMillisecondCounterHiRes();
            MemoryOutputStream encoded(65536);
            writeMeterJSON(encoded, levels);
            // Build the string in the WebView, avoiding a second native pass
            // escaping every character of the large numeric payload.
            browser->evaluateJavascript("window.__JUCE__.backend.emitByBackend(\"afm_meters\",JSON.stringify("
                + encoded.toUTF8() + "));");
            emissionMicros = (Time::getMillisecondCounterHiRes() - beforeEmit) * 1000;
        }
        if (++ticks % 6 == 0) pushState();
    }
    wasPlaying = playing;
    if (emitMeters) {
        meterTimings[(size_t)(meterFrames % meterTimings.size())] = {
            (collected - started) * 1000, emissionMicros, (Time::getMillisecondCounterHiRes() - started) * 1000};
        ++meterFrames;
    }
}
}
