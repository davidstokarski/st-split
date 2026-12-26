# Whole-plugin tests: engine alignment, hosting (Apple's built-in AUs), state, stress + editor snapshots (PNG).
#   StSplitPluginTests [--state-compat] [--taps] [--splits] [--scan] [--display] [--snapshot <dir>] [--video <dir> [scene ...]]
# Links the plugin's shared-code library, so it exercises the real processor.
juce_add_console_app(StSplitPluginTests PRODUCT_NAME "StSplitPluginTests")
target_sources(StSplitPluginTests PRIVATE PluginTests.cpp UiTests.cpp DisplayTests.cpp SplitTests.cpp TapTests.cpp ScanTests.cpp StateCompat.cpp VideoRender.cpp)
target_compile_features(StSplitPluginTests PRIVATE cxx_std_20)
target_link_libraries(StSplitPluginTests PRIVATE STSplit)
target_include_directories(StSplitPluginTests PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../Source")
target_include_directories(StSplitPluginTests PRIVATE $<TARGET_PROPERTY:STSplit,INCLUDE_DIRECTORIES>)
target_compile_definitions(StSplitPluginTests PRIVATE $<TARGET_PROPERTY:STSplit,COMPILE_DEFINITIONS> $<TARGET_PROPERTY:STSplit,INTERFACE_COMPILE_DEFINITIONS>)

# states saved by released versions (see fixtures/README.md), embedded so the tool runs anywhere
file(GLOB STSPLIT_STATE_FIXTURES CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/fixtures/*.gz" "${CMAKE_CURRENT_LIST_DIR}/fixtures/*.csv")
juce_add_binary_data(StSplitStateFixtures HEADER_NAME "StateFixtures.h" NAMESPACE "StateFixtures" SOURCES ${STSPLIT_STATE_FIXTURES})
target_link_libraries(StSplitPluginTests PRIVATE StSplitStateFixtures)

if(APPLE)
    target_link_libraries(StSplitPluginTests PRIVATE "-framework AudioToolbox" "-framework CoreAudioKit")
endif()

# The helper is looked up the way the plug-in does it: from a built bundle's binary, not the build tree.
if(APPLE)
    set(host_format AU)
else()
    set(host_format VST3)
endif()
add_dependencies(StSplitPluginTests STSplitScanner STSplit_${host_format})
target_compile_definitions(StSplitPluginTests PRIVATE STSPLIT_BINARY="$<TARGET_FILE:STSplit_${host_format}>")

# macOS: the tests host Apple's built-in Audio Units. Elsewhere: these little VST3s.
if(NOT APPLE)
    function(stsplit_add_fixture target code name latency)
        juce_add_plugin(${target} PRODUCT_NAME "${name}" COMPANY_NAME "ST Test" BUNDLE_ID "com.staudio.test.${target}"
            PLUGIN_MANUFACTURER_CODE StTs PLUGIN_CODE ${code} FORMATS VST3 COPY_PLUGIN_AFTER_BUILD FALSE)
        target_sources(${target} PRIVATE fixture/Fixture.cpp)
        target_compile_features(${target} PRIVATE cxx_std_20)
        target_compile_definitions(${target} PUBLIC FIXTURE_LATENCY=${latency}
            JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
        target_link_libraries(${target} PRIVATE juce::juce_audio_utils PUBLIC juce::juce_recommended_config_flags)
        add_dependencies(StSplitPluginTests ${target}_VST3)
    endfunction()
    stsplit_add_fixture(StTestEq         Tseq "Test EQ"         0)
    stsplit_add_fixture(StTestLimiter    Tslm "Test Limiter"    96)
    stsplit_add_fixture(StTestDistortion Tsds "Test Distortion" 0)
    stsplit_add_fixture(StTestDelay      Tsdl "Test Delay"      0)
    # <build>/tests/<target>_artefacts/<config>/VST3/<name>.vst3
    target_compile_definitions(StSplitPluginTests PRIVATE STSPLIT_FIXTURES="${CMAKE_CURRENT_BINARY_DIR}")
endif()
