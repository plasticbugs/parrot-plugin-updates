# busloop: the SDK's two bus loops in the smallest plugins that start them,
# for the simulators (../clock.sh). Not for the card.
#
#   cmake -B build -G Ninja -DPICO_SDK_PATH=$HOME/pico-sdk [-DBUS_MHZ=200] [-DOLD_LOOP=ON]
#   ninja -C build      -> build/frames.elf (cvframes), build/screen.elf (cvkernel)
#
# BUS_MHZ builds the loops' counts for that clock alone (cvclock.h's
# CVCART_BUS_MHZ, 150 to 250) without setting it: the simulators run them at
# whatever clock they are told. OLD_LOOP: frames.elf with cvframes.c's loop
# instead of cvfserve.S.
cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/../../../cvcart_revc/boards)
set(PICO_BOARD cvcart_revc)
set(PICO_PLATFORM rp2350-arm-s)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
if (NOT PICO_SDK_PATH)
  set(PICO_SDK_PATH $ENV{PICO_SDK_PATH})
endif()
include(${PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(busloop C CXX ASM)
pico_sdk_init()
include(${CMAKE_CURRENT_LIST_DIR}/../../cvplugin.cmake)

set(BUS_MHZ 150 CACHE STRING "the clock the bus loops are counted for")
option(OLD_LOOP "frames.elf with cvframes.c's loop" OFF)

add_executable(frames frames.c)
cvframes_use(frames)
if (NOT OLD_LOOP)
  cvframes_serve2(frames)
endif()
add_executable(screen screen.c)
cvkernel_use(screen)
foreach (t frames screen)
  target_compile_definitions(${t} PRIVATE CVCART_BUS_MHZ=${BUS_MHZ})
  pico_enable_stdio_usb(${t} 0)
  pico_enable_stdio_uart(${t} 0)
endforeach()
cvcart_plugin(frames ID parrotcart.test.frames NAME "Bus Test Frames" VERSION 0.0.1)
cvcart_plugin(screen ID parrotcart.test.screen NAME "Bus Test Screen" VERSION 0.0.1)
