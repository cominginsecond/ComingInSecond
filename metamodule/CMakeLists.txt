cmake_minimum_required(VERSION 3.22)

# Location of the MetaModule plugin SDK (path must not contain spaces).
# Override with -DMETAMODULE_SDK_DIR=... or the METAMODULE_SDK_DIR environment variable.
if(NOT "${METAMODULE_SDK_DIR}" STREQUAL "")
    message("METAMODULE_SDK_DIR set by CMake variable ${METAMODULE_SDK_DIR}")
elseif(DEFINED ENV{METAMODULE_SDK_DIR})
    set(METAMODULE_SDK_DIR "$ENV{METAMODULE_SDK_DIR}")
else()
    set(METAMODULE_SDK_DIR "C:/metamodule-plugin-sdk")
endif()
include(${METAMODULE_SDK_DIR}/plugin.cmake)

project(ComingInSecond VERSION 2.9.0 DESCRIPTION "Coming in Second modules for MetaModule" LANGUAGES C CXX ASM)

# The MetaModule build compiles the same sources as the VCV Rack build.
set(SOURCE_DIR ${CMAKE_CURRENT_LIST_DIR}/..)

add_library(ComingInSecond STATIC)
target_sources(ComingInSecond PRIVATE
    ${SOURCE_DIR}/src/plugin.cpp
    ${SOURCE_DIR}/src/QuantizerSequencer.cpp
    ${SOURCE_DIR}/src/VibraLFO.cpp
    ${SOURCE_DIR}/src/Blooth.cpp
    ${SOURCE_DIR}/src/GoBetween.cpp
    ${SOURCE_DIR}/src/EvansHowl.cpp
    ${SOURCE_DIR}/src/Shorthand.cpp
)
target_include_directories(ComingInSecond PRIVATE ${SOURCE_DIR}/src)

# The MetaModule and VCV Rack versions don't have all the same modules (VCV Rack refuses a
# plugin.json that lists a module it can't find), so the MetaModule build uses a copy of plugin.json
# without the VCV-only modules, and with the MetaModule-only ones added.
set(VCV_ONLY_MODULES Longhand)
file(READ ${SOURCE_DIR}/plugin.json PLUGIN_JSON_TEXT)
set(MM_PLUGIN_JSON_TEXT "${PLUGIN_JSON_TEXT}")
string(JSON MODULE_COUNT LENGTH "${MM_PLUGIN_JSON_TEXT}" modules)
# Backwards, so removing one doesn't move the ones still to be checked.
math(EXPR INDEX "${MODULE_COUNT} - 1")
while(INDEX GREATER_EQUAL 0)
    string(JSON MODULE_SLUG GET "${MM_PLUGIN_JSON_TEXT}" modules ${INDEX} slug)
    if(MODULE_SLUG IN_LIST VCV_ONLY_MODULES)
        string(JSON MM_PLUGIN_JSON_TEXT REMOVE "${MM_PLUGIN_JSON_TEXT}" modules ${INDEX})
    endif()
    math(EXPR INDEX "${INDEX} - 1")
endwhile()
string(JSON MODULE_COUNT LENGTH "${MM_PLUGIN_JSON_TEXT}" modules)
string(JSON MM_PLUGIN_JSON_TEXT SET "${MM_PLUGIN_JSON_TEXT}" modules ${MODULE_COUNT} [=[{
  "slug": "EvansHowlKnobs",
  "name": "Evan's Howl Knobs",
  "description": "Evan's Howl for the MetaModule without the button expander: waveform knobs instead of buttons, and no sequencer",
  "manualUrl": "https://github.com/cominginsecond/ComingInSecond#evans-howl",
  "tags": ["VCO", "Noise", "Mixer"]
}]=])
set(MM_PLUGIN_JSON ${CMAKE_CURRENT_BINARY_DIR}/mm-manifest/plugin.json)
file(WRITE ${MM_PLUGIN_JSON} "${MM_PLUGIN_JSON_TEXT}")

create_plugin(
    SOURCE_LIB      ComingInSecond
    PLUGIN_NAME     ComingInSecond   # must match the slug in plugin.json
    PLUGIN_JSON     ${MM_PLUGIN_JSON}
    SOURCE_ASSETS   ${CMAKE_CURRENT_LIST_DIR}/assets
    DESTINATION     ${CMAKE_CURRENT_LIST_DIR}/metamodule-plugins
)

# The SDK always writes <slug>.mmplugin. Rename it to <slug>-v<version>.mmplugin, the
# name 4ms requires for releases, using the version from plugin.json. PLUGIN_NAME itself
# must stay equal to the slug, since it is also the folder the plugin unpacks into.
string(JSON PLUGIN_SLUG GET "${PLUGIN_JSON_TEXT}" slug)
string(JSON PLUGIN_VERSION GET "${PLUGIN_JSON_TEXT}" version)
# Re-run this configure step when plugin.json changes, so a version bump is picked up.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${SOURCE_DIR}/plugin.json)

add_custom_command(TARGET plugin POST_BUILD
    COMMAND ${CMAKE_COMMAND}
        -DDIR=${CMAKE_CURRENT_LIST_DIR}/metamodule-plugins
        -DSLUG=${PLUGIN_SLUG}
        -DVERSION=${PLUGIN_VERSION}
        -P ${CMAKE_CURRENT_LIST_DIR}/rename-plugin.cmake
    VERBATIM
)
