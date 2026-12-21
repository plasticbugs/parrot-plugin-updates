// msc_test.c's TinyUSB configuration: the cart's for PICO_UF2
// (cvusb_tusb/tusb_config.h), for a host with no MCU, so sdk/tinyusb's
// msc_host.c and cvusb_pico.c build on the Mac
#pragma once
#define CFG_TUSB_MCU                OPT_MCU_NONE
#define CFG_TUSB_OS                 OPT_OS_NONE
#define CFG_TUSB_DEBUG              0
#define CFG_TUH_ENABLED             1
#define CFG_TUH_MAX_SPEED           OPT_MODE_FULL_SPEED
#define CFG_TUH_ENUMERATION_BUFSIZE 1024
#define CFG_TUH_HUB                 3
#define CFG_TUH_DEVICE_MAX          8
#define CFG_TUH_ENDPOINT_MAX        8
#define CFG_TUH_INTERFACE_MAX       8
#define CFG_TUH_MSC                 1
#define CFG_TUH_MSC_MAXLUN          1
