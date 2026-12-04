#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Builds the vendored DjVuLibre decoder (third_party/djvulibre) into
# third_party/djvulibre/build/3ds/libdjvu.a for devkitARM.
#
# libdjvu throws C++ exceptions internally (GException) and has no setjmp
# emulation any more, so these objects (and only these) are compiled with
# -fexceptions. ddjvuapi.cpp catches everything at the C API boundary; the
# application keeps -fno-exceptions -fno-rtti.

set -eu

ROOT="$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)"
SRC_DIR="$ROOT/third_party/djvulibre"
OUT_DIR="$SRC_DIR/build/3ds"
: "${DEVKITARM:=/opt/devkitpro/devkitARM}"
: "${DEVKITPRO:=/opt/devkitpro}"

CXX_BIN="$DEVKITARM/bin/arm-none-eabi-g++"
AR_BIN="$DEVKITARM/bin/arm-none-eabi-ar"
RANLIB_BIN="$DEVKITARM/bin/arm-none-eabi-ranlib"

mkdir -p "$OUT_DIR/obj"

CXXFLAGS="-DHAVE_CONFIG_H -I$SRC_DIR -I$SRC_DIR/libdjvu -I$SRC_DIR/shim \
  -D__3DS__ -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft \
  -mword-relocations -O2 -ffunction-sections -fdata-sections \
  -std=gnu++11 -fexceptions -fno-rtti -w \
  -I$DEVKITPRO/libctru/include"

changed=0
for src in "$SRC_DIR"/libdjvu/*.cpp "$SRC_DIR"/shim/*.cpp; do
  base="$(basename "$src" .cpp)"
  obj="$OUT_DIR/obj/$base.o"
  if [ ! -f "$obj" ] || [ "$src" -nt "$obj" ] || \
     [ "$SRC_DIR/config.h" -nt "$obj" ] || [ "$0" -nt "$obj" ]; then
    # shellcheck disable=SC2086
    "$CXX_BIN" $CXXFLAGS -c "$src" -o "$obj"
    changed=1
  fi
done

if [ "$changed" = 1 ] || [ ! -f "$OUT_DIR/libdjvu.a" ]; then
  rm -f "$OUT_DIR/libdjvu.a"
  "$AR_BIN" rcs "$OUT_DIR/libdjvu.a" "$OUT_DIR"/obj/*.o
  "$RANLIB_BIN" "$OUT_DIR/libdjvu.a"
fi

test -f "$OUT_DIR/libdjvu.a"
