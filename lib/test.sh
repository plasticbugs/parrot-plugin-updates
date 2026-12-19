#!/bin/sh
# lib/test.sh -- the smoke tests of lib/'s shared code, on this computer,
# with the address and undefined-behaviour checkers. Each core's proof
# against MAME is in its README; this checks the code still builds and
# behaves. CC=gcc lib/test.sh to try another compiler.
set -e
kit=$(cd "$(dirname "$0")/.." && pwd)
cc=${CC:-cc}
out=$(mktemp -d "${TMPDIR:-/tmp}/parrotcart-lib.XXXXXX")
trap 'rm -rf "$out"' EXIT
flags="-std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Wno-missing-field-initializers"
sdk=$kit/sdk/firmware/revc/sdk
for t in z80 z80-compact z80-compact2 z80-refresh z80-idle z80lite sched mcs48 mb88 namco er2055 sp0250 ay8910 ay8910-small m6809 m6800 m6502 pokey avgdvg discrete discrete-float wsg scalen resnet dial nescv nescv-fast arcade tms9918 ay2sn dips; do
    extra= src=$t
    case $t in
        z80-compact) src=z80 extra=-DZ80_COMPACT ;;
        z80-compact2) src=z80 extra=-DZ80_COMPACT=2 ;;
        z80-refresh) src=z80 extra=-DZ80_TEST_REFRESH ;;
        z80-idle) src=z80 extra=-DZ80_TEST_IDLE ;;
        scalen) extra="$kit/lib/scalen/scalen.c $kit/lib/scalen/scfit.c $sdk/cvscale.c" ;;
        resnet) extra="$kit/lib/resnet/resnet.c" ;;
        namco) extra="$kit/lib/namco/namco.c" ;;
        wsg) extra=-lm ;;
        pokey) extra=-lm ;;
        discrete) extra=-lm ;;
        discrete-float) src=discrete extra="-DDISCRETE_FLOAT -lm" ;;
        nescv) extra="$kit/lib/nescv/nescv.c" ;;
        nescv-fast) src=nescv extra="-DNESCV_FAST_KEYS $kit/lib/nescv/nescv.c" ;;
        ay8910) extra=-lm ;;
        ay8910-small) src=ay8910 extra="-DAY8910_SMALL_3D=1 -lm" ;;
        tms9918) extra="$kit/lib/tms9918/tms.c $kit/lib/tms9918/mirror.c" ;;
        ay2sn) extra="$kit/lib/ay2sn/ay2sn.c" ;;
        dips) extra="$kit/lib/dips/dips.c" ;;
        arcade) extra="$kit/lib/arcade/arclist.c $kit/lib/arcade/arcdac.c $kit/lib/arcade/arcscreen.c
            $kit/lib/arcade/arcroms.c $sdk/swzip.c $sdk/../sdplayer/fsro.c -lm" ;;
    esac
    # shellcheck disable=SC2086
    $cc $flags -I"$kit/lib" -I"$sdk" "$kit/lib/$src/test.c" $extra -o "$out/$t"
    "$out/$t"
done
# lib/arcade's ROM code without the card's, as a Mac model of a board builds it
# shellcheck disable=SC2086
$cc $flags -DARC_ROMS_NO_CARD -I"$kit/lib" -I"$sdk" -c "$kit/lib/arcade/arcroms.c" -o "$out/arcroms-nocard.o"
# lib/dips's card code builds (the plugins' tests write and read the file)
# shellcheck disable=SC2086
$cc $flags -I"$kit/lib" -I"$sdk" -c "$kit/lib/dips/dipscard.c" -o "$out/dipscard.o"
# shellcheck disable=SC2086
$cc $flags -DDIPS_NO_CREATE '-DCVPLUGIN_NEED0="/ARCADE/game.zip"' -I"$kit/lib" -I"$sdk" -c "$kit/lib/dips/dipscard.c" -o "$out/dipscard-nocreate.o"
# and its page on lib/arcade's screen
printf '#include "dips/dipsarc.h"\n' > "$out/dipsarc.c"
# shellcheck disable=SC2086
$cc $flags -I"$kit/lib" -I"$sdk" -I"$sdk/../midihello" -c "$out/dipsarc.c" -o "$out/dipsarc.o"
# tools/samplecmp.py, which lib/ay8910's README uses: on made-up sound
python3 -I "$kit/tools/samplecmp.py" --self-test
