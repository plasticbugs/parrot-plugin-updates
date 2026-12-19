// cvpad_xi.h -- cvpad.c's TinyUSB class drivers: Xbox pads (xinput.h), the
// Switch 2 Pro's vendor interface (sw2pro.h), and the vendor interface of a
// pad the table has (cvpadtab.h).
//
// TinyUSB takes an application's class drivers from one function,
// usbh_app_driver_get_cb(), as one array. cvpad.c defines that function
// with these three (CVPAD_DRIVERS). Firmware that has drivers of its own
// defines CVPAD_OWN_APP_DRIVERS for cvpad.c, and puts CVPAD_DRIVERS in its
// own array (cvusb_midih.c does, beside its MIDI driver).
#pragma once
#include "tusb.h"
#include "host/usbh_pvt.h"

bool cvpad_xi_init(void);
bool cvpad_xi_deinit(void);
uint16_t cvpad_xi_open(uint8_t rhport, uint8_t daddr, tusb_desc_interface_t const *itf, uint16_t max_len);
bool cvpad_xi_set_config(uint8_t daddr, uint8_t itf_num);
bool cvpad_xi_xfer_cb(uint8_t daddr, uint8_t ep, xfer_result_t result, uint32_t n);
void cvpad_xi_close(uint8_t daddr);

bool cvpad_s2_init(void);
bool cvpad_s2_deinit(void);
uint16_t cvpad_s2_open(uint8_t rhport, uint8_t daddr, tusb_desc_interface_t const *itf, uint16_t max_len);
bool cvpad_s2_set_config(uint8_t daddr, uint8_t itf_num);
bool cvpad_s2_xfer_cb(uint8_t daddr, uint8_t ep, xfer_result_t result, uint32_t n);
void cvpad_s2_close(uint8_t daddr);

bool cvpad_pt_init(void);
bool cvpad_pt_deinit(void);
uint16_t cvpad_pt_open(uint8_t rhport, uint8_t daddr, tusb_desc_interface_t const *itf, uint16_t max_len);
bool cvpad_pt_set_config(uint8_t daddr, uint8_t itf_num);
bool cvpad_pt_xfer_cb(uint8_t daddr, uint8_t ep, xfer_result_t result, uint32_t n);
void cvpad_pt_close(uint8_t daddr);

#define CVPAD_XI_DRIVER                                                                                       \
    {                                                                                                         \
        .name = "XINPUT", .init = cvpad_xi_init, .deinit = cvpad_xi_deinit, .open = cvpad_xi_open,            \
        .set_config = cvpad_xi_set_config, .xfer_cb = cvpad_xi_xfer_cb, .close = cvpad_xi_close,             \
    }

#define CVPAD_S2_DRIVER                                                                                       \
    {                                                                                                         \
        .name = "SWITCH2", .init = cvpad_s2_init, .deinit = cvpad_s2_deinit, .open = cvpad_s2_open,           \
        .set_config = cvpad_s2_set_config, .xfer_cb = cvpad_s2_xfer_cb, .close = cvpad_s2_close,             \
    }

#define CVPAD_PT_DRIVER                                                                                       \
    {                                                                                                         \
        .name = "PADTABLE", .init = cvpad_pt_init, .deinit = cvpad_pt_deinit, .open = cvpad_pt_open,          \
        .set_config = cvpad_pt_set_config, .xfer_cb = cvpad_pt_xfer_cb, .close = cvpad_pt_close,             \
    }

// all three, for an array: the table's first (it takes only an interface a
// table entry names, and the firmware's list is newer than the drivers built
// in), then the Switch 2 Pro's (only a 057E:2069's interface 1). A plugin's
// build has no Switch 2 Pro driver (CVPAD_S2 0, cvplugin.cmake): two then.
#if defined(CVPAD_S2) && !CVPAD_S2
#define CVPAD_DRIVERS CVPAD_PT_DRIVER, CVPAD_XI_DRIVER
#else
#define CVPAD_DRIVERS CVPAD_PT_DRIVER, CVPAD_S2_DRIVER, CVPAD_XI_DRIVER
#endif
