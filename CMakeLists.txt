cmake_minimum_required(VERSION 3.22)
project(DattorroPlate VERSION 0.0.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_OSX_DEPLOYMENT_TARGET "10.13" CACHE STRING "")

# Dependencies are downloaded unless local copies are given:
#   -DJUCE_PATH=/path/to/JUCE -DCLAP_EXT_PATH=/path/to/clap-juce-extensions
set(JUCE_PATH "" CACHE PATH "Local JUCE checkout")
set(CLAP_EXT_PATH "" CACHE PATH "Local clap-juce-extensions checkout")

include(FetchContent)
if(JUCE_PATH)
    add_subdirectory(${JUCE_PATH} JUCE)
else()
    FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.14 GIT_SHALLOW ON)
    FetchContent_MakeAvailable(JUCE)
endif()
if(CLAP_EXT_PATH)
    add_subdirectory(${CLAP_EXT_PATH} clap-juce-extensions EXCLUDE_FROM_ALL)
else()
    FetchContent_Declare(clapext GIT_REPOSITORY https://github.com/free-audio/clap-juce-extensions.git
                         GIT_TAG b37119e4ddf7da3cc386370ae51831c6b37c0333)
    FetchContent_MakeAvailable(clapext)
endif()

set(FORMATS VST3)
if(APPLE)
    list(APPEND FORMATS AU)
endif()

# Change the company name, codes and IDs before giving the plugin to anyone.
# Changing them later stops hosts from recognising it in saved projects.
juce_add_plugin(DattorroPlate
    PRODUCT_NAME "Dattorro Plate"
    COMPANY_NAME "KN"
    BUNDLE_ID com.yourcompany.dattorroplate
    PLUGIN_MANUFACTURER_CODE Yrco
    PLUGIN_CODE Dtpl
    FORMATS ${FORMATS}
    VST3_CATEGORIES Fx Reverb
    AU_MAIN_TYPE kAudioUnitType_Effect
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(DattorroPlate PRIVATE Source/Processor.cpp Source/Editor.cpp)

target_compile_definitions(DattorroPlate PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(DattorroPlate
    PRIVATE juce::juce_audio_processors juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags juce::juce_recommended_warning_flags)

clap_juce_extensions_plugin(TARGET DattorroPlate
    CLAP_ID "com.yourcompany.dattorroplate"
    CLAP_FEATURES audio-effect reverb stereo)

option(PLATE_TESTS "Build the test host (Linux)" OFF)
if(PLATE_TESTS)
    add_executable(plate_host tests/host.cpp)
    target_link_libraries(plate_host PRIVATE DattorroPlate juce::juce_audio_processors juce::juce_dsp clap ${CMAKE_DL_LIBS})
    target_compile_definitions(plate_host PRIVATE JUCE_PLUGINHOST_VST3=1 JUCE_MODAL_LOOPS_PERMITTED=1)
endif()
