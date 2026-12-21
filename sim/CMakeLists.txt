# sim/CMakeLists.txt -- the Parrot Cart simulator, for one plugin.
#
#   cmake -S sim -B build-sim/NAME -DPLUGIN_DIR=/path/to/the/plugin/src
#   cmake --build build-sim/NAME --config Release
#   build-sim/NAME/parrotsim [options]            (parrotsim.exe on Windows)
#
# sim/run.sh (or sim\run.bat) does all three. PLUGIN_DIR is the folder with
# the plugin's own .c and .cpp files, as test/host/build.sh takes it; a
# file that talks to TinyUSB (#include "tusb.h") is left out, as there,
# since the models answer for it, unless it holds main(): then it is built
# against sim/include/tusb.h, a port with nothing plugged in. More, when a
# plugin needs them:
#
#   PLUGIN_SOURCES    more source files or patterns, relative to PLUGIN_DIR
#                     (a ;-list): a library of your own, say
#   PLUGIN_VENDOR     the same, for someone else's code (an emulator's
#                     core): built without UBSan and without warnings, as
#                     its own build would (ASan stays on). A file already in
#                     PLUGIN_DIR or PLUGIN_SOURCES can be named here too
#   PLUGIN_INCLUDES   more include folders
#   PLUGIN_DEFINES    more defines
#   SIM_SANITIZE      ASan and UBSan, for the plugin's own memory bugs (ON
#                     where the compiler has them: Clang and GCC, not on
#                     Windows)
#
# Needs SDL3 (3.2 or later): docs/simulator.md says how to install it, and
# sim/get-sdl.sh builds one into build-sim/sdl3, where this looks too. The
# MIDI ports are RtMidi's, built here from sim/third_party/rtmidi: CoreMIDI
# on macOS, WinMM on Windows, ALSA on Linux (libasound2-dev; without it, no
# ports: --midi-log still works).
cmake_minimum_required(VERSION 3.16)
project(parrotsim C CXX)

set(PLUGIN_DIR "" CACHE PATH "the plugin's own sources")
set(PLUGIN_SOURCES "" CACHE STRING "more sources or patterns, relative to PLUGIN_DIR")
set(PLUGIN_VENDOR "" CACHE STRING "someone else's sources or patterns, relative to PLUGIN_DIR: no UBSan, no warnings")
set(PLUGIN_INCLUDES "" CACHE STRING "more include folders")
set(PLUGIN_DEFINES "" CACHE STRING "more defines")
if(MSVC OR MINGW)
  option(SIM_SANITIZE "ASan and UBSan" OFF)
else()
  option(SIM_SANITIZE "ASan and UBSan" ON)
endif()
if(NOT PLUGIN_DIR OR NOT IS_DIRECTORY "${PLUGIN_DIR}")
  message(FATAL_ERROR "PLUGIN_DIR: the folder with the plugin's .c files, please (-DPLUGIN_DIR=...)")
endif()
get_filename_component(PLUGIN_DIR "${PLUGIN_DIR}" ABSOLUTE)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

get_filename_component(KIT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(SDK "${KIT}/sdk/firmware/revc")

# ---- SDL3, zlib --------------------------------------------------------------------
if(EXISTS "${KIT}/build-sim/sdl3/cmake/SDL3Config.cmake")       # get-sdl.sh, Windows
  set(SDL3_DIR "${KIT}/build-sim/sdl3/cmake")
endif()
list(APPEND CMAKE_PREFIX_PATH "${KIT}/build-sim/sdl3")             # get-sdl.sh, elsewhere
find_package(SDL3 3.2 CONFIG QUIET)
if(NOT SDL3_FOUND)
  message(FATAL_ERROR "SDL3 isn't installed. docs/simulator.md says how (brew install sdl3, "
                      "MSYS2 or vcpkg), or sim/get-sdl.sh builds one into build-sim/sdl3.")
endif()
find_package(ZLIB QUIET)

# ---- the plugin --------------------------------------------------------------------
file(GLOB found_sources "${PLUGIN_DIR}/*.c" "${PLUGIN_DIR}/*.cpp" "${PLUGIN_DIR}/*.cc")
foreach(pattern IN LISTS PLUGIN_SOURCES)
  get_filename_component(pattern "${pattern}" ABSOLUTE BASE_DIR "${PLUGIN_DIR}")
  file(GLOB more "${pattern}")
  if(NOT more)
    message(FATAL_ERROR "PLUGIN_SOURCES: nothing is ${pattern}")
  endif()
  list(APPEND found_sources ${more})
endforeach()
set(vendor_sources "")
foreach(pattern IN LISTS PLUGIN_VENDOR)
  get_filename_component(pattern "${pattern}" ABSOLUTE BASE_DIR "${PLUGIN_DIR}")
  file(GLOB more "${pattern}")
  if(NOT more)
    message(FATAL_ERROR "PLUGIN_VENDOR: nothing is ${pattern}")
  endif()
  list(APPEND vendor_sources ${more})
endforeach()
# the kit's lib/ files and the include folders the plugin's CMakeLists.txt
# gives its target, so the simulator builds what the device build does
# (test/host/plugin.cmake's plugin_parts; test/host/build.sh reads the same)
include("${KIT}/test/host/plugin.cmake")
plugin_parts("${PLUGIN_DIR}" "${KIT}" plugin_lib_sources plugin_cmake_includes)
if(plugin_lib_sources OR plugin_cmake_includes)
  message(STATUS "from its CMakeLists.txt: ${plugin_lib_sources} ${plugin_cmake_includes}")
endif()
list(APPEND found_sources ${plugin_lib_sources})
list(APPEND found_sources ${vendor_sources})
list(REMOVE_DUPLICATES found_sources)
set(plugin_sources "")
set(main_in_cxx OFF)
foreach(f IN LISTS found_sources)
  file(STRINGS "${f}" has_main REGEX "^[ \t]*int[ \t]+main[ \t]*\\(")
  file(STRINGS "${f}" tusb REGEX "#[ \t]*include[ \t]*\"tusb\\.h\"")
  if(tusb AND NOT has_main)
    message(STATUS "left out, as test/host leaves it out (it talks to TinyUSB): ${f}")
    continue()
  endif()
  if(has_main AND f MATCHES "\\.(cpp|cc)$")
    set(main_in_cxx ON)
  endif()
  list(APPEND plugin_sources "${f}")
endforeach()
if(NOT plugin_sources)
  message(FATAL_ERROR "no .c or .cpp files in ${PLUGIN_DIR}")
endif()

# its ID, name and USB features, from its CMakeLists.txt (the folder's own,
# or the one above src/), read as test/host/build.sh reads them: the ID and
# name are the defaults for --id and --name; each feature cvcart_features()
# turns on is a CVUSB_* switch, for the plugin and the models alike
plugin_read("${PLUGIN_DIR}" plugin_features plugin_id name)
foreach(cm "${PLUGIN_DIR}/CMakeLists.txt" "${PLUGIN_DIR}/../CMakeLists.txt")
  if(EXISTS "${cm}")                  # (changed: read again at the next build)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${cm}")
  endif()
endforeach()
if(name)
  set(plugin_name "${name}")
else()
  get_filename_component(plugin_name "${PLUGIN_DIR}" NAME)
  if(plugin_name STREQUAL "src")
    get_filename_component(up "${PLUGIN_DIR}" DIRECTORY)
    get_filename_component(plugin_name "${up}" NAME)
  endif()
endif()
message(STATUS "the plugin: ${plugin_name} (${plugin_id}), from ${PLUGIN_DIR}")
set(shown ${plugin_features})
list(FILTER shown INCLUDE REGEX "^CVUSB_")
string(REPLACE "=1" "" shown "${shown}")
string(REPLACE "CVUSB_" "" shown "${shown}")
message(STATUS "its USB features: ${shown}")
if(plugin_features MATCHES "CVF_CTRL2")
  message(STATUS "its frame kernel reads controller 2 as well (CONTROLLER2)")
endif()

# pins.h, the cart's pin order, as cvframes_use() makes it for a frame plugin
# (sdk/mkpins.py): an emulator plugin that watches the bus itself includes it
set(gen "${CMAKE_BINARY_DIR}/gen")
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_FOUND)
  file(MAKE_DIRECTORY "${gen}")
  execute_process(COMMAND "${Python3_EXECUTABLE}" "${SDK}/sdk/mkpins.py" "${gen}/pins.h" RESULT_VARIABLE pins_failed)
  if(pins_failed)
    message(STATUS "sdk/mkpins.py failed: no pins.h")
  endif()
else()
  message(STATUS "no Python 3: no pins.h (sdk/mkpins.py)")
endif()

# The plugin's files look in its own folders first, as on the cart; the
# simulator's own files and the SDK's look in the SDK's first, so a
# plugin's vdp.h (an emulator's) doesn't hide midihello's from them.
set(stand_ins
  "${KIT}/test/host/include"          # the models' stand-ins for the pico-sdk (first: cvpsram.h too)
  "${CMAKE_CURRENT_LIST_DIR}/include") # and the simulator's
set(sdk_includes "${KIT}/lib" "${SDK}/sdk" "${SDK}/midihello" "${SDK}/sdplayer" "${gen}")
set(includes ${stand_ins} "${PLUGIN_DIR}" ${PLUGIN_INCLUDES} ${plugin_cmake_includes} ${sdk_includes})
set(sim_includes ${stand_ins} ${sdk_includes})
if(APPLE)
  list(APPEND includes "${CMAKE_CURRENT_LIST_DIR}/compat/macos")   # <malloc.h>, which some cores include
endif()

# The free RAM past .bss: on the cart from the linker's __bss_end__ to the
# launch block. Here it's sim_free_ram (sim/extra.c), SIM_FREE_RAM bytes.
set(free_ram SIM_FREE_RAM=307200)

# CVL_BLOCK, the launch block, is the models' copy here (test/host's
# include/host_cvl.h, given to every file first, as test/host/build.sh does)
set(host_cvl "${KIT}/test/host/include/host_cvl.h")
if(MSVC)
  set(common_options /W3 /utf-8 "/FI${CMAKE_CURRENT_LIST_DIR}/compat/msvc/msvc.h" "/FI${host_cvl}")
  list(APPEND includes "${CMAKE_CURRENT_LIST_DIR}/compat/msvc")
  list(APPEND sim_includes "${CMAKE_CURRENT_LIST_DIR}/compat/msvc")
else()
  # (-Wno-deprecated-declarations: macOS's sprintf, fine in code for the Pico)
  set(common_options -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter -Wno-deprecated-declarations
                     -include "${host_cvl}")
  if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    # (GCC at -O2: text cut to fit 32 columns on purpose, in the SDK and the examples)
    list(APPEND common_options -Wno-format-truncation -Wno-stringop-truncation)
  endif()
endif()
if(SIM_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()
# Unused functions are left out at the link, as on the cart: an emulator
# core's calls that the plugin never makes need no stubs. (MSVC's Release
# link does it already.)
if(APPLE)
  add_link_options(-Wl,-dead_strip)
elseif(NOT MSVC)
  add_compile_options(-ffunction-sections -fdata-sections)
  add_link_options(-Wl,--gc-sections)
endif()
# someone else's code (PLUGIN_VENDOR): its warnings and its undefined
# behaviour (a shift of a negative number, a read off a word's boundary)
# are its own, so not reported; ASan still checks its memory
if(vendor_sources)
  if(MSVC)
    set_source_files_properties(${vendor_sources} PROPERTIES COMPILE_OPTIONS "/w")
  else()
    set_source_files_properties(${vendor_sources} PROPERTIES COMPILE_OPTIONS "-w;-fno-sanitize=undefined")
  endif()
endif()

# the plugin's files, its main() renamed (in C++, then handed on as C by cxxmain.cpp)
add_library(plugin OBJECT ${plugin_sources})
target_include_directories(plugin PRIVATE ${includes})
target_compile_options(plugin PRIVATE ${common_options})
target_compile_definitions(plugin PRIVATE $<$<COMPILE_LANGUAGE:C>:main=plugin_main>
                                          $<$<COMPILE_LANGUAGE:CXX>:main=plugin_main_cxx> ${plugin_features}
                                          __bss_end__=sim_free_ram ${free_ram} ${PLUGIN_DEFINES})
if(APPLE)
  # an ELF section by name (QuickNES: __attribute__((section(".time_critical.x"))))
  # isn't a Mach-O one: there, a plain "used" instead
  target_compile_options(plugin PRIVATE "-Dsection(x)=used")   # (as a definition, CMake drops it)
endif()

# ---- RtMidi: this computer's MIDI ports (sim/third_party/rtmidi, as it is) ------------
set(RTMIDI "${CMAKE_CURRENT_LIST_DIR}/third_party/rtmidi")
add_library(rtmidi STATIC "${RTMIDI}/RtMidi.cpp" "${RTMIDI}/rtmidi_c.cpp")
target_include_directories(rtmidi PUBLIC "${RTMIDI}")
if(MSVC)
  target_compile_options(rtmidi PRIVATE /w /EHsc)       # (its warnings aren't ours to fix)
else()
  target_compile_options(rtmidi PRIVATE -w)
endif()
if(APPLE)
  target_compile_definitions(rtmidi PRIVATE RTMIDI_API_CORE)
  target_link_libraries(rtmidi PUBLIC "-framework CoreServices" "-framework CoreAudio" "-framework CoreMIDI"
                                      "-framework CoreFoundation")
elseif(WIN32)
  target_compile_definitions(rtmidi PRIVATE RTMIDI_API_WINMM)
  target_link_libraries(rtmidi PUBLIC winmm)
else()
  find_package(Threads REQUIRED)
  target_link_libraries(rtmidi PUBLIC Threads::Threads)
  find_package(ALSA QUIET)
  if(ALSA_FOUND)
    target_compile_definitions(rtmidi PRIVATE RTMIDI_API_ALSA)
    target_link_libraries(rtmidi PUBLIC ALSA::ALSA)
  else()
    message(STATUS "no ALSA (libasound2-dev): no MIDI ports, only --midi-log")
  endif()
endif()

# ---- the SDK's optional parts --------------------------------------------------------
# what a plugin adds to its own CMake sources when it uses it (swzip.c: zip
# files; cvfont.c and cvedit.c, by cvfont_use() and cvedit_use()), as a
# library, so it fills in only what the plugin's own files don't have: a
# plugin with its own copy still links. vdp.c too, for the plugin's
# canvas_*() calls: the simulator's own copy has other names (below)
add_library(sdkextra STATIC "${SDK}/sdk/swzip.c" "${SDK}/sdk/cvfont.c" "${SDK}/sdk/cvedit.c"
                            "${SDK}/midihello/vdp.c")
target_include_directories(sdkextra PRIVATE ${sim_includes})
target_compile_options(sdkextra PRIVATE ${common_options})

# ---- the simulator -----------------------------------------------------------------
add_executable(parrotsim
  main.c model.c audio.c psg.c input.c card.c extra.c midi.c
  "${KIT}/test/host/tms9918.c"
  "${SDK}/midihello/vdp.c" "${SDK}/sdplayer/fsro.c" "${SDK}/sdk/cvscreen.c" "${SDK}/sdk/swpro.c"
  "${SDK}/sdk/cvusb_keys.c" "${SDK}/sdk/cvusb_midi.c" "${SDK}/sdk/cvmidiq.c" "${SDK}/sdk/cvscale.c"
  "${SDK}/sdk/cvnet.c" "${SDK}/sdk/cvpico.c"
  $<TARGET_OBJECTS:plugin>)
if(main_in_cxx)
  target_sources(parrotsim PRIVATE cxxmain.cpp)
endif()
# host.c wraps the SDK's cvs_update to watch it (as test/host/build.sh builds it)
set_source_files_properties("${SDK}/sdk/cvscreen.c" PROPERTIES COMPILE_DEFINITIONS cvs_update=sdk_cvs_update)
target_include_directories(parrotsim PRIVATE ${sim_includes})
target_compile_options(parrotsim PRIVATE ${common_options})
target_compile_definitions(parrotsim PRIVATE SIM_PLUGIN_ID="${plugin_id}" SIM_PLUGIN_NAME="${plugin_name}" ${plugin_features}
                                             ${free_ram})
# The simulator's own functions are sim_*, so a plugin's psg_init or
# audio_write (an emulator core's) is its own. The SDK's vdp.c, which the
# console's model runs the lists with, is renamed the same way in here: an
# emulator's vdp_init and vdp_run don't meet it, and the plugin's own calls
# to it find sdkextra's copy.
foreach(f vdp_init vdp_run vdp_list vdp_list_reg vdp_picture vdp_rgb canvas_init canvas_all_dirty canvas_fill canvas_text)
  target_compile_definitions(parrotsim PRIVATE ${f}=sim_${f})
endforeach()
target_link_libraries(parrotsim PRIVATE sdkextra SDL3::SDL3 rtmidi)
if(ZLIB_FOUND)
  target_link_libraries(parrotsim PRIVATE ZLIB::ZLIB)
else()
  message(STATUS "no zlib: PNGs are stored uncompressed (sim/compat/zlib)")
  target_sources(parrotsim PRIVATE compat/zlib/minizlib.c)
  set_source_files_properties(model.c PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_LIST_DIR}/compat/zlib")
endif()
if(UNIX AND NOT APPLE)
  target_link_libraries(parrotsim PRIVATE m)
endif()
# the program where run.sh and run.bat look, whatever the generator
foreach(config Debug Release RelWithDebInfo MinSizeRel)
  string(TOUPPER ${config} c)
  set_target_properties(parrotsim PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${c} "${CMAKE_BINARY_DIR}")
endforeach()
# a shared SDL3.dll beside it (vcpkg's, or the SDL3-devel zip's)
if(WIN32 AND NOT CMAKE_VERSION VERSION_LESS 3.21)
  add_custom_command(TARGET parrotsim POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:parrotsim> $<TARGET_FILE_DIR:parrotsim>
    COMMAND_EXPAND_LISTS)
endif()
