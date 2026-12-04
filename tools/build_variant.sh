#!/bin/sh
# Dev helper: a PSP build with a different mruby method/IV cache size, for
# comparing on real hardware (the emulator doesn't model the CPU caches).
# Usage: tools/build_variant.sh SIZE   -> build/psp-SIZE/EBOOT.PBP ("RGSS test SIZE")
set -e
export PSPDEV="${PSPDEV:-$HOME/pspdev}"
export PATH="$PSPDEV/bin:$PATH"
cd "$(dirname "$0")/.."
n="$1"
(cd vendor/mruby && RGSS_CACHE=$n MRUBY_CONFIG=../../build_config/psp.rb MRUBY_BUILD_DIR=../../build/mruby-$n \
   rake -j"$(nproc)" > ../../build/mruby-$n.log 2>&1) || { tail -20 build/mruby-$n.log; exit 1; }
psp-cmake -S . -B build/psp-$n -DCMAKE_BUILD_TYPE=Release -DRGSS_CACHE=$n "-DRGSS_TITLE=RGSS test $n" \
  -DMRUBY_BUILD="$PWD/build/mruby-$n" >/dev/null
cmake --build build/psp-$n -j"$(nproc)" 2>&1 | grep -E 'error|warning' || true
ls -l build/psp-$n/EBOOT.PBP
