cmake_minimum_required(VERSION 3.21)

# The version lives in src/pdc_version.h only (factory info, Master UI footer and the bundle Info.plist).
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/src/pdc_version.h" PDCFIXER_VERSION_LINE REGEX "^#define PDCFIXER_VERSION_STR ")
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" PDCFIXER_VERSION "${PDCFIXER_VERSION_LINE}")
if(NOT PDCFIXER_VERSION)
    message(FATAL_ERROR "Could not read PDCFIXER_VERSION_STR from src/pdc_version.h")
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
    src/pdc_ids.h
    src/pdc_version.h
    src/delay_line.h
    src/pdc_hub.h
    src/pdc_hub.cpp
    src/pdc_processor.h
    src/pdc_processor.cpp
    src/pdc_controller.h
    src/pdc_controller.cpp
    src/pdc_master_spectrum.h
    src/pdc_fft.h
    src/pdc_remote_client.h
    src/pdc_remote_client.cpp
    src/pdc_master_processor.h
    src/pdc_master_processor.cpp
    src/pdc_master_controller.h
    src/pdc_master_controller.cpp
    src/pdc_master_ui.h
    src/pdc_master_ui.cpp
    src/pdc_view.h
    src/pdc_entry.cpp
)

smtg_add_vst3plugin(PDCFixer ${SOURCES})

target_include_directories(PDCFixer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${vst3sdk_SOURCE_DIR}
)

target_link_libraries(PDCFixer PRIVATE sdk)

if(APPLE)
    target_sources(PDCFixer PRIVATE
        ${vst3sdk_SOURCE_DIR}/public.sdk/source/main/macmain.cpp
        src/pdc_view_mac.mm
    )
    target_link_libraries(PDCFixer PRIVATE "-framework CoreFoundation" "-framework Cocoa")
    smtg_target_set_bundle(PDCFixer
        BUNDLE_IDENTIFIER "com.hl-plugins.pdcfixer"
        COMPANY_NAME "HL-Plugins"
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
    target_sources(PDCFixer PRIVATE src/pdc_view_win.cpp)
    target_compile_definitions(PDCFixer PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(PDCFixer PRIVATE gdiplus)
endif()

option(PDCFIXER_BUILD_TESTS "Build PDCFixer null audio tests" ON)
if(PDCFIXER_BUILD_TESTS)
    add_executable(pdc_null_test
        tests/test_null_audio.cpp
        src/pdc_processor.cpp
        src/pdc_hub.cpp
        src/pdc_master_processor.cpp
        src/pdc_remote_client.cpp
        src/pdc_controller.cpp
        src/pdc_master_ui.cpp
    )
    target_include_directories(pdc_null_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${vst3sdk_SOURCE_DIR}
    )
    target_link_libraries(pdc_null_test PRIVATE sdk sdk_hosting)
    if(APPLE)
        target_link_libraries(pdc_null_test PRIVATE "-framework CoreFoundation")
    elseif(WIN32)
        target_compile_definitions(pdc_null_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
endif()
