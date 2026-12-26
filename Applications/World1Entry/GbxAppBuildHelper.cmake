# Standalone World1 .gbx ELF32 build helper for Gearbox6 OS (ESP32-S3 Xtensa LX7).
# Uses the non-overlapping World1 linker script:
#   IROM: 0x42400000 (entries 64..71), DROM: 0x3C480000 (entries 72..75),
#   PSRAM: 0x3C800000 (entries 128..255).

function(gbx_add_world1_app target_name)
  cmake_parse_arguments(ARG "" "ENTRY_SYMBOL" "SOURCES;LIBS" ${ARGN})
  if(NOT ARG_SOURCES)
    message(FATAL_ERROR "gbx_add_world1_app(${target_name}): SOURCES is required")
  endif()
  if(NOT ARG_ENTRY_SYMBOL)
    set(ARG_ENTRY_SYMBOL "gbx_app_main")
  endif()

  set(_ld_dir "${CMAKE_SOURCE_DIR}/Bootloader/ld")
  add_executable("${target_name}.gbx" ${ARG_SOURCES})
  target_compile_options("${target_name}.gbx" PRIVATE
    -std=c++20 -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections
    -Wall -Wextra -Werror -Wpedantic -Wshadow
  )
  if(ARG_LIBS)
    target_link_libraries("${target_name}.gbx" PRIVATE ${ARG_LIBS})
  endif()
  target_link_options("${target_name}.gbx" PRIVATE
    -nostdlib -nostartfiles -Wl,--gc-sections
    "-Wl,-e${ARG_ENTRY_SYMBOL}"
    "-L${_ld_dir}" "-T${_ld_dir}/esp32s3_world1_gbx.ld"
    "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/${target_name}.gbx.map"
  )
endfunction()
