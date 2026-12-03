#!/bin/sh
# Builds mruby (first time / when its config changes) and then EBOOT.PBP into build/.
# Usage: ./build.sh
set -e
export PSPDEV="${PSPDEV:-$HOME/pspdev}"
export PATH="$PSPDEV/bin:$PATH"
cd "$(dirname "$0")"

if [ ! -f build/mruby/psp/lib/libmruby.a ] || [ build_config/psp.rb -nt build/mruby/psp/lib/libmruby.a ]; then
  echo "== building mruby"
  mkdir -p build
  (cd vendor/mruby && MRUBY_CONFIG=../../build_config/psp.rb MRUBY_BUILD_DIR=../../build/mruby \
     rake -j"$(nproc)" > ../../build/mruby-build.log 2>&1) || { tail -30 build/mruby-build.log; exit 1; }
fi

psp-cmake -S . -B build/psp -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build build/psp -j"$(nproc)"
ls -l build/psp/EBOOT.PBP
