cmake_minimum_required(VERSION 3.22)
project(AutoTuneTurbo VERSION 1.0.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
include(FetchContent)
FetchContent_Declare(juce GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.4 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(juce)
juce_add_plugin(AutoTuneTurbo
    PRODUCT_NAME "AutoTune Turbo"
    COMPANY_NAME "TurboPitch"
    PLUGIN_MANUFACTURER_CODE Tpch
    PLUGIN_CODE Atun
    NEEDS_MIDI_INPUT FALSE
    MICROPHONE_PERMISSION_ENABLED TRUE
    FORMATS VST3 Standalone)
juce_add_binary_data(Assets SOURCES assets/calm.jpg assets/hot.jpg)
target_sources(AutoTuneTurbo PRIVATE Source/Plugin.cpp)
target_compile_definitions(AutoTuneTurbo PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(AutoTuneTurbo PRIVATE Assets juce::juce_audio_utils PUBLIC juce::juce_recommended_config_flags)
