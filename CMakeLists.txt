# Online Updater: updates the plugins on your SD card over Wi-Fi, with a Parrot Wi-Fi adapter on the USB hub.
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

add_executable(updates src/main.c src/card.c src/reg.c src/json.c src/sha256.c)
parrotcart_screen(updates)           # text and pictures, drawn for you: the screen kernel

# The features (docs/features.md). Each one links its code, sets up the
# USB port with only what it needs, and puts its flag in the .CVP's USES:
#   PADS KEYBOARD MOUSE MIDI_IN   the USB port as a host, through a powered hub
#   MIDI_OUT                      the USB port as a MIDI device, on a computer
#   MIDI_TIMED                    with MIDI_IN or MIDI_OUT: MIDI sent on time
#   PSRAM                         the 8 MB PSRAM
#   CARD                          the card: files and saves (a plugin with
#                                 OPENS needs it to read its file)
#   NET                           Wi-Fi through a Parrot Wi-Fi adapter on the hub
# To add one later, add its word here and its code to src/main.c.
cvcart_features(updates NET KEYBOARD CARD)
cvfont_use(updates)                  # the 6x8 font with lower case: 40 columns

# The plugin (docs/plugin-rules.md): the ID is yours for good; the version
# is the release's tag without its v.
cvcart_plugin(updates ID parrotcart.updates NAME "Online Updater" VERSION 0.1.1 BY "Parrot Cart"
              ICON src/icon.txt README CART-README.md FILE UPDATES.CVP)
