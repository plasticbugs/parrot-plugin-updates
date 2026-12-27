# test/wifi: the Parrot Wi-Fi adapter on this computer

A plugin with `NET` (docs/features.md) talks to a Parrot Wi-Fi adapter: a
Raspberry Pi Pico 2 W running `PARROTWIFI.UF2`, plugged into the cart's
powered hub. `model/` is that adapter's own code (its `core/`, the same C
the Pico runs) with a stand-in for the Pico's Wi-Fi, from the parrot-wifi
repository (branch print, commit 9e75ff1: Parrot Wi-Fi 0.5.0, protocol 2,
with setup, FujiNet, TNFS folders, JSON, the Wi-Fi details, power save,
the page for Transmit Files and printing, whose source is in `model/page/`. MIT,
`model/LICENSE`). The Wi-Fi networks are pretend ones. The fetches are
real, from this computer.

```sh
test/wifi/build.sh                       # prints where it built it
$TMPDIR/parrotcart-wifi/parrotwifi-model --socket net.sock --log net.log &
PC_NET=net.sock test/run.sh ...          # the console's model plugs it in
```

The console's model (`test/host/host.c`) and the simulator connect to the
Unix socket in `PC_NET`, and the plugin's `cvnet.c` talks to the model as
it would to the adapter on the cart's USB port. Each connection is a
freshly plugged-in adapter. In a run's script, `net=off` pulls it out and
`net=on` plugs it in again. A socket's path must be short (about 100
characters at most), so run in the folder that has it, as above.

The model's options (`parrotwifi-model --help`):

| Option | What it does |
|---|---|
| `--network SSID:PASSWORD[:RSSI]` | a pretend network, as many as you like. Without one: ParrotNet (password parrot123), "Cafe Free" (open) and Neighbour |
| `--join-ms N` | how long a join takes, in this computer's time (1500 by default). The console's model runs faster than real time, so give it 30 or so |
| `--creds FILE` | where the saved network is kept between runs (in memory without it) |
| `--online SSID` | start with SSID (one of the networks) saved, and join it at once: the adapter is online a moment after each plug-in, with no JOIN |
| `--map FROM=TO` | fetch URLs that start with FROM from TO, for a local copy of a site: `--map https://example.com/=http://127.0.0.1:8000/` |
| `--allow HOST` | a host it may connect to. Only 127.0.0.1 and localhost may without it, so a test can't reach the internet by mistake |
| `--ca FILE` | another root certificate (PEM) |
| `--cut-after N` | pull the cable once N body bytes have gone to the cart |
| `--rate BPS` | at most this many bytes a second, a slow network: HTTP, FujiNet's TCP and UDP, and TNFS |
| `--latency-ms N` | each UDP datagram coming in waits N ms more (FujiNet's UDP units and TNFS) |
| `--loss-pct N` | each UDP datagram, in or out, is lost N times in 100 (the same ones every run) |
| `--power-save-ms N` | while the radio's power save is on (the default), each UDP datagram coming in waits up to N ms more, as a Pico's radio dozing between beacons does. `cvnet_power_save(false)` ends the wait |
| `--send-port N` | the page for Transmit Files on 127.0.0.1:N, while the plugin has it on |
| `--send-rate BPS`, `--send-latency-ms N`, `--send-drop N` | a slow phone, or one whose connection breaks after every N bytes |
| `--send-shown HOST` | the address the TV shows for the page, for pictures. The page still listens on 127.0.0.1 only |
| `--mdns-port N` | the printers: mDNS goes to `ippserv.py` at 127.0.0.1:N and nowhere else, so no printer on your network is asked |
| `--log FILE` | a line for each frame, connection, redirect and result |
| `--setup-port N` | setup mode's page (the phone's side) on http://127.0.0.1:N/ while setup runs. The first visit counts as a phone joining |
| `--no-radio` | a Pico 2 with no Wi-Fi chip: HELLO says so, and SETUP, SCAN and JOIN fail |
| `--fw-version X` | the version HELLO gives, for an "older" or "newer" adapter |
| `--protocol1` | answer as Parrot Wi-Fi 0.1.0 did: protocol 1, no features, no setup or BOOTSEL |
| `--act-as V` | answer as Parrot Wi-Fi V did, 0.1.0, 0.2.0 (setup only, no FujiNet or TNFS), 0.2.1 (no TNFS folders, Wi-Fi details or power save) or 0.2.2: its features, and its version unless `--fw-version` gives one |
| `--bootsel-log FILE` | BOOTSEL adds a line here, and the model hangs up (the adapter left for its bootloader) |

FujiNet's network device (FUJI, `cvnet_fuji()`) and TNFS (`tnfs://` URLs,
`cvnet_stat()`, `cvnet_dir_open()`) are the adapter's own code too. They
reach 127.0.0.1 and localhost only, unless `--allow` names another host
(`--map` is for HTTP fetches only). `cvnet_wifi_info()` gets pretend
details (gateway and DNS 192.168.4.1, MAC 02:50:57:00:00:01) and
`cvnet_power_save()` writes a line to the log.

`ippserv.py --mdns N --ipp PORT` is a strict pretend AirPrint printer for a
test: it answers mDNS on 127.0.0.1:N, checks each IPP request and the page,
and writes the page as a picture and what was wrong to `errors.txt`. Its
options make it busy, out of paper, silent or hang up.

`tnfsserv.py DIR PORTFILE` is a TNFS server for a test: it serves DIR,
read-only, files and folders, on a free UDP port on 127.0.0.1, which it
writes to PORTFILE. `--log FILE` writes a line for each request it gets,
`--plain` makes it an older server without the extended folder listing
(OPENDIRX), and `--silent` one that doesn't answer it. `test/run.sh`'s
`fujinet` run uses it, with `tnfs://127.0.0.1:PORT/...` URLs
(`test/fujinet/main.c`).

`https` needs mbedTLS 3: `brew install mbedtls@3` on a Mac (or set
`MBEDTLS_DIR`). Without it `build.sh` says so and builds anyway, and
`--map` to a local `http://` server still works, as `test/run.sh`'s `net`
run does. The certificate checks are the adapter's, with its roots
(`model/core/pw_certs.c`).

## Setting up a Pico, and updates (PICO_UF2)

A plugin with `PICO_UF2` (Online Updater) writes `PARROTWIFI.UF2` to a Pico
2 in its USB bootloader. The console's model has drives for it
(`test/host/host.c`, "PICO_UF2"): `PC_PICO=boot` plugs in a new Pico 2,
`PC_STICK=1` a USB stick that nothing may write to. When the bootloader
has the whole UF2 it "restarts", and the adapter comes in its place:
`PC_NET_AFTER=PATH`'s model if it is set (the new firmware), else
`PC_NET`'s. A plugin's BOOTSEL request makes the model hang up, and the
console's model plugs in the bootloader then. So a run that sets up a new
Pico has no `PC_NET` and a `PC_NET_AFTER`; one that updates an adapter has
an old one at `PC_NET` (`--protocol1 --fw-version 0.1.0`, or
`--fw-version 0.2.0`) and the new one at `PC_NET_AFTER`.

When the adapter changes, copy its `core/`, `host/model.c` and
`host/build.sh` from the parrot-wifi repository again, and change the
commit above.
