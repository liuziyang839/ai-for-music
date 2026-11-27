#include "PluginIsolation.h"
#include "PluginManagement.h"
#include "RemotePluginInstance.h"
#include "Session.h"
#include "PluginArchitecture.h"
#include <atomic>
#include <map>
#include <process.h>
#include <cstring>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace afm {
using namespace juce;
namespace {
constexpr auto isolatedFormat = "AFM Per Instance";
constexpr auto isolatedVst2Format = "AFM Per Instance VST2";
std::atomic<uintptr_t> editorOwner{0};
File historyFile;
var history;
std::map<String, int> observedCrashes, runCrashes;
String key(const PluginDescription& d) { return d.createIdentifierString(); }

// This journal is written only by an actual unhandled exception on a thread
// currently inside a native plugin call. TerminateProcess/forced kills write none.
struct NativeBreadcrumb { std::wstring path; std::string payload; };
struct NativeCrashHeader {
    char magic[8];
    uint32_t exceptionCode, payloadBytes;
    uint64_t at;
    uint32_t pid, reserved;
};
static_assert(sizeof(NativeCrashHeader) == 32);
thread_local NativeBreadcrumb* activeNativeBreadcrumb = nullptr;
File nativeJournalRoot;
LPTOP_LEVEL_EXCEPTION_FILTER previousNativeExceptionFilter = nullptr;
volatile LONG writingNativeCrash = 0;

LONG WINAPI nativeExceptionFilter(EXCEPTION_POINTERS* exception) noexcept {
    auto* context = activeNativeBreadcrumb;
    if (!context || !exception || !exception->ExceptionRecord)
        return previousNativeExceptionFilter ? previousNativeExceptionFilter(exception) : EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedCompareExchange(&writingNativeCrash, 1, 0) != 0) return EXCEPTION_CONTINUE_SEARCH;
    FILETIME now; GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER ticks; ticks.LowPart = now.dwLowDateTime; ticks.HighPart = now.dwHighDateTime;
    const NativeCrashHeader header{{'A','F','M','N','C','0','1',0}, exception->ExceptionRecord->ExceptionCode,
        (uint32_t)context->payload.size(), ticks.QuadPart / 10000 - 11644473600000ULL, GetCurrentProcessId(), 0};
    const auto file = CreateFileW(context->path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        bool ok = WriteFile(file, &header, sizeof(header), &written, nullptr) && written == sizeof(header);
        if (ok) ok = WriteFile(file, context->payload.data(), header.payloadBytes, &written, nullptr)
            && written == header.payloadBytes;
        if (ok) FlushFileBuffers(file);
        CloseHandle(file);
        if (!ok) DeleteFileW(context->path.c_str());
    }
    // Preserve default fatal-exception termination after recording the active call.
    return previousNativeExceptionFilter ? previousNativeExceptionFilter(exception) : EXCEPTION_CONTINUE_SEARCH;
}
std::shared_ptr<NativeBreadcrumb> makeNativeBreadcrumb(const PluginDescription& description, const char* phase, const String& instanceId) {
    auto context = std::make_shared<NativeBreadcrumb>();
    context->path = nativeJournalRoot.getChildFile("native-" + Uuid().toString() + ".pending").getFullPathName().toWideCharPointer();
    context->payload = JSON::toString(object({{"pluginId", key(description)}, {"instanceId", instanceId},
        {"name", description.name}, {"version", description.version}, {"phase", phase}, {"mode", "in_process"}}), true).toStdString();
    return context;
}
struct NativeCallScope {
    NativeBreadcrumb* previous;
    explicit NativeCallScope(NativeBreadcrumb* context) : previous(activeNativeBreadcrumb) { activeNativeBreadcrumb = context; }
    ~NativeCallScope() { activeNativeBreadcrumb = previous; }
};
void mergeNativeCrashJournals() {
    Array<var> events;
    if (auto* old = history["_events"].getArray()) events = *old;
    Array<File> consumed;
    bool changed = false;
    for (const auto& file : nativeJournalRoot.findChildFiles(File::findFiles, false, "native-*.pending")) {
        MemoryBlock bytes;
        if (!file.loadFileAsData(bytes) || bytes.getSize() < sizeof(NativeCrashHeader)) { file.deleteFile(); continue; }
        NativeCrashHeader header;
        std::memcpy(&header, bytes.getData(), sizeof(header));
        if (std::memcmp(header.magic, "AFMNC01", 8) != 0 || header.payloadBytes > 1024 * 1024
            || bytes.getSize() != sizeof(header) + header.payloadBytes) { file.deleteFile(); continue; }
        const auto details = JSON::parse(String::fromUTF8((const char*)bytes.getData() + sizeof(header), (int)header.payloadBytes));
        const auto pluginKey = details["pluginId"].toString();
        if (!details.isObject() || pluginKey.isEmpty()) { file.deleteFile(); continue; }
        consumed.add(file);
        bool duplicate = false;
        for (const auto& event : events) if (event["nativeJournalId"].toString() == file.getFileName()) { duplicate = true; break; }
        if (duplicate) continue;
        const int count = (int)history.getProperty(Identifier(pluginKey), var());
        history.getDynamicObject()->setProperty(pluginKey, count + 1);
        auto event = object({{"pluginId", pluginKey}, {"instanceId", details["instanceId"]}, {"name", details["name"]},
            {"version", details["version"]}, {"phase", details["phase"]}, {"mode", "in_process"},
            {"at", (int64)header.at}, {"exitCode", (int64)header.exceptionCode}, {"exitCodePending", false},
            {"reason", "native_unhandled_exception"}, {"generation", 0}, {"pid", (int64)header.pid},
            {"nativeJournalId", file.getFileName()}});
        events.add(event); changed = true;
    }
    while (events.size() > 256) events.remove(0);
    bool persisted = !changed;
    if (changed) {
        history.getDynamicObject()->setProperty("_events", events);
        TemporaryFile temp(historyFile);
        persisted = temp.getFile().replaceWithText(JSON::toString(history)) && temp.overwriteTargetFileWithTemporary();
    }
    if (persisted) for (const auto& file : consumed) file.deleteFile();
}

remotePlugin::GroupRoute unpackRoute(PluginDescription& original) {
    const auto metadata = JSON::parse(original.descriptiveName);
    original.descriptiveName = metadata["descriptiveName"].toString();
    return {metadata["scope"].toString(), metadata["grouping"].toString(),
            metadata["key"].toString(), metadata["instanceId"].toString(), (bool)metadata["offline"]};
}

class IsolationFormat final : public AudioPluginFormat {
public:
    explicit IsolationFormat(bool vst2 = false) : isVst2(vst2) {}
    String getName() const override { return isVst2 ? isolatedVst2Format : isolatedFormat; }
    void findAllTypesForFile(OwnedArray<PluginDescription>&, const String&) override {}
    // JUCE consults this predicate for known-description creation as well as scans.
    // Only our transient decorated format name can select this factory; the format
    // never scans or publishes descriptions into the catalog.
    bool fileMightContainThisPluginType(const String& identifier) override { return identifier.isNotEmpty(); }
    String getNameOfPluginFromIdentifier(const String&) override { return {}; }
    bool pluginNeedsRescanning(const PluginDescription&) override { return false; }
    bool doesPluginStillExist(const PluginDescription&) override { return true; }
    bool canScanForPlugins() const override { return false; }
    bool isTrivialToScan() const override { return false; }
    StringArray searchPathsForPlugins(const FileSearchPath&, bool, bool) override { return {}; }
    FileSearchPath getDefaultLocationsToSearch() override { return {}; }
    bool requiresUnblockedMessageThreadDuringCreation(const PluginDescription&) const override { return false; }
private:
    bool isVst2;
    void createPluginInstance(const PluginDescription& decorated, double rate, int frames, PluginCreationCallback done) override {
        auto original = decorated;
        original.pluginFormatName = isVst2 ? "VST" : "VST3";
        String error;
        const auto route = unpackRoute(original);
        auto instance = remotePlugin::create(original, rate, frames, error, route);
        done(std::move(instance), error);
    }
};
}

void installPluginIsolation(tracktion::Engine& engine, const File& runtimeRoot) {
    runtimeRoot.createDirectory();
    remotePlugin::configure(runtimeRoot);
    nativeJournalRoot = runtimeRoot.getChildFile("native-crashes");
    nativeJournalRoot.createDirectory();
    static bool exceptionFilterInstalled = false;
    if (!exceptionFilterInstalled) {
        previousNativeExceptionFilter = SetUnhandledExceptionFilter(nativeExceptionFilter);
        SetErrorMode(GetErrorMode() | SEM_NOGPFAULTERRORBOX);
        exceptionFilterInstalled = true;
    }
    const auto nextHistory = runtimeRoot.getChildFile("plugin-crashes.json");
    if (historyFile != nextHistory) {
        historyFile = nextHistory;
        history = JSON::parse(historyFile.loadFileAsString());
        if (!history.isObject()) history = object({});
        observedCrashes.clear(); runCrashes.clear();
        mergeNativeCrashJournals();
    }
    auto& manager = engine.getPluginManager();
    auto nativeFactory = manager.createPluginInstance;
    manager.createPluginInstance = [nativeFactory = std::move(nativeFactory)](
        const PluginDescription& request, double rate, int frames, String& error) {
        if (request.pluginFormatName == "VST" && pluginBinaryBits(File(request.fileOrIdentifier)) != 64) {
            error = "Only 64-bit VST2 plugins are supported";
            return std::unique_ptr<AudioPluginInstance>();
        }
        if (request.pluginFormatName == isolatedFormat || request.pluginFormatName == isolatedVst2Format) {
            auto original = request;
            original.pluginFormatName = request.pluginFormatName == isolatedVst2Format ? "VST" : "VST3";
            const auto route = unpackRoute(original);
            return remotePlugin::create(original, rate, frames, error, route);
        }
        if (request.pluginFormatName == "VST3" || request.pluginFormatName == "VST") {
            auto breadcrumb = makeNativeBreadcrumb(request, "loading", {});
            NativeCallScope call(breadcrumb.get());
            return nativeFactory(request, rate, frames, error);
        }
        return nativeFactory(request, rate, frames, error);
    };
    // Async ExternalPlugin creation calls JUCE's manager directly. Keep the same
    // transient format route there, while synchronous creation uses our wrapper.
    manager.pluginFormatManager.addFormat(std::make_unique<IsolationFormat>());
    manager.pluginFormatManager.addFormat(std::make_unique<IsolationFormat>(true));
}

bool validPluginIsolationGrouping(const String& name) {
    return name == "instance" || name == "manufacturer" || name == "track" || name == "shared";
}

String pluginIsolationGrouping(const tracktion::ExternalPlugin& plugin) {
    if (effectivePluginIsolationMode(plugin) != "per_instance") return {};
    const auto saved = plugin.state[pluginIsolationGroupingProperty].toString();
    return validPluginIsolationGrouping(saved) ? saved : String("instance");
}

void setPluginIsolationMode(ValueTree state, const String& mode, const String& grouping) {
    // Hosts with the phase-1 proxy understand the original property but cannot
    // reproduce these routes. They can load the saved native instance directly.
    state.setProperty(pluginIsolationModeProperty, "in_process", nullptr);
    if (mode == "per_instance") state.setProperty(pluginIsolationRoutingModeProperty, mode, nullptr);
    else state.removeProperty(pluginIsolationRoutingModeProperty, nullptr);
    if (mode == "per_instance" && grouping != "instance")
        state.setProperty(pluginIsolationGroupingProperty, grouping, nullptr);
    else state.removeProperty(pluginIsolationGroupingProperty, nullptr);
}

String effectivePluginIsolationMode(const tracktion::ExternalPlugin& plugin) {
    if ((bool)plugin.state["AFM_ARA_INSTANCE"]) return "in_process";
    const auto saved = plugin.state.getProperty(pluginIsolationRoutingModeProperty,
                                                plugin.state[pluginIsolationModeProperty]).toString();
    return saved.isNotEmpty() ? saved : plugin.desc.pluginFormatName == "VST" ? "per_instance" : "in_process";
}
PluginDescription isolatedCreationDescription(tracktion::ExternalPlugin& plugin, const PluginDescription& original) {
    auto decorated = original;
    const auto grouping = pluginIsolationGrouping(plugin);
    if (grouping.isNotEmpty() && (original.pluginFormatName == "VST3" || original.pluginFormatName == "VST")) {
        decorated.pluginFormatName = original.pluginFormatName == "VST" ? isolatedVst2Format : isolatedFormat;
        const auto instanceId = plugin.itemID.toString();
        auto groupKey = instanceId;
        if (grouping == "manufacturer") {
            const auto manufacturer = original.manufacturerName.trim().toLowerCase();
            groupKey = manufacturer.isNotEmpty() ? manufacturer : "unknown:" + instanceId;
        } else if (grouping == "track") {
            groupKey = plugin.state.getProperty(pluginIsolationTrackProperty, "master").toString();
            for (auto parent = plugin.state.getParent(); parent.isValid(); parent = parent.getParent()) {
                if (tracktion::TrackList::isTrack(parent)) {
                    groupKey = tracktion::EditItemID::fromID(parent).toString();
                    break;
                }
            }
        } else if (grouping == "shared") {
            groupKey = "shared";
        }
        decorated.descriptiveName = JSON::toString(object({{"descriptiveName", original.descriptiveName},
            {"scope", String::toHexString((int64)(uintptr_t)&plugin.edit)}, {"grouping", grouping},
            {"key", groupKey}, {"instanceId", instanceId}, {"offline", plugin.edit.getEditRole() == tracktion::Edit::forRendering}}), true);
    }
    return decorated;
}
std::shared_ptr<void> createNativePluginCallContext(tracktion::ExternalPlugin& plugin) {
    if (remotePlugin::isRemote(plugin.getAudioPluginInstance())) return {};
    return makeNativeBreadcrumb(plugin.desc, "processing", plugin.itemID.toString());
}
void* enterNativePluginCall(void* context) noexcept {
    auto* previous = activeNativeBreadcrumb;
    activeNativeBreadcrumb = static_cast<NativeBreadcrumb*>(context);
    return previous;
}
void leaveNativePluginCall(void* previous) noexcept { activeNativeBreadcrumb = static_cast<NativeBreadcrumb*>(previous); }
void setPluginEditorOwner(uintptr_t owner) { editorOwner.store(owner, std::memory_order_release); }
uintptr_t pluginEditorOwner() { return editorOwner.load(std::memory_order_acquire); }
int previousPluginCrashCount(const PluginDescription& d) {
    return history.isObject() ? (int)history.getProperty(Identifier(key(d)), var()) : 0;
}
int64 lastPluginCrashAt(const PluginDescription& d) {
    const auto pluginKey = key(d);
    int64 at = 0;
    if (auto* events = history["_events"].getArray())
        for (const auto& event : *events)
            if (event["pluginId"].toString() == pluginKey) at = jmax(at, (int64)event["at"]);
    return at;
}
void resetPluginCrashObservation(const String& instanceId) { observedCrashes.erase(instanceId); }
bool notePluginIsolationChange(tracktion::ExternalPlugin& plugin) {
    auto* instance = plugin.getAudioPluginInstance();
    if (!remotePlugin::isRemote(instance)) return false;
    const auto status = remotePlugin::status(*instance);
    const int count = (int)status["crashCount"];
    auto& seen = observedCrashes[plugin.itemID.toString()];
    const auto pluginKey = key(plugin.desc);
    const auto instanceId = plugin.itemID.toString();
    // The old generation's identity/exit survives publishing a replacement.
    // A status poll can discover a timeout before the supervisor reaps it.
    const auto fault = status["lastFault"];
    const bool hasFault = fault.isObject() && (int64)fault["generation"] > 0;
    const var generation = hasFault ? fault["generation"] : status["generation"];
    const var pid = hasFault ? fault["pid"] : status["pid"];
    const var code = hasFault ? fault["exitCode"] : status["exitCode"];
    const bool exitKnown = (code.isInt() || code.isInt64()) && (int64)code != 259; // STILL_ACTIVE
    auto reason = hasFault ? fault["reason"].toString() : status["reason"].toString();
    if (reason.isEmpty()) reason = status["status"].toString();
    Array<var> events;
    if (auto* old = history["_events"].getArray()) events = *old;
    auto persist = [&] {
        history.getDynamicObject()->setProperty("_events", events);
        // Local diagnostic history, deliberately outside the project/undo tree.
        TemporaryFile temp(historyFile);
        if (temp.getFile().replaceWithText(JSON::toString(history))) temp.overwriteTargetFileWithTemporary();
    };
    if (count <= seen) {
        if (count < seen) seen = count;
        for (int i = events.size(); --i >= 0;) {
            const auto& event = events[i];
            if (event["pluginId"].toString() != pluginKey || event["instanceId"].toString() != instanceId
                || event["generation"] != generation || event["pid"] != pid) continue;
            const auto oldCode = event["exitCode"];
            const bool oldPending = oldCode.isVoid() || oldCode.isUndefined()
                || ((oldCode.isInt() || oldCode.isInt64()) && (int64)oldCode == 259);
            const bool updateExit = exitKnown ? oldCode != code : !oldCode.isVoid() && oldPending;
            const bool updateReason = !reason.isEmpty() && event["reason"].toString() != reason;
            if (!updateExit && !updateReason) return false;
            // Preserve prior snapshot objects: replace the immutable event rather
            // than mutating a DynamicObject already referenced by a cached UI row.
            var updated(event.getDynamicObject()->clone().release());
            if (updateExit) {
                updated.getDynamicObject()->setProperty("exitCode", exitKnown ? code : var());
                updated.getDynamicObject()->setProperty("exitCodePending", !exitKnown);
            }
            if (updateReason) updated.getDynamicObject()->setProperty("reason", reason);
            events.set(i, updated);
            persist();
            return true; // metadata invalidation only: counts and time stay unchanged
        }
        return false;
    }
    int increment = count - seen;
    seen = count;
    const auto groupId = status["group"]["id"].toString();
    if (status["grouping"].toString() != "instance")
        for (const auto& event : events)
            if (event["pluginId"] == pluginKey && event["groupId"] == groupId && event["pid"] == pid) {
                // Identical binaries in one child share one exit and one retry.
                increment = 0;
                break;
            }
    runCrashes[pluginKey] += increment;
    history.getDynamicObject()->setProperty(pluginKey, previousPluginCrashCount(plugin.desc) + increment);
    events.add(object({{"pluginId", pluginKey}, {"instanceId", instanceId},
        {"name", plugin.desc.name}, {"version", plugin.desc.version}, {"at", Time::currentTimeMillis()},
        {"exitCode", exitKnown ? code : var()}, {"exitCodePending", !exitKnown}, {"reason", reason},
        {"generation", generation}, {"pid", pid}, {"groupId", groupId}, {"runCrashCount", runCrashes[pluginKey]}}));
    while (events.size() > 256) events.remove(0);
    persist();
    return true;
}
var pluginIsolationStatus(tracktion::ExternalPlugin& plugin) {
    auto* instance = plugin.getAudioPluginInstance();
    const bool requested = effectivePluginIsolationMode(plugin) == "per_instance";
    auto result = remotePlugin::isRemote(instance) ? remotePlugin::status(*instance) : object({
        {"mode", requested ? "per_instance" : "in_process"}, {"grouping", pluginIsolationGrouping(plugin)},
        {"status", plugin.isInitialisingAsync() || plugin.isInitialising() ? "loading" : instance ? "running" : "crashed"},
        {"name", plugin.desc.name}, {"version", plugin.desc.version}, {"generation", 0}, {"crashCount", 0},
        {"pid", instance ? (int64)_getpid() : int64(0)},
        {"latencySamples", instance ? instance->getLatencySamples() : 0}});
    result.getDynamicObject()->setProperty("previousCrashCount", previousPluginCrashCount(plugin.desc));
    result.getDynamicObject()->setProperty("autoReloadBlocked", runCrashes[key(plugin.desc)] >= 3);
    result.getDynamicObject()->setProperty("automaticReload", remotePlugin::isRemote(instance) && runCrashes[key(plugin.desc)] < 3);
    if (auto* events = history["_events"].getArray())
        for (int i = events->size(); --i >= 0;)
            if ((*events)[i]["pluginId"].toString() == key(plugin.desc)) {
                result.getDynamicObject()->setProperty("lastCrash", (*events)[i]);
                break;
            }
    return result;
}
bool reloadPluginIsolation(tracktion::ExternalPlugin& target, String& error) {
    auto* instance = target.getAudioPluginInstance();
    if (!remotePlugin::isRemote(instance)) { error = "Plugin is not isolated"; return false; }
    const auto group = remotePlugin::status(*instance)["group"]["id"].toString();
    juce::ReferenceCountedArray<tracktion::Plugin> keepAlive;
    std::vector<AudioPluginInstance*> processors;
    for (auto* plugin : tracktion::getAllPlugins(target.edit, true)) {
        if (auto* external = dynamic_cast<tracktion::ExternalPlugin*>(plugin)) {
            if (auto* processor = external->getAudioPluginInstance(); remotePlugin::isRemote(processor)) {
                if (isPluginBlocked(*external) && remotePlugin::status(*processor)["group"]["id"].toString() == group) {
                    error = "The isolation group contains a blocked plugin";
                    return false;
                }
                keepAlive.add(plugin);
                processors.push_back(processor);
            }
        }
    }
    return remotePlugin::reloadGroup(*instance, processors, error);
}

void refreshPluginIsolationCache(tracktion::ExternalPlugin& plugin) {
    if (auto* instance = plugin.getAudioPluginInstance(); remotePlugin::isRemote(instance)
        && !plugin.edit.getTransport().isRecording())
        remotePlugin::refreshStateCache(*instance);
}
}
