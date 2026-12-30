# Audio Unit (AUv2) build of the same plug-in: Steinberg's VST3-to-AU wrapper around PDCFixer.vst3.
#
# One PDCFixer.component holds both "PDCFixer Listener" and "PDCFixer Control", so they run from one loaded
# image and share the hub, as the two VST3 devices do. Built here by hand because the SDK's
# smtg_target_add_auv2 needs the Xcode generator, and the build scripts only need Command Line Tools.
#
#   cmake --build <build> --target PDCFixerAU      ->  <build>/AU/<config>/PDCFixer.component

include(FetchContent)
FetchContent_Declare(
    audiounitsdk
    GIT_REPOSITORY https://github.com/apple/AudioUnitSDK.git
    GIT_TAG AudioUnitSDK-1.1.0
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(audiounitsdk)
file(GLOB AUDIOUNIT_SDK_SOURCES ${audiounitsdk_SOURCE_DIR}/src/AudioUnitSDK/*.cpp)

set(AUWRAPPER_DIR ${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/auwrapper)

# The wrapper only ever opens the first audio effect in a VST3. Build a copy of it that picks the class
# matching the AU subtype instead (see resource/au-Info.plist.in).
set(FIRST_EFFECT "if (strcmp (ci.category, kVstAudioEffectClass) == 0)")
set(MATCHING_EFFECT "if (strcmp (ci.category, kVstAudioEffectClass) == 0 && strcmp (ci.name, GetComponentDescription ().componentSubType == 'PdcC' ? \"PDCFixer Control\" : \"PDCFixer Listener\") == 0)")
file(READ ${AUWRAPPER_DIR}/auwrapper.mm WRAPPER_SOURCE)
string(FIND "${WRAPPER_SOURCE}" "${FIRST_EFFECT}" FIRST_EFFECT_AT)
if(FIRST_EFFECT_AT EQUAL -1)
    message(FATAL_ERROR "The SDK's auwrapper.mm changed: update the class selection in cmake/PDCFixerAU.cmake")
endif()
string(REPLACE "${FIRST_EFFECT}" "${MATCHING_EFFECT}" WRAPPER_SOURCE "${WRAPPER_SOURCE}")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/au/auwrapper.generated "${WRAPPER_SOURCE}")
configure_file(${CMAKE_CURRENT_BINARY_DIR}/au/auwrapper.generated ${CMAKE_CURRENT_BINARY_DIR}/au/auwrapper.mm COPYONLY)

math(EXPR PDCFIXER_AU_VERSION
     "${PROJECT_VERSION_MAJOR} * 65536 + ${PROJECT_VERSION_MINOR} * 256 + ${PROJECT_VERSION_PATCH}")
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/resource/au-Info.plist.in ${CMAKE_CURRENT_BINARY_DIR}/au/Info.plist @ONLY)

add_library(PDCFixerAUWrapper MODULE EXCLUDE_FROM_ALL
    ${CMAKE_CURRENT_BINARY_DIR}/au/auwrapper.mm
    ${AUWRAPPER_DIR}/aucocoaview.mm
    ${AUWRAPPER_DIR}/NSDataIBStream.mm
    ${AUDIOUNIT_SDK_SOURCES}
)
set_target_properties(PDCFixerAUWrapper PROPERTIES
    BUNDLE TRUE
    BUNDLE_EXTENSION component
    OUTPUT_NAME PDCFixer
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/AU/$<CONFIG>
    MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_BINARY_DIR}/au/Info.plist
    CXX_STANDARD 20
    OBJCXX_STANDARD 20
)
target_include_directories(PDCFixerAUWrapper PRIVATE
    ${AUWRAPPER_DIR}
    ${audiounitsdk_SOURCE_DIR}/include
    ${vst3sdk_SOURCE_DIR}
)
# The Cocoa view factory is an Objective-C class, so its name has to differ from other wrapped plug-ins.
target_compile_definitions(PDCFixerAUWrapper PRIVATE
    SMTG_AUWRAPPER_USES_AUSDK
    CA_USE_AUDIO_PLUGIN_ONLY=0
    SMTG_AUCocoaUIBase_CLASS_NAME=PDCFixerAUViewFactory_${PROJECT_VERSION_MAJOR}_${PROJECT_VERSION_MINOR}_${PROJECT_VERSION_PATCH}
)
target_link_libraries(PDCFixerAUWrapper PRIVATE
    sdk_hosting
    "-framework AudioUnit" "-framework AudioToolbox" "-framework CoreAudio" "-framework CoreMIDI"
    "-framework CoreFoundation" "-framework Carbon" "-framework Cocoa"
)

# Xcode names the VST3 bundle via XCODE_ATTRIBUTE_WRAPPER_EXTENSION, which $<TARGET_BUNDLE_DIR> doesn't see
# (it expands to PDCFixer.bundle, and ".../PDCFixer.bundle/../PDCFixer.vst3" fails on POSIX when PDCFixer.bundle
# doesn't exist). Both Xcode and Makefile/Ninja place PDCFixer.vst3 under ${CMAKE_BINARY_DIR}/VST3/$<CONFIG>/.
set(PDCFIXER_VST3_BUNDLE "${CMAKE_BINARY_DIR}/VST3/$<CONFIG>/PDCFixer.vst3")

# The finished component carries its own copy of the VST3 + bundle icon and is signed (ad hoc) as one bundle.
add_custom_target(PDCFixerAU
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_BUNDLE_DIR:PDCFixerAUWrapper>/Contents/Resources
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/resource/PDCFixer.icns
            $<TARGET_BUNDLE_DIR:PDCFixerAUWrapper>/Contents/Resources/PDCFixer.icns
    COMMAND ${CMAKE_COMMAND} -E rm -rf $<TARGET_BUNDLE_DIR:PDCFixerAUWrapper>/Contents/Resources/plugin.vst3
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${PDCFIXER_VST3_BUNDLE}
            $<TARGET_BUNDLE_DIR:PDCFixerAUWrapper>/Contents/Resources/plugin.vst3
    COMMAND codesign --force --deep --sign - $<TARGET_BUNDLE_DIR:PDCFixerAUWrapper>
    VERBATIM
)
add_dependencies(PDCFixerAU PDCFixer PDCFixerAUWrapper)
