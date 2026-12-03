cmake_minimum_required(VERSION 3.16)
project(rgss_psp C)

set(CMAKE_C_STANDARD 11)

# mruby is built separately by build.sh (rake) into build/mruby.
set(MRUBY_BUILD ${CMAKE_SOURCE_DIR}/build/mruby)
set(MRBC ${MRUBY_BUILD}/host/bin/mrbc)

# Precompile the Ruby side to bytecode embedded as a C array, so the PSP
# doesn't spend RAM and time parsing it at startup.
add_custom_command(
  OUTPUT ${CMAKE_BINARY_DIR}/main_rb.c
  COMMAND ${MRBC} -Bmain_rb -o ${CMAKE_BINARY_DIR}/main_rb.c ${CMAKE_SOURCE_DIR}/ruby/main.rb
  DEPENDS ${CMAKE_SOURCE_DIR}/ruby/main.rb ${MRBC}
)

add_executable(rgss_psp
  src/main.c
  src/compat.c
  ${CMAKE_BINARY_DIR}/main_rb.c
)

target_compile_options(rgss_psp PRIVATE -Wall -O2 -G0)
target_compile_definitions(rgss_psp PRIVATE HAVE_MRUBY_REGEXP_GEM MRB_USE_SET)
target_include_directories(rgss_psp PRIVATE ${MRUBY_BUILD}/psp/include)
target_link_libraries(rgss_psp PRIVATE
  ${MRUBY_BUILD}/psp/lib/libmruby.a m
  pspgu pspge pspdisplay pspctrl
)

create_pbp_file(
  TARGET rgss_psp
  TITLE "RGSS PSP"
  BUILD_PRX
)
