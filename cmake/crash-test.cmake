# Development-only fault fixture. Never install or copy to the system VST3 path.
option(AFM_BUILD_CRASH_TEST "Build the isolated-plugin fault verification VST3" OFF)
if(AFM_BUILD_CRASH_TEST)
    juce_add_plugin(AFMCrashTest COMPANY_NAME "AI for Music" BUNDLE_ID "music.aiformusic.crash-test"
        PLUGIN_MANUFACTURER_CODE Afmu PLUGIN_CODE Ctst VERSION 1.0.0 FORMATS VST3 VST
        PRODUCT_NAME "AFM Crash Test" IS_SYNTH FALSE NEEDS_MIDI_INPUT TRUE NEEDS_MIDI_OUTPUT TRUE
        COPY_PLUGIN_AFTER_BUILD FALSE VST3_AUTO_MANIFEST FALSE)
    target_sources(AFMCrashTest PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../tests/CrashTestPlugin.cpp")
    target_include_directories(AFMCrashTest PRIVATE "${AFM_ENGINE_DIR}/modules/tracktion_graph/utilities")
    target_compile_definitions(AFMCrashTest PRIVATE JUCE_VST3_CAN_REPLACE_VST2=0 FST_DONT_DEPRECATE_UNKNOWN=1)
    target_link_libraries(AFMCrashTest PRIVATE juce::juce_audio_utils)
    if(MSVC)
        target_compile_options(AFMCrashTest PRIVATE /utf-8 /bigobj /W3)
    endif()
endif()
