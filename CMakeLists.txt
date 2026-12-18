cmake_minimum_required(VERSION 3.22)
project(Stipple VERSION 1.1.0 LANGUAGES C CXX)

include(CTest)
include(FetchContent)

if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

FetchContent_Declare(JUCE
    URL https://codeload.github.com/juce-framework/JUCE/tar.gz/refs/tags/9.0.6
    URL_HASH SHA256=103e6c9d5f17f19bc7b5485a890573609d326513aad4db6b045181f4936ef424
    DOWNLOAD_DIR "${CMAKE_BINARY_DIR}/downloads"
    DOWNLOAD_NAME juce-9.0.6.tar.gz
    INACTIVITY_TIMEOUT 30)
FetchContent_MakeAvailable(JUCE)

FetchContent_Declare(clap_juce_extensions
    GIT_REPOSITORY https://github.com/free-audio/clap-juce-extensions.git
    GIT_TAG cacbc07d54a86f35c2c4430ab37cdb57b6b746da)
FetchContent_MakeAvailable(clap_juce_extensions)
set_property(TARGET clap-helpers PROPERTY INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
    "$<TARGET_PROPERTY:clap-helpers,INTERFACE_INCLUDE_DIRECTORIES>")

option(STIPPLE_BUILD_VST3 "Also build the VST3 plugin" OFF)
set(stipple_formats "")
if(STIPPLE_BUILD_VST3)
    list(APPEND stipple_formats VST3)
endif()

add_library(StippleEngine STATIC Source/Engine.cpp)
target_include_directories(StippleEngine PUBLIC Source)
target_compile_features(StippleEngine PUBLIC cxx_std_17)
set_target_properties(StippleEngine PROPERTIES POSITION_INDEPENDENT_CODE ON)

juce_add_binary_data(StippleAssets SOURCES Assets/footer-logo.svg)

set(stipple_id "com.warfarcana.stipple")
juce_add_plugin(Stipple
    COMPANY_NAME Warf
    COMPANY_WEBSITE "https://warfarcana.com"
    BUNDLE_ID "${stipple_id}.Vst3"
    PLUGIN_MANUFACTURER_CODE Warf
    PLUGIN_CODE Stpl
    PRODUCT_NAME Stipple
    FORMATS ${stipple_formats}
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE)

target_sources(Stipple PRIVATE Source/ClapProcessing.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp)
target_compile_definitions(Stipple PUBLIC
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(Stipple
    PRIVATE clap_juce_extensions StippleEngine StippleAssets juce::juce_audio_processors
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

clap_juce_extensions_plugin(TARGET Stipple
    CLAP_ID "${stipple_id}"
    CLAP_FEATURES instrument synthesizer stereo
    CLAP_USE_JUCE_PARAMETER_RANGES ALL)

if(APPLE)
    set_target_properties(Stipple_CLAP PROPERTIES MACOSX_BUNDLE_GUI_IDENTIFIER "${stipple_id}.Clap")
    find_program(STIPPLE_CODESIGN codesign REQUIRED)
    add_custom_command(TARGET Stipple_CLAP POST_BUILD
        COMMAND "${STIPPLE_CODESIGN}" --force --sign - "$<TARGET_BUNDLE_DIR:Stipple_CLAP>"
        VERBATIM)
endif()

if(STIPPLE_BUILD_VST3)
    set(stipple_vst3_bundle "$<TARGET_GENEX_EVAL:Stipple_VST3,$<TARGET_PROPERTY:Stipple_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>")
    if(APPLE)
        # JUCE writes moduleinfo.json after the initial bundle is signed.
        add_custom_command(TARGET Stipple_VST3 POST_BUILD
            COMMAND "${STIPPLE_CODESIGN}" --force --sign - "${stipple_vst3_bundle}"
            VERBATIM)
    endif()
endif()

if(BUILD_TESTING)
    add_executable(StippleEngineTests Tests/EngineTests.cpp)
    target_link_libraries(StippleEngineTests PRIVATE StippleEngine)
    add_test(NAME StippleEngine COMMAND StippleEngineTests)

    if(UNIX)
        add_executable(StippleClapTests Tests/ClapTests.cpp)
        target_include_directories(StippleClapTests PRIVATE Source)
        target_compile_features(StippleClapTests PRIVATE cxx_std_17)
        target_compile_definitions(StippleClapTests PRIVATE STIPPLE_EXPECTED_VERSION="${PROJECT_VERSION}")
        target_link_libraries(StippleClapTests PRIVATE clap-core ${CMAKE_DL_LIBS})
        add_dependencies(StippleClapTests Stipple_CLAP)
        add_test(NAME StippleCLAP COMMAND StippleClapTests "$<TARGET_FILE:Stipple_CLAP>")
    endif()
    if(STIPPLE_BUILD_VST3)
        add_executable(StippleVst3Tests Tests/Vst3Tests.cpp)
        target_include_directories(StippleVst3Tests PRIVATE Source)
        target_compile_definitions(StippleVst3Tests PRIVATE JUCE_PLUGINHOST_VST3=1 JUCE_USE_CURL=0
            STIPPLE_EXPECTED_VERSION="${PROJECT_VERSION}")
        target_link_libraries(StippleVst3Tests PRIVATE juce::juce_audio_processors_headless)
        add_dependencies(StippleVst3Tests Stipple_VST3)
        add_test(NAME StippleVST3 COMMAND StippleVst3Tests "${stipple_vst3_bundle}")
    endif()
endif()
