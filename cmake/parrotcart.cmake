# parrotcart.cmake -- what every Parrot Cart plugin's CMakeLists.txt starts with.
#
#   cmake_minimum_required(VERSION 3.13)
#   include(cmake/parrotcart.cmake)       # the board, the pico-sdk, TinyUSB
#   project(myplugin C CXX ASM)
#   parrotcart_init()                     # pico_sdk_init() and the cart's SDK
#
#   add_executable(myplugin src/main.c)
#   parrotcart_screen(myplugin)           # text and pictures: cvkernel + cvscreen
#                                         # (or parrotcart_frames: a list every TV frame)
#   cvcart_plugin(myplugin ID you.myplugin NAME "My Plugin" VERSION 0.1.0 ...)
#
# The cart's SDK is the copy in sdk/ (tools/update-sdk.sh refreshes it); its
# own CMake functions are in sdk/firmware/revc/sdk/cvplugin.cmake:
# cvkernel_use, cvframes_use, cvcart_features (the USB features, the PSRAM
# and the card: docs/features.md), cvcart_plugin; and by hand cvsd_use,
# cvpsram_use, cvpad_use. Both USB ways build the USB code at -Os
# (CVUSB_OPTIMIZE); ${CVPAD_SOURCES} names the pad files, for a plugin that
# sets their flags itself instead of listing them.
#
# The pico-sdk: -DPICO_SDK_PATH=dir, or the environment's PICO_SDK_PATH, or
# -DPICO_SDK_FETCH_FROM_GIT=ON (version 2.1.1).
get_filename_component(PARROTCART_DIR ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)
set(PARROTCART_SDK ${PARROTCART_DIR}/sdk/firmware/revc)

# the cart: an RP2350B with 16 MB of flash and 8 MB of PSRAM
set(PICO_BOARD_HEADER_DIRS ${PARROTCART_SDK}/cvcart_revc/boards)
set(PICO_BOARD cvcart_revc)
set(PICO_PLATFORM rp2350-arm-s)
if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
if (NOT PICO_SDK_FETCH_FROM_GIT_TAG)
    set(PICO_SDK_FETCH_FROM_GIT_TAG 2.1.1)
endif()

# USB from the SDK's TinyUSB (0.21 and fixes), not the pico-sdk's 0.18, whose
# host stops the plugin for half a second whenever something is plugged in
# (sdk/firmware/revc/sdk/tinyusb/VENDORED.md). Before pico_sdk_import.
include(${PARROTCART_SDK}/sdk/cvpad_tinyusb.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/pico_sdk_import.cmake)

macro(parrotcart_init)
    # (pico-sdk 2.1.1's picotool step hands add_custom_command(TARGET) a
    # DEPENDS it never took: CMake 3.31 and later warn about it, CMP0175,
    # on every plugin. The pico-sdk's folder leaves the policy unset, so its
    # default here is the old way, which lets it be, as earlier CMakes did.)
    set(CMAKE_POLICY_DEFAULT_CMP0175 OLD)
    pico_sdk_init()
    if (NOT PICO_SDK_VERSION_STRING VERSION_EQUAL "2.1.1")
        message(WARNING "The cart's SDK is built and tested with pico-sdk 2.1.1; this is ${PICO_SDK_VERSION_STRING}")
    endif()
    include(${PARROTCART_SDK}/sdk/cvplugin.cmake)
endmacro()

# A plugin that draws its screen on the cart (text, shapes, 256x192 in 15
# colours): the console runs the SDK's screen kernel, which also plays 4
# PSG voices and reports the wired controller. Most plugins want this.
function(parrotcart_screen TARGET)
    cvkernel_use(${TARGET})
    target_include_directories(${TARGET} PRIVATE ${PARROTCART_DIR}/lib ${PARROTCART_SDK}/midihello)
    _parrotcart_common(${TARGET})
endfunction()

# A plugin that makes a whole picture every TV frame (an emulator, a video
# player): the console runs the SDK's frame kernel, one command list a frame.
# Core 1 serves the lists with the two-sample bus loop (cvframes_serve2,
# sdk/.../cvfserve.S), which acts on an address only once two samples of the
# pins agree. That cured The Empire Strikes Back's glitches on a console,
# and all the cart's frame plugins are built with it. cvscale.c (the 3/4
# scaler, cvscale.h) is built in too. The linker leaves it out if nothing
# calls it.
#
#   parrotcart_frames(mygame [CONTROLLER2] [BACK_TO_BACK])
#
# CONTROLLER2: the kernel reads the console's controller 2 as well, for
# cvf_input2(). It costs 179 Z80 cycles at the start of every frame, so
# leave it out of a plugin that doesn't read controller 2.
#
# BACK_TO_BACK: the plugin makes its lists a little longer than a frame, so
# the console runs them one straight after another and a list's length is
# the sample clock (sample sound through the three-tone DAC). It changes
# nothing on the cart (the plugin can test CVF_BACK_TO_BACK); it tells the
# models in test/ and sim/ to check those lists as back to back instead of
# failing them for running past their frame (docs/testing.md).
function(parrotcart_frames TARGET)
    cmake_parse_arguments(P "CONTROLLER2;BACK_TO_BACK" "" "" ${ARGN})
    if (P_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "parrotcart_frames(${TARGET}): ${P_UNPARSED_ARGUMENTS}? The options are CONTROLLER2 and BACK_TO_BACK")
    endif()
    if (P_BACK_TO_BACK)
        target_compile_definitions(${TARGET} PRIVATE CVF_BACK_TO_BACK=1)
    endif()
    cvframes_use(${TARGET})
    cvframes_serve2(${TARGET})
    if (P_CONTROLLER2)
        cvframes_controller2(${TARGET})
    endif()
    target_sources(${TARGET} PRIVATE ${PARROTCART_SDK}/sdk/cvscale.c)
    target_include_directories(${TARGET} PRIVATE ${PARROTCART_DIR}/lib ${PARROTCART_SDK}/midihello)
    _parrotcart_common(${TARGET})
endfunction()

# A plugin written in Lua (docs/lua.md): the Lua runtime in lua/, with the
# app's scripts built in.
#
#   add_executable(mygame)
#   cvcart_features(mygame PSRAM CARD PADS)     # PSRAM and CARD always; the USB ones you use
#   parrotcart_lua(mygame MAIN src/main.lua [FILES src/enemy.lua src/level1.txt ...] [HOME /MYGAME])
#   cvcart_plugin(mygame ID you.mygame NAME "My Game" VERSION 0.1.0 HOME /MYGAME ...)
#
# MAIN is the script the plugin starts. FILES are the others: more scripts
# for require, and anything file.read() should find. Each is known by its
# path from MAIN's folder (src/enemy.lua is "enemy.lua"). HOME is the
# folder on the card where the app's saves go, the same one cvcart_plugin()
# is given. The scripts are stored deflated when that saves RAM
# (tools/lua-embed.py): they're inflated as they load.
#
# Without MAIN it's the Lua plugin itself (lua/CMakeLists.txt), which runs
# scripts from the card.
function(parrotcart_lua TARGET)
    cmake_parse_arguments(P "" "MAIN;HOME" "FILES" ${ARGN})
    get_target_property(features ${TARGET} CVCART_FEATURES)
    if (NOT features MATCHES "PSRAM" OR NOT features MATCHES "CARD")
        message(FATAL_ERROR "parrotcart_lua(${TARGET}): call cvcart_features(${TARGET} PSRAM CARD ...) first. "
            "Lua keeps big values in the PSRAM and reads the card")
    endif()
    set(LUA ${PARROTCART_DIR}/lua)
    target_sources(${TARGET} PRIVATE ${LUA}/main.c ${LUA}/api.c ${LUA}/card.c ${LUA}/heap.c ${LUA}/port.c
                   ${LUA}/sdk_cvfont.c ${LUA}/sdk_cvedit.c
                   ${LUA}/lua_vm.c ${LUA}/lua_libs.c)
    # A plugin's code is in the same RAM as Lua's values, so only the part
    # that runs a script is built for speed, and the rest for size.
    set_source_files_properties(${LUA}/lua_vm.c ${LUA}/heap.c PROPERTIES COMPILE_OPTIONS "-O2")
    set_source_files_properties(${LUA}/lua_libs.c ${LUA}/main.c ${LUA}/api.c ${LUA}/card.c ${LUA}/port.c
                                ${LUA}/sdk_cvfont.c ${LUA}/sdk_cvedit.c
                                PROPERTIES COMPILE_OPTIONS "-Os")
    parrotcart_screen(${TARGET})
    target_include_directories(${TARGET} PRIVATE ${LUA})
    target_link_libraries(${TARGET} pico_rand)
    if (P_HOME)
        target_compile_definitions(${TARGET} PRIVATE "CVLUA_HOME=\"${P_HOME}\"")
    endif()
    if (P_MAIN)
        get_filename_component(main ${P_MAIN} ABSOLUTE)
        get_filename_component(base ${main} DIRECTORY)
        set(files ${main})
        foreach (f ${P_FILES})
            get_filename_component(f ${f} ABSOLUTE)
            list(APPEND files ${f})
        endforeach()
        set(header ${CMAKE_CURRENT_BINARY_DIR}/${TARGET}_lua_app.h)
        add_custom_command(
            OUTPUT ${header}
            COMMAND python3 ${PARROTCART_DIR}/tools/lua-embed.py ${header} ${base} ${files}
            DEPENDS ${files} ${PARROTCART_DIR}/tools/lua-embed.py
            VERBATIM)
        # the inflater, for the scripts lua-embed.py stores deflated
        target_sources(${TARGET} PRIVATE ${header} ${LUA}/sdk_swzip.c)
        set_source_files_properties(${LUA}/sdk_swzip.c PROPERTIES COMPILE_OPTIONS "-Os")
        target_compile_definitions(${TARGET} PRIVATE "CVLUA_APP_HEADER=\"${header}\"")
    elseif (P_FILES)
        message(FATAL_ERROR "parrotcart_lua(${TARGET}): FILES without MAIN, the script the plugin starts")
    endif()
endfunction()

function(_parrotcart_common TARGET)
    # no serial console: the USB port is the plugin's to use, and printf
    # would bring in 19K of newlib that a plugin in SRAM can't spare
    pico_enable_stdio_usb(${TARGET} 0)
    pico_enable_stdio_uart(${TARGET} 0)
    target_compile_options(${TARGET} PRIVATE -Wall -Wextra -Wno-stringop-truncation)
    # after each link, the RAM it leaves below the launch block at
    # 0x2007EC00, and by how much it's over when it doesn't fit
    # (cmake/ramfit.sh; the link itself is unchanged). A copy of the kit
    # without ramfit.sh, or a machine without sh, links as before.
    find_program(PARROTCART_SH sh)
    if(EXISTS "${PARROTCART_DIR}/cmake/ramfit.sh" AND PARROTCART_SH)
        set_property(TARGET ${TARGET} PROPERTY RULE_LAUNCH_LINK
            "\"${PARROTCART_SH}\" \"${PARROTCART_DIR}/cmake/ramfit.sh\" \"${CMAKE_OBJDUMP}\" ${TARGET} --")
    endif()
endfunction()
