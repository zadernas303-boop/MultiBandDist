cmake_minimum_required(VERSION 3.22)

# macOS : binaire universel (Apple Silicon M1/M2/M3 + Intel)
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")

project(MultiBandDist VERSION 0.1.0)

# JUCE est téléchargé automatiquement (plus besoin de le cloner à la main)
include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        8.0.6
    GIT_SHALLOW    ON)
FetchContent_MakeAvailable(JUCE)

juce_add_plugin(MultiBandDist
    COMPANY_NAME "YourName"
    PLUGIN_MANUFACTURER_CODE Ynmx
    PLUGIN_CODE Mbd1
    FORMATS VST3 Standalone
    PRODUCT_NAME "MultiBandDist"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE)

juce_generate_juce_header(MultiBandDist)

target_sources(MultiBandDist PRIVATE
    Source/PluginProcessor.h
    Source/PluginProcessor.cpp)

target_compile_definitions(MultiBandDist PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

target_link_libraries(MultiBandDist
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)
