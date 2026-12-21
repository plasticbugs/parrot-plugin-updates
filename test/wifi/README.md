# test/wifi: the Parrot Wi-Fi adapter on this computer

A plugin with `NET` (docs/features.md) talks to a Parrot Wi-Fi adapter: a
Raspberry Pi Pico 2 W running `PARROTWIFI.UF2`, plugged into the cart's
powered hub. `model/` is that adapter's own code (its `core/`, the same C
the Pico runs) with a stand-in for the Pico's Wi-Fi, from the parrot-wifi
repository (branch v020, commit ea65737: Parrot Wi-Fi 0.2.1, protocol 2,
setup and FujiNet in one firmware; MIT, `model/LICENSE`). The Wi-Fi networks are
pretend ones. The fetches are real, from this computer.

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
| `--map FROM=TO` | fetch URLs that start with FROM from TO, for a local copy of a site: `--map https://example.com/=http://127.0.0.1:8000/` |
| `--allow HOST` | a host it may connect to. Only 127.0.0.1 and localhost may without it, so a test can't reach the internet by mistake |
| `--ca FILE` | another root certificate (PEM) |
| `--cut-after N` | pull the cable once N body bytes have gone to the cart |
| `--rate BPS` | at most this many bytes a second, a slow network |
| `--log FILE` | a line for each frame, connection, redirect and result |
| `--setup-port N` | setup mode's page (the phone's side) on http://127.0.0.1:N/ while setup runs. The first visit counts as a phone joining |
| `--no-radio` | a Pico 2 with no Wi-Fi chip: HELLO says so, and SETUP, SCAN and JOIN fail |
| `--fw-version X` | the version HELLO gives, for an "older" or "newer" adapter |
| `--protocol1` | answer as Parrot Wi-Fi 0.1.0 did: protocol 1, no features, no setup or BOOTSEL |
| `--bootsel-log FILE` | BOOTSEL adds a line here, and the model hangs up (the adapter left for its bootloader) |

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
