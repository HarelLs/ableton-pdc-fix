cmake_minimum_required(VERSION 3.21)

# The version lives in src/core/pdc_version.h only (factory info, Master UI footer and the bundle Info.plist).
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/src/core/pdc_version.h" PDCFIXER_VERSION_LINE REGEX "^#define PDCFIXER_VERSION_STR ")
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" PDCFIXER_VERSION "${PDCFIXER_VERSION_LINE}")
if(NOT PDCFIXER_VERSION)
    message(FATAL_ERROR "Could not read PDCFIXER_VERSION_STR from src/core/pdc_version.h")
endif()
project(PDCFixer VERSION ${PDCFIXER_VERSION} LANGUAGES C CXX)

if(APPLE)
    enable_language(OBJCXX)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_RUN_VST_VALIDATOR OFF CACHE BOOL "" FORCE)
set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    vst3sdk
    GIT_REPOSITORY https://github.com/steinbergmedia/vst3sdk.git
    GIT_TAG v3.8.0_build_66
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(vst3sdk)

set(SOURCES
    src/pdc_entry.cpp
    # core: shared state, delay line, ping/probe engines
    src/core/pdc_ids.h
    src/core/pdc_version.h
    src/core/delay_line.h
    src/core/ping_pick.h
    src/core/ping_correlator.h
    src/core/sidechain_probe.h
    src/core/pdc_hub.h
    src/core/pdc_hub.cpp
    # listener: the per-track "PDCFixer Listener"
    src/listener/pdc_processor.h
    src/listener/pdc_processor.cpp
    src/listener/pdc_controller.h
    src/listener/pdc_controller.cpp
    # master: "PDCFixer Control" (processor, controller, UI model, analyzer, Remote Script bridge)
    src/master/pdc_master_processor.h
    src/master/pdc_master_processor.cpp
    src/master/pdc_master_controller.h
    src/master/pdc_master_controller.cpp
    src/master/pdc_master_spectrum.h
    src/master/pdc_fft.h
    src/master/pdc_master_ui.h
    src/master/pdc_master_ui.cpp
    src/master/pdc_remote_client.h
    src/master/pdc_remote_client.cpp
    # platform: native views
    src/platform/pdc_view.h
)

smtg_add_vst3plugin(PDCFixer ${SOURCES})

target_include_directories(PDCFixer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${vst3sdk_SOURCE_DIR}
)

target_link_libraries(PDCFixer PRIVATE sdk)

if(APPLE)
    set(PDCFIXER_MAC_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resource/PDCFixer.icns")
    set_source_files_properties(${PDCFIXER_MAC_ICON} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    target_sources(PDCFixer PRIVATE
        ${vst3sdk_SOURCE_DIR}/public.sdk/source/main/macmain.cpp
        src/platform/pdc_view_mac.mm
        ${PDCFIXER_MAC_ICON}
    )
    target_link_libraries(PDCFixer PRIVATE "-framework CoreFoundation" "-framework Cocoa")
    smtg_target_set_bundle(PDCFixer
        BUNDLE_IDENTIFIER "com.hl-plugins.pdcfixer"
        COMPANY_NAME "HL-Plugins"
    )
    set_target_properties(PDCFixer PROPERTIES
        MACOSX_BUNDLE_ICON_FILE "PDCFixer.icns"
    )
    if(NOT XCODE)
        # smtg_target_set_bundle only fills the Info.plist for Xcode; the Makefile/Ninja builds (our scripts
        # and CI) shipped an empty one (no version, no identifier, package type APPL).
        string(TIMESTAMP PDCFIXER_YEAR "%Y")
        set_target_properties(PDCFixer PROPERTIES
            MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/resource/Info.plist.in"
            MACOSX_BUNDLE_GUI_IDENTIFIER "com.hl-plugins.pdcfixer"
            MACOSX_BUNDLE_BUNDLE_NAME "PDCFixer"
            MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
            MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
            MACOSX_BUNDLE_INFO_STRING "PDCFixer ${PROJECT_VERSION} - HL-Plugins"
            MACOSX_BUNDLE_COPYRIGHT "(c) ${PDCFIXER_YEAR} HL-Plugins"
        )
    endif()
elseif(WIN32)
    target_sources(PDCFixer PRIVATE
        src/platform/pdc_view_win.cpp
        resource/PDCFixer.rc
    )
    target_compile_definitions(PDCFixer PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(PDCFixer PRIVATE gdiplus)
endif()

option(PDCFIXER_BUILD_AU "Build the Audio Unit version (macOS)" ON)
if(APPLE AND PDCFIXER_BUILD_AU AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/PDCFixerAU.cmake")
    include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/PDCFixerAU.cmake)
endif()

option(PDCFIXER_BUILD_TESTS "Build the PDCFixer test executables" ON)
if(PDCFIXER_BUILD_TESTS)
    enable_testing()

    # Plug-in core (hub, delay line, ping pick, sidechain probe): no SDK needed.
    add_executable(pdc_core_test tests/core/test_core.cpp src/core/pdc_hub.cpp)
    target_include_directories(pdc_core_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_test(NAME core COMMAND pdc_core_test)

    # Host-level tests: processors, controllers, Master UI and the live NULL monitor through the Steinberg SDK.
    add_executable(pdc_null_test
        tests/vst3/main.cpp
        tests/vst3/test_listener_audio.cpp
        tests/vst3/test_ping_probe.cpp
        tests/vst3/test_state_latency.cpp
        tests/vst3/test_master_ui.cpp
        tests/vst3/test_live_null.cpp
        tests/vst3/test_null_oracle.cpp
        src/listener/pdc_processor.cpp
        src/core/pdc_hub.cpp
        src/master/pdc_master_processor.cpp
        src/master/pdc_remote_client.cpp
        src/listener/pdc_controller.cpp
        src/master/pdc_master_controller.cpp
        src/master/pdc_master_ui.cpp
    )
    target_include_directories(pdc_null_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/vst3
        ${vst3sdk_SOURCE_DIR}
    )
    target_link_libraries(pdc_null_test PRIVATE sdk sdk_hosting)
    if(APPLE)
        target_link_libraries(pdc_null_test PRIVATE "-framework CoreFoundation")
    elseif(WIN32)
        target_compile_definitions(pdc_null_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        # The UI test keeps about 2 MB on the stack; Windows gives 1 MB by default.
        if(MSVC)
            target_link_options(pdc_null_test PRIVATE /STACK:8388608)
        endif()
    endif()
    add_test(NAME vst3 COMMAND pdc_null_test)

    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        file(GLOB PDCFIXER_SCRIPT_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../Remote_Script/tests/test_*.py)
        foreach(script_test ${PDCFIXER_SCRIPT_TESTS})
            get_filename_component(topic ${script_test} NAME_WE)
            string(REPLACE "test_" "remote_script_" topic ${topic})
            add_test(NAME ${topic} COMMAND ${Python3_EXECUTABLE} -B ${script_test})
        endforeach()
    endif()
endif()
