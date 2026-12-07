cmake_minimum_required(VERSION 3.24)
project(AIForMusic VERSION 0.1.0 LANGUAGES C CXX)
option(AFM_ENABLE_MIDI_TESTS "Enable guarded headless MIDI injection/capture" OFF)
option(AFM_ENABLE_STEM_TESTS "Enable guarded stem allocation failure and loopback download fixtures" OFF)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(TE_ADD_EXAMPLES OFF CACHE BOOL "" FORCE)
# Portable MSVC/Ninja can leave this empty; JUCE's WebView2 finder requires it.
if(WIN32 AND NOT CMAKE_SYSTEM_PROCESSOR)
    set(CMAKE_SYSTEM_PROCESSOR AMD64)
endif()
set(JUCE_WEBVIEW2_PACKAGE_LOCATION "${CMAKE_CURRENT_SOURCE_DIR}/.deps/webview2" CACHE PATH "Pinned WebView2 SDK" FORCE)
# Apply the host's timeline extensions to the pinned Tracktion source.
find_package(Git REQUIRED)
set(AFM_ENGINE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.deps/tracktion_engine")
set(AFM_ENGINE_PATCHES
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-quarter-note-meter.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-tempo-map.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-section-splice.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-audio-warp.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-scene-launcher.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-midi-cycle.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-midi-punch.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-midi-recall.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-track-macros.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-midi-articulations.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-mono-inputs.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-plugin-isolation.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-pdc-automation.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-live-parameters.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-automation-modes.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-vca-db.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-native-edit-time.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-midi-mapping.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-midi-realtime.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-midi-consolidation.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-arpeggiator-bypass.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-builtin-pdc.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-realtime-observation.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-pitch-cache.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-ara-host.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-hosted-midi-lifetime.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-hardware-midi-policy.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-hosted-midi-classification.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-follow-actions.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-cue-mix.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-modulators.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-audio-process.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-isolation-routing.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-isolation-groups.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-dynamic-pdc.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-wave-playback-history.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-clip-gain-envelope.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-range-automation.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-shaped-automation-playback.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-midi-expression.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-record-count-in.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-extended-sidechain.patch")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${AFM_ENGINE_PATCHES})
# Later patches touch earlier hunks, so check the most recent patch first.
list(REVERSE AFM_ENGINE_PATCHES)
set(AFM_PENDING_PATCHES)
foreach(AFM_PATCH IN LISTS AFM_ENGINE_PATCHES)
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${AFM_PATCH}"
        WORKING_DIRECTORY "${AFM_ENGINE_DIR}" RESULT_VARIABLE AFM_PATCH_PRESENT OUTPUT_QUIET ERROR_QUIET)
    if(AFM_PATCH_PRESENT STREQUAL "0")
        break()
    endif()
    list(PREPEND AFM_PENDING_PATCHES "${AFM_PATCH}")
endforeach()
foreach(AFM_PATCH IN LISTS AFM_PENDING_PATCHES)
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply "${AFM_PATCH}"
        WORKING_DIRECTORY "${AFM_ENGINE_DIR}" COMMAND_ERROR_IS_FATAL ANY)
endforeach()
# JUCE's browser bridge also serialises native function replies, including large project snapshots.
set(AFM_JUCE_DIR "${AFM_ENGINE_DIR}/modules/juce")
# The WebView2 zoom patch turns off the browser's own Ctrl+wheel / Ctrl+plus zoom; the app sets
# the zoom factor from its interface-size setting instead (setWebView2ZoomFactor).
foreach(AFM_JUCE_PATCH IN ITEMS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/juce-webview-linear-escaping.patch"
                                "${CMAKE_CURRENT_SOURCE_DIR}/cmake/juce-webview-zoom.patch")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${AFM_JUCE_PATCH}")
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply --ignore-space-change --reverse --check "${AFM_JUCE_PATCH}"
        WORKING_DIRECTORY "${AFM_JUCE_DIR}" RESULT_VARIABLE AFM_JUCE_PATCH_PRESENT OUTPUT_QUIET ERROR_QUIET)
    if(NOT AFM_JUCE_PATCH_PRESENT STREQUAL "0")
        execute_process(COMMAND "${GIT_EXECUTABLE}" apply --ignore-space-change "${AFM_JUCE_PATCH}"
            WORKING_DIRECTORY "${AFM_JUCE_DIR}" COMMAND_ERROR_IS_FATAL ANY)
    endif()
endforeach()
add_subdirectory(.deps/tracktion_engine)
set(AFM_MESSAGE_OBSERVER_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/juce-message-thread-observer.patch")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${AFM_MESSAGE_OBSERVER_PATCH}")
execute_process(COMMAND "${GIT_EXECUTABLE}" apply --ignore-space-change --reverse --check "${AFM_MESSAGE_OBSERVER_PATCH}"
    WORKING_DIRECTORY "${AFM_JUCE_DIR}" RESULT_VARIABLE AFM_MESSAGE_OBSERVER_PRESENT OUTPUT_QUIET ERROR_QUIET)
if(NOT AFM_MESSAGE_OBSERVER_PRESENT STREQUAL "0")
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply --ignore-space-change "${AFM_MESSAGE_OBSERVER_PATCH}"
        WORKING_DIRECTORY "${AFM_JUCE_DIR}" COMMAND_ERROR_IS_FATAL ANY)
endif()
juce_set_ara_sdk_path("${CMAKE_CURRENT_SOURCE_DIR}/.deps/ara_sdk")
# Keep legacy idle callbacks alive on JUCE's message thread, including closed editors.
set(AFM_VST2_IDLE_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/juce-vst2-idle.patch")
execute_process(COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${AFM_VST2_IDLE_PATCH}"
    WORKING_DIRECTORY "${AFM_JUCE_DIR}" RESULT_VARIABLE AFM_VST2_IDLE_PRESENT OUTPUT_QUIET ERROR_QUIET)
if(NOT AFM_VST2_IDLE_PRESENT STREQUAL "0")
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply "${AFM_VST2_IDLE_PATCH}"
        WORKING_DIRECTORY "${AFM_JUCE_DIR}" COMMAND_ERROR_IS_FATAL ANY)
endif()
# Preserve native restore rejection across JUCE's legacy dispatcher boundary.
set(AFM_VST2_STATE_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/juce-vst2-state-rejection.patch")
execute_process(COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${AFM_VST2_STATE_PATCH}"
    WORKING_DIRECTORY "${AFM_JUCE_DIR}" RESULT_VARIABLE AFM_VST2_STATE_PRESENT OUTPUT_QUIET ERROR_QUIET)
if(NOT AFM_VST2_STATE_PRESENT STREQUAL "0")
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply "${AFM_VST2_STATE_PATCH}"
        WORKING_DIRECTORY "${AFM_JUCE_DIR}" COMMAND_ERROR_IS_FATAL ANY)
endif()
# Reverse-engineered GPL FST definitions, not the Steinberg VST2 SDK.
juce_set_vst2_sdk_path("${CMAKE_CURRENT_SOURCE_DIR}/third_party/fst")
foreach(AFM_JUCE_PATCH IN ITEMS juce-ara-factory-lifetime.patch juce-vst3-ara-detection.patch juce-isolation-midi-capacity.patch
                                juce-undo-history-time.patch juce-offline-vst3-state.patch)
    set(AFM_JUCE_PATCH_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/${AFM_JUCE_PATCH}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${AFM_JUCE_PATCH_PATH}")
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${AFM_JUCE_PATCH_PATH}"
        WORKING_DIRECTORY "${AFM_JUCE_DIR}" RESULT_VARIABLE AFM_JUCE_PATCH_PRESENT OUTPUT_QUIET ERROR_QUIET)
    if(NOT AFM_JUCE_PATCH_PRESENT STREQUAL "0")
        execute_process(COMMAND "${GIT_EXECUTABLE}" apply "${AFM_JUCE_PATCH_PATH}"
            WORKING_DIRECTORY "${AFM_JUCE_DIR}" COMMAND_ERROR_IS_FATAL ANY)
    endif()
endforeach()
juce_add_gui_app(AIForMusic PRODUCT_NAME "AI for Music" COMPANY_NAME "AI for Music"
    BUNDLE_ID "music.aiformusic.desktop" NEEDS_CURL FALSE NEEDS_WEB_BROWSER TRUE NEEDS_WEBVIEW2 TRUE)
set_target_properties(AIForMusic PROPERTIES OUTPUT_NAME AIForMusic)
target_sources(AIForMusic PRIVATE src/Main.cpp src/CrashDiagnostics.cpp src/MessageThreadDiagnostics.cpp src/Session.cpp src/MidiMapping.cpp src/MidiControllers.cpp src/RealtimeLatencyProbe.cpp src/ControlServer.cpp
    src/WebHost.cpp src/Meters.cpp src/Snapshot.cpp src/StateSync.cpp src/Commands.cpp src/FontOutlines.cpp src/TrackFolders.cpp src/VcaControls.cpp src/CueMix.cpp src/MonitorSection.cpp src/MixerSnapshots.cpp src/ChannelStrip.cpp src/MatchEq.cpp
    src/CommandsClips.cpp src/RangeEdits.cpp src/ClipFades.cpp src/CommandsPlugins.cpp src/CommandsPluginState.cpp src/CommandsAutomation.cpp src/AutomationModes.cpp src/CommandsRecording.cpp src/CommandsRouting.cpp src/SampleLibrary.cpp src/Batch.cpp src/TomiExport.cpp
    src/CommandsInstrument.cpp src/Jobs.cpp src/ExportAudio.cpp src/StemExport.cpp src/TrackRender.cpp src/TakeComp.cpp src/AudioPeaks.cpp src/SampleEditor.cpp src/SampleEditorDSP.cpp src/SampleEditorTimeline.cpp src/SampleEditorPlugin.cpp src/AudioTransients.cpp src/TransientEdits.cpp src/SlicePads.cpp
    src/Presets.cpp src/SongMap.cpp src/TempoMap.cpp src/Arrangement.cpp src/Chain.cpp src/Warp.cpp src/Scenes.cpp src/FollowActions.cpp src/Harmony.cpp
    src/DrumRack.cpp src/DrumPattern.cpp src/MultiPattern.cpp src/SamplerDSP.cpp src/SyntheticDrums.cpp src/BuiltinDynamics.cpp src/BuiltinDynamicsDSP.cpp src/BuiltinMixingDSP.cpp src/BuiltinSynth.cpp src/SynthDSP.cpp src/SynthPresets.cpp src/SynthDesign.cpp src/BuiltinContinuity.cpp
    src/BuiltinAnalysis.cpp src/BuiltinAnalysisDSP.cpp src/PitchTune.cpp src/PitchTuneDSP.cpp src/Groove.cpp src/MidiTakes.cpp src/MidiRecall.cpp src/TrackVersions.cpp src/TrackMacros.cpp src/Modulators.cpp src/ParallelRacks.cpp src/RackZones.cpp
    src/Articulations.cpp src/ProjectRecovery.cpp src/Autosave.cpp src/MidiExchange.cpp src/MidiTools.cpp src/MidiExpressionEdits.cpp src/LogicalEditor.cpp src/Arpeggiator.cpp src/ChordPads.cpp
    tests/RecordingTestDevice.cpp tests/BuiltinHostBenchmark.cpp tests/isolation/EngineGate.cpp src/RemotePluginInstance.cpp src/PluginHost.cpp src/PluginIsolation.cpp
    src/PluginManagement.cpp)
set_source_files_properties(src/MidiMapping.cpp PROPERTIES COMPILE_DEFINITIONS "AFM_ENABLE_MIDI_TESTS=$<BOOL:${AFM_ENABLE_MIDI_TESTS}>")
target_compile_definitions(AIForMusic PRIVATE
    JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_VST=1 JUCE_PLUGINHOST_ARA=1 TRACKTION_ENABLE_ARA=1 JUCE_ASIO=1 FST_DONT_DEPRECATE_UNKNOWN=1
    JUCE_USE_CURL=0 JUCE_WEB_BROWSER=1 JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1 JUCE_MODAL_LOOPS_PERMITTED=1
    TRACKTION_LOG_ENABLED=0 TRACKTION_LOG_DEVICES=0 TRACKTION_AIR_WINDOWS=0 TRACKTION_ENABLE_TIMESTRETCH_SIGNALSMITH=1)
target_sources(AIForMusic PRIVATE src/Analysis.cpp src/AnalysisDSP.cpp src/PitchTrack.cpp src/AnalysisWorker.cpp src/LocalInference.cpp src/BasicPitch.cpp
    src/SmartTempo.cpp src/SmartTempoDSP.cpp src/SongAnalysis.cpp src/SongAnalysisDSP.cpp src/MixAssistant.cpp src/MixAssistantDSP.cpp)
target_sources(AIForMusic PRIVATE src/ChordinoDSP.cpp third_party/chordino/chromamethods.cpp third_party/chordino/nnls.c)
target_sources(AIForMusic PRIVATE src/AiPlayerEngine.cpp src/AiPlayerContext.cpp src/AiPlayers.cpp)
target_sources(AIForMusic PRIVATE src/SCNetInference.cpp src/StemWorker.cpp src/StemSeparation.cpp)
# Scope the application's test switches to stem inference and downloads.
# The standalone probe defines its own inference switch.
set_property(SOURCE src/SCNetInference.cpp src/StemWorker.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    "$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,AIForMusic>:AFM_STEMS_TESTS=$<BOOL:${AFM_ENABLE_STEM_TESTS}>>")
set_source_files_properties(src/SCNetInference.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/.deps/onnxruntime-win-x64-1.23.2/include")
target_sources(AIForMusic PRIVATE src/PitchRender.cpp src/PitchPSOLA.cpp src/PitchEditModel.cpp src/PitchEdits.cpp src/PitchWorker.cpp src/AraEdits.cpp
    .deps/rubberband-4.0.0/single/RubberBandSingle.cpp)
target_include_directories(AIForMusic PRIVATE .deps/rubberband-4.0.0
    .deps/tracktion_engine/modules/tracktion_engine/3rd_party/signalsmith-stretch)
target_compile_definitions(AIForMusic PRIVATE AFM_PITCH_RUBBERBAND=1)
set_source_files_properties(.deps/rubberband-4.0.0/single/RubberBandSingle.cpp PROPERTIES COMPILE_DEFINITIONS "NOMINMAX=1")
set_source_files_properties(src/LocalInference.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/.deps/onnxruntime-win-x64-1.23.2/include")
target_link_libraries(AIForMusic PRIVATE bcrypt tracktion::tracktion_engine tracktion::tracktion_graph
    tracktion::tracktion_core juce::juce_audio_utils juce::juce_audio_processors
    juce::juce_gui_extra juce::juce_dsp juce::juce_cryptography juce_ara_sdk avrt psapi dbghelp dxgi d3d12 dwrite)
if(MSVC)
    target_compile_options(AIForMusic PRIVATE /utf-8 /bigobj /W3 /Zi)
    target_link_options(AIForMusic PRIVATE /DEBUG /OPT:REF /OPT:ICF)
endif()

option(AFM_BUILD_MULTI_OUT_TEST "Build the multi-output VST3 test instrument" OFF)
option(AFM_BUILD_PITCH_BENCH "Build the isolated synthetic vocal engine comparison" OFF)
option(AFM_BUILD_ARA_TEST "Build the JUCE-reference ARA host regression fixture" OFF)
if(AFM_BUILD_ARA_TEST)
    add_executable(AFMAraFactoryProbe tests/AraFactoryProbe.cpp)
    target_include_directories(AFMAraFactoryProbe PRIVATE .deps/ara_sdk/ARA_API
        .deps/tracktion_engine/modules/juce/modules/juce_audio_processors_headless/format_types/VST3_SDK)
    target_link_libraries(AFMAraFactoryProbe PRIVATE ole32)
    if(MSVC)
        target_compile_options(AFMAraFactoryProbe PRIVATE /utf-8 /W3)
    endif()
    juce_add_plugin(AFMAraTest COMPANY_NAME "AI for Music" BUNDLE_ID "music.aiformusic.ara-test"
        PLUGIN_MANUFACTURER_CODE Afmu PLUGIN_CODE Arat FORMATS VST3 PRODUCT_NAME "AFM ARA Test"
        IS_ARA_EFFECT TRUE COPY_PLUGIN_AFTER_BUILD FALSE VST3_AUTO_MANIFEST FALSE)
    target_sources(AFMAraTest PRIVATE tests/AraTestPlugin.cpp)
    target_compile_definitions(AFMAraTest PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_VST3_CAN_REPLACE_VST2=0)
    target_link_libraries(AFMAraTest PRIVATE juce::juce_audio_utils juce::juce_gui_extra juce_ara_sdk)
    if(MSVC)
        target_compile_options(AFMAraTest PRIVATE /utf-8 /bigobj /W3)
    endif()
endif()
if(AFM_BUILD_PITCH_BENCH)
    juce_add_console_app(AFMPitchEngineBench PRODUCT_NAME "AFM Pitch Engine Bench")
    target_sources(AFMPitchEngineBench PRIVATE tests/PitchEngineBench.cpp src/PitchRender.cpp src/PitchPSOLA.cpp src/PitchTrack.cpp src/PitchEditModel.cpp
        .deps/rubberband-4.0.0/single/RubberBandSingle.cpp)
    target_include_directories(AFMPitchEngineBench PRIVATE .deps/rubberband-4.0.0
        .deps/tracktion_engine/modules/tracktion_engine/3rd_party/signalsmith-stretch)
    target_link_libraries(AFMPitchEngineBench PRIVATE juce::juce_audio_formats juce::juce_dsp)
    target_compile_definitions(AFMPitchEngineBench PRIVATE AFM_PITCH_RUBBERBAND=1 NOMINMAX=1 JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
    if(MSVC)
        target_compile_options(AFMPitchEngineBench PRIVATE /utf-8 /bigobj /W3)
    endif()
endif()
juce_add_console_app(AFMBasicPitchTest PRODUCT_NAME "AFM Basic Pitch Test")
juce_add_console_app(AFMAiPlayersTest PRODUCT_NAME "AFM AI Players Test")
target_sources(AFMAiPlayersTest PRIVATE tests/AiPlayersTest.cpp src/AiPlayerEngine.cpp)
target_link_libraries(AFMAiPlayersTest PRIVATE juce::juce_core)
target_compile_definitions(AFMAiPlayersTest PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
if(MSVC)
    target_compile_options(AFMAiPlayersTest PRIVATE /utf-8 /W3)
endif()
juce_add_console_app(AFMSCNetTest PRODUCT_NAME "AFM SCNet Test")
target_sources(AFMSCNetTest PRIVATE tests/SCNetInferenceTest.cpp src/SCNetInference.cpp src/LocalInference.cpp)
target_include_directories(AFMSCNetTest PRIVATE .deps/onnxruntime-win-x64-1.23.2/include)
target_link_libraries(AFMSCNetTest PRIVATE juce::juce_dsp juce::juce_audio_formats bcrypt psapi dxgi d3d12)
target_compile_definitions(AFMSCNetTest PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 AFM_STEMS_TESTS=1)
if(MSVC)
    target_compile_options(AFMSCNetTest PRIVATE /utf-8 /W3)
endif()
target_sources(AFMBasicPitchTest PRIVATE tests/BasicPitchTest.cpp src/BasicPitch.cpp)
target_link_libraries(AFMBasicPitchTest PRIVATE juce::juce_dsp juce::juce_audio_formats)
target_compile_definitions(AFMBasicPitchTest PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
if(MSVC)
    target_compile_options(AFMBasicPitchTest PRIVATE /utf-8 /W3)
endif()
juce_add_console_app(AFMBuiltinDSPTest PRODUCT_NAME "AFM Builtin DSP Test")
target_sources(AFMBuiltinDSPTest PRIVATE tests/BuiltinDSPTest.cpp tests/SamplerDSPTest.cpp tests/SynthDSPTest.cpp src/SamplerDSP.cpp src/SynthDSP.cpp src/SynthPresets.cpp src/SynthDesign.cpp src/BuiltinDynamicsDSP.cpp src/BuiltinMixingDSP.cpp src/BuiltinAnalysisDSP.cpp)
target_sources(AIForMusic PRIVATE src/BuiltinMultisample.cpp src/MultisampleDSP.cpp src/MultisampleFormats.cpp src/MultisamplePresets.cpp)
target_sources(AIForMusic PRIVATE src/BuiltinDrumSynth.cpp src/DrumSynthDSP.cpp src/DrumSynthPresets.cpp)
target_sources(AIForMusic PRIVATE src/BuiltinEPiano.cpp src/EPianoDSP.cpp src/EPianoPresets.cpp)
target_sources(AIForMusic PRIVATE src/BuiltinOrgan.cpp src/OrganDSP.cpp src/OrganPresets.cpp)
target_sources(AIForMusic PRIVATE src/BuiltinPhysMod.cpp src/PhysModDSP.cpp src/PhysModPresets.cpp)
target_sources(AIForMusic PRIVATE src/BuiltinGranular.cpp src/GranularDSP.cpp src/GranularPresets.cpp)
target_sources(AIForMusic PRIVATE src/AudioClipEdits.cpp)
target_sources(AFMBuiltinDSPTest PRIVATE tests/MultisampleDSPTest.cpp src/MultisampleDSP.cpp src/MultisampleFormats.cpp src/MultisamplePresets.cpp)
target_sources(AFMBuiltinDSPTest PRIVATE tests/DrumSynthDSPTest.cpp src/DrumSynthDSP.cpp src/DrumSynthPresets.cpp)
target_sources(AFMBuiltinDSPTest PRIVATE tests/EPianoDSPTest.cpp src/EPianoDSP.cpp src/EPianoPresets.cpp)
target_sources(AFMBuiltinDSPTest PRIVATE tests/OrganDSPTest.cpp src/OrganDSP.cpp src/OrganPresets.cpp)
target_sources(AFMBuiltinDSPTest PRIVATE tests/PhysModDSPTest.cpp src/PhysModDSP.cpp src/PhysModPresets.cpp)
target_sources(AFMBuiltinDSPTest PRIVATE tests/GranularDSPTest.cpp src/GranularDSP.cpp src/GranularPresets.cpp)
target_link_libraries(AFMBuiltinDSPTest PRIVATE juce::juce_dsp juce::juce_audio_formats)
target_compile_definitions(AFMBuiltinDSPTest PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
if(MSVC)
    target_compile_options(AFMBuiltinDSPTest PRIVATE /utf-8 /W3)
endif()
add_executable(AFMPitchTuneTest EXCLUDE_FROM_ALL tests/PitchTuneDSPTest.cpp src/PitchTuneDSP.cpp)
if(MSVC)
    target_compile_options(AFMPitchTuneTest PRIVATE /utf-8 /W3)
endif()
if(WIN32)
    add_executable(AFMPitchTuneNeuralTest EXCLUDE_FROM_ALL tests/eval/PitchTuneNeuralTest.cpp)
    target_include_directories(AFMPitchTuneNeuralTest PRIVATE .deps/onnxruntime-win-x64-1.23.2/include)
endif()
juce_add_console_app(AFMMixAssistantTest PRODUCT_NAME "AFM Mix Assistant Test")
target_sources(AFMMixAssistantTest PRIVATE tests/MixAssistantDSPTest.cpp src/MixAssistantDSP.cpp src/BuiltinDynamicsDSP.cpp src/BuiltinMixingDSP.cpp src/BuiltinAnalysisDSP.cpp)
target_link_libraries(AFMMixAssistantTest PRIVATE juce::juce_dsp juce::juce_audio_formats)
target_compile_definitions(AFMMixAssistantTest PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
if(MSVC)
    target_compile_options(AFMMixAssistantTest PRIVATE /utf-8 /W3)
endif()
option(AFM_BUILD_ISOLATION_PROBE "Build the standalone phase 0 isolation probe" OFF)
if(AFM_BUILD_ISOLATION_PROBE AND WIN32)
    juce_add_console_app(AFMIsolationProbe PRODUCT_NAME "AFM Isolation Probe")
    target_sources(AFMIsolationProbe PRIVATE tests/isolation/Probe.cpp tests/isolation/PluginProbe.cpp)
    target_compile_definitions(AFMIsolationProbe PRIVATE JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_VST=0
        JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(AFMIsolationProbe PRIVATE juce::juce_audio_utils juce::juce_audio_processors avrt)
    if(MSVC)
        target_compile_options(AFMIsolationProbe PRIVATE /utf-8 /bigobj /W3)
    endif()
endif()
if(AFM_BUILD_MULTI_OUT_TEST)
    juce_add_plugin(AFMMultiOutTest COMPANY_NAME "AI for Music" BUNDLE_ID "music.aiformusic.multiout-test" PLUGIN_MANUFACTURER_CODE Afmu
        PLUGIN_CODE Mtst FORMATS VST3 PRODUCT_NAME "AFM Multi Out Test"
        IS_SYNTH TRUE NEEDS_MIDI_INPUT TRUE COPY_PLUGIN_AFTER_BUILD FALSE VST3_AUTO_MANIFEST FALSE)
    target_sources(AFMMultiOutTest PRIVATE tests/MultiOutTestPlugin.cpp)
    target_compile_definitions(AFMMultiOutTest PRIVATE JUCE_VST3_CAN_REPLACE_VST2=0)
    target_link_libraries(AFMMultiOutTest PRIVATE juce::juce_audio_utils)
    if(MSVC)
        target_compile_options(AFMMultiOutTest PRIVATE /utf-8 /bigobj /W3)
    endif()
endif()
include(cmake/crash-test.cmake)
include(cmake/lame.cmake)
