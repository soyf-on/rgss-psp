#!/bin/sh
# Builds mruby (first time / when its config changes), then the engine.
# Usage: ./build.sh [psp|desktop|all]   (default: all)
#   psp     -> build/psp/EBOOT.PBP
#   desktop -> build/desktop/rgss_psp
set -e
export PSPDEV="${PSPDEV:-$HOME/pspdev}"
export PATH="$PSPDEV/bin:$PATH"
cd "$(dirname "$0")"
target="${1:-all}"

# Our fixes to mruby (patches/*.patch), applied once to the submodule.
for p in patches/*.patch; do
  if git -C vendor/mruby apply --check "../../$p" 2>/dev/null; then
    echo "== applying $p"
    git -C vendor/mruby apply "../../$p"
    rm -f build/mruby/.built
  fi
done

stamp=build/mruby/.built
if [ ! -f "$stamp" ] || [ build_config/psp.rb -nt "$stamp" ]; then
  echo "== building mruby"
  mkdir -p build
  (cd vendor/mruby && MRUBY_CONFIG=../../build_config/psp.rb MRUBY_BUILD_DIR=../../build/mruby \
     rake -j"$(nproc)" > ../../build/mruby-build.log 2>&1) || { tail -30 build/mruby-build.log; exit 1; }
  touch "$stamp"
fi

if [ "$target" = psp ] || [ "$target" = all ]; then
  echo "== psp"
  psp-cmake -S . -B build/psp -DCMAKE_BUILD_TYPE=Release >/dev/null
  cmake --build build/psp -j"$(nproc)"
  ls -l build/psp/EBOOT.PBP
fi

if [ "$target" = desktop ] || [ "$target" = all ]; then
  echo "== desktop"
  cmake -S . -B build/desktop -DCMAKE_BUILD_TYPE=Release >/dev/null
  cmake --build build/desktop -j"$(nproc)"
  ls -l build/desktop/rgss_psp
fi
