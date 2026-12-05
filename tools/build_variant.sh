#!/bin/sh
# Dev helper: a PSP build with a different mruby method/IV cache size and/or
# extra compiler flags, for comparing on real hardware (the emulator doesn't
# model the CPU caches).
# Usage: tools/build_variant.sh SIZE [NAME]   -> build/psp-NAME/EBOOT.PBP ("RGSS test NAME")
#   EXTRA_CFLAGS="-Os" tools/build_variant.sh 4096 os
#   NAME defaults to SIZE.
set -e
export PSPDEV="${PSPDEV:-$HOME/pspdev}"
export PATH="$PSPDEV/bin:$PATH"
cd "$(dirname "$0")/.."
n="$1"
name="${2:-$1}"
(cd vendor/mruby && RGSS_CACHE=$n RGSS_EXTRA_CFLAGS="$EXTRA_CFLAGS" MRUBY_CONFIG=../../build_config/psp.rb \
   MRUBY_BUILD_DIR=../../build/mruby-$name rake -j"$(nproc)" > ../../build/mruby-$name.log 2>&1) || { tail -20 build/mruby-$name.log; exit 1; }
psp-cmake -S . -B build/psp-$name -DCMAKE_BUILD_TYPE=Release -DRGSS_CACHE=$n "-DRGSS_TITLE=${TITLE:-RGSS test $name}" \
  -DMRUBY_BUILD="$PWD/build/mruby-$name" "-DRGSS_EXTRA_CFLAGS=$EXTRA_CFLAGS" "-DRGSS_EXTRA_LDFLAGS=$EXTRA_LDFLAGS" >/dev/null
cmake --build build/psp-$name -j"$(nproc)" 2>&1 | grep -E 'error|warning' || true
ls -l build/psp-$name/EBOOT.PBP
