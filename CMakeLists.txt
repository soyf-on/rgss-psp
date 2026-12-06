cmake_minimum_required(VERSION 3.16)
set(RGSS_CACHE 4096 CACHE STRING "mruby method/IV cache size (must match build_config/psp.rb RGSS_CACHE)")
set(RGSS_TITLE "RGSS PSP" CACHE STRING "PSP menu title")
set(RGSS_EXTRA_CFLAGS "" CACHE STRING "extra compiler flags (experiments, see tools/build_variant.sh)")
set(RGSS_EXTRA_LDFLAGS "" CACHE STRING "extra linker flags")
project(rgss_psp C)

set(CMAKE_C_STANDARD 11)

# mruby is built separately by build.sh (rake) into build/mruby.
set(MRUBY_BUILD ${CMAKE_SOURCE_DIR}/build/mruby CACHE PATH "mruby build directory (build.sh)")
set(MRBC ${MRUBY_BUILD}/host/bin/mrbc)

# Precompile the Ruby side to bytecode embedded as C arrays, so the PSP
# doesn't spend RAM and time parsing it at startup.
#   setup_rb: support code, run first, in this order
#   main_rb:  what runs after it (for now the engine test scene)
set(RUBY_SETUP
  ${CMAKE_SOURCE_DIR}/ruby/kernel.rb
  ${CMAKE_SOURCE_DIR}/ruby/compat.rb
  ${CMAKE_SOURCE_DIR}/ruby/font.rb
  ${CMAKE_SOURCE_DIR}/ruby/file.rb
  ${CMAKE_SOURCE_DIR}/ruby/rpg.rb
  ${CMAKE_SOURCE_DIR}/ruby/memory.rb
  ${CMAKE_SOURCE_DIR}/ruby/psp_layout.rb
  ${CMAKE_SOURCE_DIR}/ruby/speedups.rb
  ${CMAKE_SOURCE_DIR}/ruby/boot.rb
)
add_custom_command(
  OUTPUT ${CMAKE_BINARY_DIR}/setup_rb.c
  COMMAND ${MRBC} -Bsetup_rb -o ${CMAKE_BINARY_DIR}/setup_rb.c ${RUBY_SETUP}
  DEPENDS ${RUBY_SETUP} ${MRBC}
)
add_custom_command(
  OUTPUT ${CMAKE_BINARY_DIR}/main_rb.c
  COMMAND ${MRBC} -Bmain_rb -o ${CMAKE_BINARY_DIR}/main_rb.c ${CMAKE_SOURCE_DIR}/ruby/main.rb
  DEPENDS ${CMAKE_SOURCE_DIR}/ruby/main.rb ${MRBC}
)

set(CORE_SOURCES
  src/main.c
  src/profiler.c
  src/rgss/rgss.c
  src/rgss/types.c
  src/rgss/table.c
  src/rgss/marshal.c
  src/rgss/fs.c
  src/rgss/script.c
  src/rgss/speedups.c
  src/rgss/audio.c
  src/audio_mix.c
  src/rgss/memory.c
  src/rgss/bitmap.c
  src/rgss/text.c
  src/rgss/drawable.c
  src/rgss/viewport.c
  src/rgss/sprite.c
  src/rgss/window.c
  src/rgss/plane.c
  src/rgss/tilemap.c
  src/rgss/graphics.c
  src/rgss/input.c
  ${CMAKE_BINARY_DIR}/setup_rb.c
  ${CMAKE_BINARY_DIR}/main_rb.c
)

if(PSP)
  set(MRUBY_TARGET psp)
  add_executable(rgss_psp ${CORE_SOURCES} src/platform_psp.c src/audio_psp.c src/compat.c)
  target_compile_options(rgss_psp PRIVATE -G0)
  target_include_directories(rgss_psp PRIVATE ${PSPDEV}/psp/include/freetype2)
  target_link_libraries(rgss_psp PRIVATE freetype png z bz2 pspgu pspge pspdisplay pspctrl psppower
    pspmp3 pspaudio psputility)
  # MEMSIZE 1: use all RAM the model has (52 MB for homebrew on PSP-2000/3000
  # instead of 24 MB); games need it.
  # Optional XMB art (the game's icon/background in the PSP menu): your own
  # local/xmb/ICON0.PNG (144x82) and PIC1.PNG (480x272), never committed.
  set(XMB_ART "")
  if(EXISTS "${CMAKE_SOURCE_DIR}/local/xmb/ICON0.PNG")
    list(APPEND XMB_ART ICON_PATH "${CMAKE_SOURCE_DIR}/local/xmb/ICON0.PNG")
  endif()
  if(EXISTS "${CMAKE_SOURCE_DIR}/local/xmb/PIC1.PNG")
    list(APPEND XMB_ART BACKGROUND_PATH "${CMAKE_SOURCE_DIR}/local/xmb/PIC1.PNG")
  endif()
  create_pbp_file(
    TARGET rgss_psp
    TITLE "${RGSS_TITLE}"
    ${XMB_ART}
    BUILD_PRX
    MEMSIZE 1
  )
else()
  set(MRUBY_TARGET desktop)
  find_package(SDL2 REQUIRED)
  find_package(Freetype REQUIRED)
  find_package(ZLIB REQUIRED)
  find_package(PNG REQUIRED)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(MPG123 REQUIRED IMPORTED_TARGET libmpg123)
  add_executable(rgss_psp ${CORE_SOURCES} src/platform_sdl.c src/audio_sdl.c)
  target_link_libraries(rgss_psp PRIVATE SDL2::SDL2 Freetype::Freetype ZLIB::ZLIB PNG::PNG PkgConfig::MPG123)
endif()

target_compile_options(rgss_psp PRIVATE -Wall -O2)
# Must match ENGINE_DEFINES in build_config/psp.rb where they affect headers.
target_compile_definitions(rgss_psp PRIVATE HAVE_MRUBY_REGEXP_GEM MRB_USE_SET MRB_UTF8_STRING MRB_USE_FLOAT32
  MRB_METHOD_CACHE_SIZE=${RGSS_CACHE} MRB_IV_CACHE_SIZE=${RGSS_CACHE})
target_include_directories(rgss_psp PRIVATE ${MRUBY_BUILD}/${MRUBY_TARGET}/include)
target_link_libraries(rgss_psp PRIVATE ${MRUBY_BUILD}/${MRUBY_TARGET}/lib/libmruby.a m)
separate_arguments(RGSS_EXTRA_CFLAGS_LIST UNIX_COMMAND "${RGSS_EXTRA_CFLAGS}")
separate_arguments(RGSS_EXTRA_LDFLAGS_LIST UNIX_COMMAND "${RGSS_EXTRA_LDFLAGS}")
target_compile_options(rgss_psp PRIVATE ${RGSS_EXTRA_CFLAGS_LIST})
target_link_options(rgss_psp PRIVATE ${RGSS_EXTRA_LDFLAGS_LIST})

# Test assets go next to the executable / EBOOT (the game folder). Runs on
# every build so changed assets are picked up even without a relink.
add_custom_target(testgame ALL
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/testgame $<TARGET_FILE_DIR:rgss_psp>
)
