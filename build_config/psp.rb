# mruby build config. Three builds:
#   host    - gives us `mrbc` to precompile Ruby on the PC (32-bit ints)
#   desktop - libmruby for the SDL2 desktop build (same gems as the PSP)
#   psp     - libmruby cross-compiled for the PSP
# The PSP part is based on vendor/mruby/build_config/playstationportable.rb.

# Keep desktop and PSP identical so code that works on PC works on the PSP.
ENGINE_GEMS = %w[
  mruby-metaprog mruby-pack mruby-sprintf mruby-math mruby-time mruby-struct
  mruby-compar-ext mruby-enum-ext mruby-string-ext mruby-numeric-ext
  mruby-array-ext mruby-hash-ext mruby-range-ext mruby-proc-ext
  mruby-symbol-ext mruby-random mruby-object-ext mruby-objectspace
  mruby-fiber mruby-enumerator mruby-enum-lazy mruby-toplevel-ext
  mruby-kernel-ext mruby-class-ext mruby-compiler mruby-binding mruby-catch
  mruby-enum-chain mruby-error mruby-exit mruby-proc-binding
  mruby-regexp mruby-eval mruby-method mruby-set mruby-bigint
]

# mrbc uses 32-bit integers like the PSP, so integer constants that don't fit
# are written as bigints, which every build (PSP and desktop) can load.
MRuby::Build.new do |conf|
  toolchain :gcc
  conf.defines << "MRB_INT32"
  conf.gem core: "mruby-bin-mrbc"
  conf.gem core: "mruby-bigint"
end

# MRI-like behaviour for the game runtime: no array/string length or symbol
# count caps (real Ruby has none; a full game's scripts exceed mruby's 4096
# symbols on 32-bit) and UTF-8 aware strings (length, slicing, each_char count
# characters, not bytes; games process text character by character).
# Method/IV cache sizes: RGSS_CACHE (default 4096), for comparing on hardware.
CACHE = (ENV["RGSS_CACHE"] || "4096").to_i
# MRB_USE_FLOAT32: the PSP's FPU only does single precision (doubles are
# emulated in software, ~100 cycles an operation), and with word boxing
# floats then fit in a 4-byte value (no heap objects, half the memory traffic
# of NaN boxing). Positions etc. need far less precision than float's.
ENGINE_DEFINES = %W[MRB_USE_FLOAT32 MRB_ARY_LENGTH_MAX=0 MRB_STR_LENGTH_MAX=0 MRB_SYMBOL_MAX=0 MRB_UTF8_STRING MRB_METHOD_CACHE_SIZE=#{CACHE} MRB_IV_CACHE_SIZE=#{CACHE}]

MRuby::Build.new("desktop") do |conf|
  toolchain :gcc
  conf.defines.concat ENGINE_DEFINES
  conf.cc.flags << "-O2"
  conf.bins = []
  ENGINE_GEMS.each { |g| conf.gem core: g }
end

MRuby::CrossBuild.new("psp") do |conf|
  toolchain :gcc
  conf.defines.concat ENGINE_DEFINES
  # (word boxing, the 32-bit default: 4-byte values, floats inline with MRB_USE_FLOAT32)

  pspdev = ENV["PSPDEV"] || File.expand_path("~/pspdev")
  bin = "#{pspdev}/bin"

  conf.cc do |cc|
    cc.command = "#{bin}/psp-gcc"
    cc.flags << ["-O2", "-G0", "-D_PSP_FW_VERSION=600"]
    # extra flags for experiments (tools/build_variant.sh): -Os, profile-guided builds
    cc.flags << ENV["RGSS_EXTRA_CFLAGS"].split if ENV["RGSS_EXTRA_CFLAGS"]
    cc.include_paths << ["#{pspdev}/psp/include", "#{pspdev}/psp/sdk/include"]
    cc.compile_options = %(%{flags} -o "%{outfile}" -c "%{infile}")
  end

  conf.cxx do |cxx|
    cxx.command = "#{bin}/psp-g++"
    cxx.include_paths = conf.cc.include_paths.dup
    cxx.flags = conf.cc.flags.dup
    cxx.flags << %w[-fno-rtti -fno-exceptions]
    cxx.defines = conf.cc.defines.dup
    cxx.compile_options = conf.cc.compile_options.dup
  end

  conf.linker do |linker|
    linker.command = "#{bin}/psp-gcc"
    linker.flags << ["-Wl,-zmax-page-size=128"]
  end

  conf.bins = []
  conf.build_mrbtest_lib_only

  ENGINE_GEMS.each { |g| conf.gem core: g }
end
