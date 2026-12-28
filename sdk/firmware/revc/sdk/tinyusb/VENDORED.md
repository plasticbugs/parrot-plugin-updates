# TinyUSB, for the plugins' USB game pads

From https://github.com/hathach/tinyusb, `master` at commit
`ad7c83db8a11f7f05869eb39c10b0f158c77880b` (2026-11-15: release 0.21.0 of
2026-06-30 and the fixes since), MIT (`LICENSE`). A plugin that includes
`../cvpad_tinyusb.cmake` before `pico_sdk_import.cmake` builds its USB host
from here instead of the pico-sdk's TinyUSB 0.18 (`PICO_TINYUSB_PATH`).

## Why not the pico-sdk's 0.18

With 0.18 as the host, the NES plugin on the console (0.4.2) stopped for
half a second at a time and then went back to the menu with `panic Can't
continue xfer on inactive ep`, when a pad was already plugged in at the
start.

- 0.18's enumeration waits inside `tuh_task()`: 500 ms for a device on the
  port, 450 ms for each one behind a hub, 100 ms before a retry
  (`tusb_time_delay_ms_api`, a `sleep_ms`). Since 0.21 they are deferred
  (`usbh_defer_func_ms_async`), and `tuh_task()` returns at once: on the
  console the pads' task's longest run was 0.05 ms (NES 0.4.3).
- 0.18's RP2040 host driver panics on a buffer that completes for an
  endpoint with no transfer (after a STALL, a timeout or a device going
  away), never ends a control transfer that timed out, and leaves
  enumeration stuck for good when the device at address 0 is unplugged.

## Why not 0.21.0 as released

NES 0.4.3 had 0.21.0: no stops and no panic on the console, but a Switch
Pro Controller was found on some runs and not on others. 0.21.0's RP2040
host driver was new in it (rewritten March to May 2026), and what has been
fixed in it since is what a session of plugging pads in and out meets:

- `hcd_device_close()` left a closed endpoint's interrupt slot number in
  its pool entry. The entry's next owner (a control endpoint, say) was then
  taken for an interrupt endpoint, and a completed buffer could be given to
  the stale entry instead of the live one: the pad's reports, or the
  Switch start's replies, never arrive. Which devices went in and out
  before decides whether it happens. (3174e760, #4177.)
- A STALLed or timed-out control transfer left its buffer AVAILABLE and the
  next transfer panicked; `hcd_edpt_abort_xfer()` was a stub, so usbh's
  control watchdog couldn't end a transfer (e2048238, #4166).
- The HOST_RESUME interrupt was enabled and never acknowledged (38bd85a0).

## The RP2 host driver from a later master

`src/portable/raspberrypi/rp2040/hcd_rp2040.c`, `rp2040_usb.c` and
`rp2040_usb.h` are `master`'s at commit
`befe85e0e07afc0c87ca78598821c461d4229bc5` (2026-12-01). That brings in
upstream's rp2-hcd-sweep series (2c6024c8 and the commits after it, merged
after ad7c83db).

On the RP2350 the controller's hardware poller for interrupt endpoints
made a Logitech F310 behind a GL3523 hub useless. About 0.6 s after each
enumeration the hub disabled the pad's port (C_PORT_ENABLE, status
0x0101), so the pad's reports never came (Pad Test 0.1.9, mode SLOT).
Polled on EPX instead, the F310 worked. Upstream found that a poll the
poller makes can corrupt the transfer on EPX when it times out.

Now every interrupt endpoint, a hub's status endpoint too, is polled on
EPX. When an endpoint's bInterval is due, `sof_service()` makes its poll
pending, and a NAK stops the poll until the next interval. The poller is
not used. HOST_SOF is enabled while any interrupt endpoint has a transfer
waiting, so with a pad or a hub on the port there is one more interrupt
each millisecond, on the core that started TinyUSB (core 0 in the menu
and the plugins; core 1 has the bus and its priority).

The series also:

- resends an IN after a DATA_SEQ error, up to 3 times, instead of
  failing it (9000f89d). Our own patch for that panic is gone;
- gives back the data toggles of a failed transfer's unsent buffers
  (522a7da4);
- lets the SIE retry a timed-out transaction twice and then holds EPX
  for 1 ms (342c1416, b3bc0364);
- re-arms a transfer resumed after a NAK stop (964943ee);
- implements `hcd_edpt_close()` (8ca10714).

Upstream changed the RP2040 the same way (75f08808, ef1286f1). The cart
is an RP2350.

`src/host/usbh.c` and `usbh.h` take upstream 19597d5a with it: a
transfer the driver no longer has (it completed and its event is queued)
is not aborted, and its endpoint stays busy until that event.

## What is here

`src/` without the other families' `portable/` drivers, and the files of
`hw/bsp` that the pico-sdk's build reads.

Changed, each marked `cvcart`:

- `src/host/hub.c`: Get Hub Descriptor asks for descriptor type 0x29 in
  wValue (USB 2.0 11.24.2.5), not 0, which a VIA VL817 hub (2109:2817)
  stalls. (`../../midihello/tinyusb_fix/hub.c` is the same fix for 0.18.)
- `src/host/hub.c`, `hub.h` and `usbh.c`: a hub's ports are read at its
  start and then one every 100 ms (`hub_poll()`), as a Genesys GL3523 (the
  Anker hubs) never reports a change on its status endpoint. A port read
  connected but disabled, or empty while usbh still has a device there, with
  no change flagged, is taken as an unplug and a plug (or an unplug): a pad
  whose mode switch makes it re-enumerate between two reads was missed on
  the GL3523. A port the hub disabled with a device on it (C_PORT_ENABLE) is
  the same, as Linux does it. Weak callbacks show all this on Pad Test.
- `src/host/hub.c`, `usbh.c` and `usbh.h`: a port the hub keeps disabling
  is given up on. The third disable within 10 s, with no data from the
  device in between (`tuh_data_seen()`), takes the device away. The port
  is then left alone till it reads empty, the hub flags a connection
  change, or the cart starts again. A plugin never sits in a loop of
  enumerations. `tuh_hub_retry_ports()` tries such ports again (Pad Test's
  mode keys).
- `src/class/hid/hid_host.c` and `hid_host.h`: an interface that isn't a
  boot keyboard's or mouse's (a game pad's) gets SET_IDLE with 32 ms
  (`CFG_TUH_HID_IDLE_NONBOOT`, 8), not 0. A pad that honours it sends its
  report every 32 ms at rest as well, so a press or a release lost on the
  way is made good by the next report. A pad that doesn't stalls it, as it
  did for 0. Keyboards and mice keep 0.
- `src/class/msc/msc_host.c` and `msc_host.h` (PICO_UF2's drives): a drive
  is set up only if `tuh_msc_claim_cb()` says so (weak, true by default;
  `../cvusb_pico.c` takes only Raspberry Pi's bootloaders), and TEST UNIT
  READY is tried at most `CFG_TUH_MSC_TUR_TRIES` (20) times while a drive
  is set up, then the drive is left unmounted and the enumeration goes on
  (upstream's "TODO limit number of retries"). Online Updater 0.2.0 found
  neither the Wi-Fi adapter nor a Pico's bootloader through an Anker hub
  with an SD slot (a card reader behind its hub): the reader answered "not
  ready" to every TEST UNIT READY, which TinyUSB sends to LUN 0 only (a
  card in the slot didn't help), REQUEST SENSE succeeded, and TinyUSB asked
  again for ever. usbh enumerates one device at a time and holds every
  other attach till the one being set up ends, so nothing after the reader
  was ever set up. `../test/msc_test.c` has it.
- `src/portable/raspberrypi/rp2040/hcd_rp2040.c`: `CFG_TUH_RP2_IRQ_HOOK`,
  if the configuration defines it, sees each interrupt's status before it is
  handled (Pad Test counts the errors with it). Nothing otherwise.

## Our own patch: the CDC host's reads

`src/class/cdc/cdc_host.c` opens the port with reads of one packet (64
bytes), whatever `CFG_TUH_CDC_RX_EPSIZE` says. `cvusb.c` runs the host's task
once a millisecond, so the Parrot Wi-Fi adapter was read at 64,000 bytes a
second at most (63 KB/s measured with Live TV, 2026-12-27; a Mac reads the
same adapter at 356 KB/s). The read side is opened with
`CFG_TUH_CDC_RX_EPSIZE` (512) instead. A short packet still ends a read.
