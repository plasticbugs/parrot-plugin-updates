#!/bin/sh
# Builds the Mac model of the adapter: host/build.sh [OUT]
# (default OUT: host/parrotwifi-model). Works from any directory.
# TLS comes from mbedTLS: $MBEDTLS_DIR, else Homebrew's mbedtls@3, else a
# system one. Without mbedTLS it still builds, but https can't work.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
CORE="$HERE/../core"
OUT=${1:-"$HERE/parrotwifi-model"}

MB=${MBEDTLS_DIR:-/opt/homebrew/opt/mbedtls@3}
TLS_CFLAGS=""
TLS_LIBS=""
if [ -f "$MB/include/mbedtls/ssl.h" ] && [ -f "$MB/lib/libmbedtls.a" ]; then
    TLS_CFLAGS="-DPW_WITH_TLS=1 -I$MB/include"
    TLS_LIBS="$MB/lib/libmbedtls.a $MB/lib/libmbedx509.a $MB/lib/libmbedcrypto.a"
    for extra in libeverest.a libp256m.a; do
        [ -f "$MB/lib/$extra" ] && TLS_LIBS="$TLS_LIBS $MB/lib/$extra"
    done
elif [ -f /usr/include/mbedtls/ssl.h ]; then
    TLS_CFLAGS="-DPW_WITH_TLS=1"
    TLS_LIBS="-lmbedtls -lmbedx509 -lmbedcrypto"
else
    echo "host/build.sh: no mbedTLS found (set MBEDTLS_DIR): building without TLS, https won't work" >&2
fi

# shellcheck disable=SC2086
cc -std=c99 -O2 -Wall -Wextra -DPW_BUILD_TIME="$(date +%s)" $TLS_CFLAGS \
    -o "$OUT" "$HERE/model.c" "$CORE"/pw_*.c $TLS_LIBS
echo "built $OUT"
