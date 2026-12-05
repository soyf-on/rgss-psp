#!/bin/sh
# Profile-guided PSP build (dev helper; ~25 min). The PSP's 16 KB instruction
# cache is much smaller than mruby's interpreter loop, so laying the hot code
# out from a real profile makes the game 12-17% faster on hardware.
#   1. builds an instrumented EBOOT (build/psp-pgogen)
#   2. runs it in PPSSPP through the 12-map benchmark (tools/pgo_dev.rb, in
#      local/hwtest: a game folder with rgss_input.txt autoplay)
#   3. rebuilds with the profile -> build/psp-pgogen/EBOOT.PBP ("RGSS PSP")
# Re-run after engine changes: functions that changed lose their profile.
set -e
cd "$(dirname "$0")/.."
P=$HOME/.var/app/org.ppsspp.PPSSPP/config/ppsspp/PGO
rm -rf build/mruby-pgogen/psp build/psp-pgogen
EXTRA_CFLAGS="-fprofile-generate=ms0:/PGO -fprofile-update=single -DRGSS_PGO_GEN" \
  EXTRA_LDFLAGS="-fprofile-generate=ms0:/PGO" tools/build_variant.sh 4096 pgogen
# gcov can't create directories through the PSP's file API: make them first
rm -rf "$P" && mkdir -p "$P"
/usr/bin/find "$PWD/build/mruby-pgogen/psp" -name '*.o' -printf '%h\n' | sort -u | while read d; do mkdir -p "$P$d"; done
cp build/psp-pgogen/EBOOT.PBP local/hwtest/
cp tools/pgo_dev.rb local/hwtest/rgss_dev.rb
rm -f local/hwtest/rgss_log.txt local/hwtest/rgss_profile.txt
PSP_MEMLIMIT_KB=14336 timeout 1300 tools/ppsspp_shot.sh local/hwtest 1200 99999 >/dev/null 2>&1 || true
grep -q 'profile written' local/hwtest/rgss_log.txt || { echo "profiling run failed"; exit 1; }
rm -rf local/pgo-profile && cp -r "$P" local/pgo-profile
rm -rf build/mruby-pgogen/psp
TITLE="RGSS PSP" EXTRA_CFLAGS="-fprofile-use=$PWD/local/pgo-profile -fno-reorder-blocks-and-partition -Wno-missing-profile -Wno-coverage-mismatch" \
  EXTRA_LDFLAGS="" tools/build_variant.sh 4096 pgogen
