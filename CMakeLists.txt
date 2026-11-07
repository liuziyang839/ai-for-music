cmake_minimum_required(VERSION 3.24)
project(AIForMusic VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(TE_ADD_EXAMPLES OFF CACHE BOOL "" FORCE)
# Portable MSVC/Ninja can leave this empty; JUCE's WebView2 finder requires it.
if(WIN32 AND NOT CMAKE_SYSTEM_PROCESSOR)
    set(CMAKE_SYSTEM_PROCESSOR AMD64)
endif()
set(JUCE_WEBVIEW2_PACKAGE_LOCATION "${CMAKE_CURRENT_SOURCE_DIR}/.deps/webview2" CACHE PATH "Pinned WebView2 SDK" FORCE)
# Keep the meter grid, tempo ramps, click and VST3 PPQ in quarter-note time.
find_package(Git REQUIRED)
set(AFM_METER_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-quarter-note-meter.patch")
set(AFM_TEMPO_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tracktion-tempo-map.patch")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${AFM_METER_PATCH}" "${AFM_TEMPO_PATCH}")
execute_process(COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${AFM_TEMPO_PATCH}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.deps/tracktion_engine"
    RESULT_VARIABLE AFM_TEMPO_PATCH_PRESENT OUTPUT_QUIET ERROR_QUIET)
if(NOT AFM_TEMPO_PATCH_PRESENT STREQUAL "0")
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${AFM_METER_PATCH}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.deps/tracktion_engine"
        RESULT_VARIABLE AFM_METER_PATCH_PRESENT OUTPUT_QUIET ERROR_QUIET)
    if(NOT AFM_METER_PATCH_PRESENT STREQUAL "0")
        execute_process(COMMAND "${GIT_EXECUTABLE}" apply "${AFM_METER_PATCH}"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.deps/tracktion_engine" COMMAND_ERROR_IS_FATAL ANY)
    endif()
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply "${AFM_TEMPO_PATCH}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.deps/tracktion_engine" COMMAND_ERROR_IS_FATAL ANY)
endif()
add_subdirectory(.deps/tracktion_engine)
juce_add_gui_app(AIForMusic PRODUCT_NAME "AI for Music" COMPANY_NAME "AI for Music"
    BUNDLE_ID "music.aiformusic.desktop" NEEDS_CURL FALSE NEEDS_WEB_BROWSER TRUE NEEDS_WEBVIEW2 TRUE)
set_target_properties(AIForMusic PROPERTIES OUTPUT_NAME AIForMusic)
target_sources(AIForMusic PRIVATE src/Main.cpp src/Session.cpp src/ControlServer.cpp
    src/WebHost.cpp src/Meters.cpp src/Snapshot.cpp src/Commands.cpp
    src/CommandsClips.cpp src/CommandsPlugins.cpp src/CommandsPluginState.cpp src/CommandsAutomation.cpp src/CommandsRecording.cpp src/CommandsRouting.cpp
    src/CommandsInstrument.cpp src/Jobs.cpp src/StemExport.cpp src/TrackRender.cpp src/TakeComp.cpp src/AudioPeaks.cpp
    src/Presets.cpp src/SongMap.cpp src/TempoMap.cpp tests/RecordingTestDevice.cpp)
target_compile_definitions(AIForMusic PRIVATE
    JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_VST=0 JUCE_ASIO=0
    JUCE_USE_CURL=0 JUCE_WEB_BROWSER=1 JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1 JUCE_MODAL_LOOPS_PERMITTED=1
    TRACKTION_LOG_ENABLED=0 TRACKTION_LOG_DEVICES=0 TRACKTION_AIR_WINDOWS=0)
target_link_libraries(AIForMusic PRIVATE tracktion::tracktion_engine tracktion::tracktion_graph
    tracktion::tracktion_core juce::juce_audio_utils juce::juce_audio_processors
    juce::juce_gui_extra)
if(MSVC)
    target_compile_options(AIForMusic PRIVATE /utf-8 /bigobj /W3)
endif()

option(AFM_BUILD_MULTI_OUT_TEST "Build the multi-output VST3 test instrument" OFF)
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
