# Plugin isolation phase 1 product implementation plan

> Gate passed and committed as 12f3760. Execute with delegated implementation and root integration/verification, as required by executing-plans. No phase 2 work began before the four complete paired gates passed.

**Goal:** Ship optional per-instance process isolation with recovery, state/parameter continuity and repeatable fault/real-plugin verification.
**Architecture:** Preserve the default native factory. A transient creation-description decorator selects the remote factory from a project-persisted flag while stored VST3 identity remains unchanged for legacy hosts. A shared graph callback deadline covers all proxies. Control I/O is off the audio/message threads and child GUI messages continue pumping. Cached state and native parameters form one recovery point.
**Tech Stack:** C++20/JUCE/Tracktion, Win32 shared memory/events/pipes/jobs/MMCSS, React/TypeScript, Python/MCP.

## Ownership and integration contract

- Core agent owns src/RemotePluginInstance.* and new src/PluginHost* files, retaining the existing isolationGate fixture interfaces. Production namespace afm::remotePlugin exposes:

```cpp
void configure(const juce::File& runtimeRoot);
std::unique_ptr<juce::AudioPluginInstance> create(const juce::PluginDescription&, double, int, juce::String& error);
int runChild(const juce::StringArray& args);
void beginBlock(double sampleRate, int frames);
bool isRemote(juce::AudioPluginInstance*);
juce::var status(juce::AudioPluginInstance&);
bool reload(juce::AudioPluginInstance&, juce::String& error);
void openEditor(juce::AudioPluginInstance&, uintptr_t owner);
void closeEditor(juce::AudioPluginInstance&);
void refreshStateCache(juce::AudioPluginInstance&);
```

Child invocation is `--plugin-host --remote <config-path>`. Gate child keeps its two-argument mode. Native parameter identities must use HostedAudioProcessorParameter, not generated index IDs. Status schema is `{mode:"per_instance",status:"running"|"crashed"|"unresponsive"|"loading",name,version,generation,crashCount,pid,latencySamples,...}`. State snapshots after faults must use the cached coherent parameter values, not newly failed trigger values. Core sends AudioProcessor change/listener notifications so host snapshots can update.

- Host integration agent owns src/PluginIsolation.*, Session.*, Commands*, Snapshot/StateSync as needed, ai/mcp_server.py and a new cmake/tracktion-plugin-isolation.patch. It consumes the above API; it does not edit core files, Main.cpp or CMakeLists.txt. It sends root exact integration changes required there. Add a generic engine begin-audio-block callback and transient creation-description decorator via the managed Tracktion patch. Stored descriptions remain original VST3. Commands: plugin.isolation.status, plugin.isolation.set {instanceId,mode:"in_process"|"per_instance"}, plugin.isolation.reload {instanceId}; mode switch preserves state and automation, reload creates no undo history. Decide/document mode-switch undo policy. MCP names read_plugin_isolation, set_plugin_isolation, reload_plugin. Snapshot optional plugin.isolation uses the above status schema plus native mode when off. Intercept remote editor open to use child-owned top-level window with host main HWND owner.

- UI/fixture agent owns ui/**, tests/CrashTestPlugin.cpp, cmake/crash-test.cmake, scripts/build-crash-test.ps1. Extend chain, mixer slot, track plugin buttons with fault name/version/reload and mode menu. Build-only AFMCrashTest_VST3 (OFF by default, no installation) offers AV, infinite loop, slow, increasing memory and corrupt state triggers; deterministic audio and parameters, optional latency test parameter. Send root the CMake include needed. No other agent edits these files.

- Root owns Main.cpp/CMakeLists.txt integration, tests/test_isolation_phase1.py and real-plugin acceptance, docs/report updates and all commits. Agents do not commit or run full native builds concurrently; root controls executable publication. UI build and isolated fixture target builds may be coordinated independently.

## Checkpoints

- [x] Implement core: stereo effects/instruments, MIDI, playhead position/BPM/signature/PPQ, bidirectional parameters, state blocks/barrier, latency changes, owned editor, async control, MMCSS <=8 per child, generation quarantine, background termination/reap and separate timeout/exit statuses.
- [x] Implement host factory/persistence/undo/MCP/cache boundaries and local crash history/suggestion; stop auto-reloading a plugin after 3 crashes in this run. Default/legacy behavior remains native.
- [x] Implement all three UI surfaces and build-only crash fixture.
- [x] Build with scripts/build.ps1, compile AFMCrashTest_VST3 and run focused smoke before functional verification.
- [x] Repeatable hosted tests record .runtime/isolation-phase1-verification.json: all faults survive; other-track recording remains continuous; unaffected stems sample-match baseline; recovery matches cache; local/remote WAV sample equality for test plugin/Pro-Q and fixed-random-phase warmed Serum; persisted mode/state and undo/redo; five existing regression suites.
- [x] Sequential real-plugin load/sound/save/reopen for Serum, Pro-Q 3, Kontakt, Omnisphere, Nexus, Ildaeil+AGML2. Use UI only if essential and close immediately; no computer-use clicks. Record truthful failures and suggested main-process exceptions.
- [x] Update README, DEVELOPMENT product boundaries, design status; verify clean diff and cleanup of only our children. Commit logically in English, never push or rewrite history.

## Constraints

Only AIForMusic-Dev changes. No portable QA update or original user project mutation. No real soundcards and no closing user apps. Every test has private workspace/settings. Preserve measured gate executable at build/isolation-phase1-gate-c7331ae9.exe and raw gate commit. CPU GetProcessTimes accounting is not validated actual utilization; preserve cycle counts and state limitations. Any unverified feature/test must be reported accurately.

## Closeout evidence

Final product executable SHA-256 is `a66dd2812635b85288eb7bb71f5ad1d45a861994b43f7095106514969d1fa961`.

- Five consecutive basic runs and all eight product groups passed.
- Deterministic first-block restoration passed ten renders per mode. The preserved pre-fix build produced 254 differing samples in native mode and zero in isolated mode, confirming the stale automation-cache path.
- Sixty automation renders across three latency settings passed with zero sample differences.
- Editor ownership/close, native crash history, controller mappings, five legacy suites and UI checks passed.
- Final six-plugin isolated acceptance completed with five supported versions and Kontakt 6.6.0 not verified for sound-producing patch restoration. The product displays a version-scoped main-process recommendation.
- Omnisphere passes isolated acceptance with native auxiliary outputs retained inside the child. Its additional native-mode diagnostic retained sound but did not establish state continuity after its public parameter set changed.
- Ildaeil plus AGML2 kept one nested instance and 30,321 component bytes through save/reopen and three further saves in both modes.
- Historical eight-group measurements and the measured gate executable remain at commit `12f3760` and the original hash. Product verification and limitations are recorded in `docs/plugin-isolation-phase1-verification.md`.
