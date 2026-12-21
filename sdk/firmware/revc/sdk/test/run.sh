#!/bin/sh
# test/run.sh -- the SDK's checks that run on the Mac:
#   1. cvusb_test: the USB readers (keyboards, mice, pads, MIDI both ways,
#      a MIDI device's descriptors) and cvinput.h's player 1
#   2. test_cvreadme.py: the README converter, rule by rule
#   3. the pad table: mkpadtable.py's binary of padtable.txt read back to
#      lines and made again, the same bytes; cvpadtab_test: the reader
#      (cvpadtab.c) given tables it mustn't believe, entries it must skip,
#      ops it may pass over, and 10,000 tables with bytes changed at random
#      (../padtest/test/run.sh checks the Switch 2 Pro entry against sw2pro.c)
#   4. cvmidiq_test: MIDI on time (cvmidiq.h), the queue and its clock, and a
#      minute of music from a loop with busy stretches
#   5. cvnet_test: cvnet.c (NET) against a fake Parrot Wi-Fi adapter: finding
#      it, scans, joins, fetches in pieces with the window kept, fetches cut,
#      stopped or too big, a replug, garbage between frames (the card's side
#      is tried in the kit's models, with the adapter's own model), and the
#      protocol 2 parts: features, setup's start, events and stop, BOOTSEL
#   5. cvpico_test: cvpico.c (PICO_UF2) against fake drives: a Pico 2's
#      bootloader written whole, a stick never touched, an RP2040 and a
#      drive whose INFO_UF2.TXT isn't an RP2350's left alone, the cable
#      pulled halfway, the last block held back, a block that isn't UF2
#   6. msc_test: TinyUSB's mass storage host (sdk/tinyusb) and cvusb_pico.c
#      against model drives, with usbh's one-at-a-time enumeration: a hub's
#      card reader never ready on LUN 0 left alone, so the Pico and the
#      adapter after it are enumerated (its set-up never ended before, and
#      held up every device after it), a USB stick left alone, Raspberry
#      Pi's bootloaders set up, a drive never ready given up on, the
#      diagnostic list of devices
# The parts that need the cart (the rest of TinyUSB, the timer, the port's choice) are
# tried on the console with ../../featuretest. Output in $TMPDIR/sdk-test.
set -e
here=$(cd "$(dirname "$0")/.." && pwd)
out=${TMPDIR:-/tmp}/sdk-test
mkdir -p "$out"
cd "$here"
cc -O2 -std=c11 -Wall -Wextra -Wno-missing-field-initializers -fsanitize=address,undefined -I. -DCVUSB_PADS=1 \
    test/cvusb_test.c cvusb_keys.c cvusb_midi.c hidpad.c swpro.c -o "$out/cvusb_test"
"$out/cvusb_test"
python3 -I test/test_cvreadme.py
python3 -I mkpadtable.py padtable.txt --bin "$out/padtable.bin"
python3 -I mkpadtable.py --dump "$out/padtable.bin" > "$out/padtable-dump.txt"
python3 -I mkpadtable.py "$out/padtable-dump.txt" --bin "$out/padtable-again.bin"
cmp "$out/padtable.bin" "$out/padtable-again.bin"
cc -O1 -std=c11 -Wall -Wextra -Wno-missing-field-initializers -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I. test/cvpadtab_test.c cvpadtab.c -o "$out/cvpadtab_test"
"$out/cvpadtab_test" "$out/padtable.bin"
cc -O1 -g -std=c11 -Wall -Wextra -Wno-missing-field-initializers -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I. test/cvmidiq_test.c cvmidiq.c -o "$out/cvmidiq_test"
"$out/cvmidiq_test"
cc -O1 -std=c11 -Wall -Wextra -Wno-missing-field-initializers -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I. -Itest/stub test/cvnet_test.c cvnet.c -o "$out/cvnet_test"
"$out/cvnet_test"
cc -O1 -std=c11 -Wall -Wextra -Wno-missing-field-initializers -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I. -Itest/stub test/cvpico_test.c cvpico.c -o "$out/cvpico_test"
"$out/cvpico_test"
cc -O1 -std=c11 -Wall -Wextra -Wno-missing-field-initializers -fsanitize=address,undefined -fno-sanitize-recover=all \
    -DCVUSB_PICO_UF2=1 -Itest/mscstub -Itinyusb/src -I. -Itest/stub test/msc_test.c tinyusb/src/class/msc/msc_host.c \
    cvusb_pico.c -o "$out/msc_test"
"$out/msc_test"
echo "sdk: all checks passed"
