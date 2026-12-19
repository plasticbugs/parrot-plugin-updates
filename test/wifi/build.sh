#!/bin/sh
# test/wifi/build.sh [OUT] -- builds the Parrot Wi-Fi adapter's model for
# this computer (default OUT: $TMPDIR/parrotcart-wifi/parrotwifi-model).
# README.md says what it is. https needs mbedTLS 3 (brew install mbedtls@3,
# or MBEDTLS_DIR); without it the model still builds and fetches http.
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-${TMPDIR:-/tmp}/parrotcart-wifi/parrotwifi-model}
mkdir -p "$(dirname "$out")"
sh "$here/model/host/build.sh" "$out" >/dev/null
echo "$out"
