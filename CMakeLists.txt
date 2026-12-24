# Online Updater: updates the plugins on your SD card over Wi-Fi, with a Parrot Wi-Fi adapter on the USB hub,
# and makes a new Raspberry Pi Pico 2 W into that adapter (pico/PARROTWIFI.UF2 travels inside UPDATES.CVP).
#
#   cmake -B build -G Ninja -DPICO_SDK_PATH=$HOME/pico-sdk
#   ninja -C build                     -> build/UPDATES.CVP
#
# and copy the .CVP into the card's /PLUGINS folder (docs/getting-started.md).
# Made by tools/new-plugin.py.
cmake_minimum_required(VERSION 3.13)
include(cmake/parrotcart.cmake)
project(updates C CXX ASM)
parrotcart_init()

# The same source makes the same file, whenever and wherever it's built (your
# Mac today, GitHub's release build tomorrow): __DATE__ and __TIME__ come from
# SOURCE_DATE_EPOCH, fixed here (2026-12-19).
set(BUILD_EPOCH 1797638400)
set(CMAKE_C_COMPILER_LAUNCHER ${CMAKE_COMMAND} -E env SOURCE_DATE_EPOCH=${BUILD_EPOCH})
set(CMAKE_CXX_COMPILER_LAUNCHER ${CMAKE_COMMAND} -E env SOURCE_DATE_EPOCH=${BUILD_EPOCH})

add_executable(updates src/main.c src/card.c src/reg.c src/json.c src/sha256.c src/qr.c src/uf2pick.c src/ui.c)
parrotcart_screen(updates)           # text and pictures, drawn for you: the screen kernel
set_source_files_properties(src/qr.c PROPERTIES COMPILE_OPTIONS -Os)   # (once per setup: small, not fast)

# The features (docs/features.md). Each one links its code, sets up the
# USB port with only what it needs, and puts its flag in the .CVP's USES:
#   PADS KEYBOARD MOUSE MIDI_IN   the USB port as a host, through a powered hub
#   MIDI_OUT                      the USB port as a MIDI device, on a computer
#   MIDI_TIMED                    with MIDI_IN or MIDI_OUT: MIDI sent on time
#   PSRAM                         the 8 MB PSRAM
#   CARD                          the card: files and saves (a plugin with
#                                 OPENS needs it to read its file)
#   NET                           Wi-Fi through a Parrot Wi-Fi adapter on the hub
#   PICO_UF2                      a UF2 onto a Pico 2 in its USB bootloader on the hub
# To add one later, add its word here and its code to src/main.c.
cvcart_features(updates NET KEYBOARD CARD PICO_UF2)
cvfont_use(updates)                  # the 6x8 font with lower case: 40 columns

# The plugin (docs/plugin-rules.md): the ID is yours for good; the version
# is the release's tag without its v.
cvcart_plugin(updates ID parrotcart.updates NAME "Online Updater" VERSION 0.3.0 BY "Parrot Cart"
              ICON src/icon.txt README CART-README.md FILE UPDATES.CVP)

# (Help shows the version: src/main.c has it too)
file(STRINGS src/main.c app_version REGEX "^#define VERSION \"0.3.0\"")
if (NOT app_version)
    message(FATAL_ERROR "src/main.c's VERSION isn't this file's")
endif()

# The Parrot Wi-Fi adapter's firmware travels at the end of UPDATES.CVP, so a
# new Pico 2 W can be set up with no computer and no other file
# (pico/uf2.py). src/firmware.h has its version, size and SHA-256: made from
# pico/PARROTWIFI.UF2, and checked here against it.
set(PW_UF2 ${CMAKE_CURRENT_SOURCE_DIR}/pico/PARROTWIFI.UF2)
execute_process(COMMAND python3 -I ${CMAKE_CURRENT_SOURCE_DIR}/pico/uf2.py check ${PW_UF2}
                        ${CMAKE_CURRENT_SOURCE_DIR}/src/firmware.h RESULT_VARIABLE pw_ok)
if (NOT pw_ok EQUAL 0)
    message(FATAL_ERROR "src/firmware.h isn't pico/PARROTWIFI.UF2's (pico/uf2.py header)")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${PW_UF2} ${CMAKE_CURRENT_SOURCE_DIR}/src/firmware.h)
set_property(TARGET updates APPEND PROPERTY LINK_DEPENDS ${PW_UF2})
add_custom_command(TARGET updates POST_BUILD
    COMMAND python3 -I ${CMAKE_CURRENT_SOURCE_DIR}/pico/uf2.py append ${CMAKE_CURRENT_BINARY_DIR}/UPDATES.CVP ${PW_UF2}
    COMMENT "Parrot Wi-Fi into UPDATES.CVP"
    VERBATIM)
