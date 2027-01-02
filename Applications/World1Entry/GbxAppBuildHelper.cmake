# Standalone World1 .gbx ELF32 build helper for Gearbox6 OS (ESP32-S3 Xtensa LX7).
# Uses the non-overlapping World1 linker script:
#   IROM: 0x42400000 (entries 64..71), DROM: 0x3C480000 (entries 72..75),
#   PSRAM: 0x3C800000 (entries 128..255).
# Produces strict-W^X ET_DYN ELF32 binaries validated by ElfSegmentValidator.

function(gbx_add_world1_app target_name)
  cmake_parse_arguments(ARG "" "ENTRY_SYMBOL;MANIFEST" "SOURCES;LIBS;COMPILE_DEFS;INCLUDE_DIRS" ${ARGN})
  if(NOT ARG_SOURCES)
    message(FATAL_ERROR "gbx_add_world1_app(${target_name}): SOURCES is required")
  endif()
  if(NOT ARG_ENTRY_SYMBOL)
    set(ARG_ENTRY_SYMBOL "gbx_world1_entry")
  endif()

  set(_ld_dir "${CMAKE_SOURCE_DIR}/Bootloader/ld")
  set(_elf_target "${target_name}.gbx")
  if(ARG_MANIFEST)
    set(_elf_target "${target_name}.gbx.elf")
  endif()
  add_executable("${_elf_target}" ${ARG_SOURCES})
  target_compile_options("${_elf_target}" PRIVATE
    -std=c++20 -Os -fno-exceptions -fno-rtti -fPIC -fvisibility=hidden
    -ffunction-sections -fdata-sections
    -Wall -Wextra -Werror -Wpedantic -Wshadow
  )
  target_compile_definitions("${_elf_target}" PRIVATE GEARBOX_TARGET_ESP32S3=1)
  if(ARG_MANIFEST AND EXISTS "${ARG_MANIFEST}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ARG_MANIFEST}")
    file(READ "${ARG_MANIFEST}" _manifest_json)
    string(JSON _app_id GET "${_manifest_json}" app_id)
    string(JSON _app_ver GET "${_manifest_json}" version)
    string(JSON _psram_quota GET "${_manifest_json}" psram_quota_bytes)
    string(JSON _stack_bytes GET "${_manifest_json}" main_thread_stack_bytes)
    string(JSON _ckpt_magic GET "${_manifest_json}" checkpoint_magic)
    target_compile_definitions("${_elf_target}" PRIVATE
      "GBX_WORLD1_APP_ID=\"${_app_id}\""
      "GBX_WORLD1_APP_VERSION=\"${_app_ver}\""
      "GBX_WORLD1_PSRAM_QUOTA=${_psram_quota}U"
      "GBX_WORLD1_STACK_BYTES=${_stack_bytes}U"
      "GBX_WORLD1_CHECKPOINT_MAGIC=${_ckpt_magic}U"
    )
  endif()
  if(ARG_COMPILE_DEFS)
    target_compile_definitions("${_elf_target}" PRIVATE ${ARG_COMPILE_DEFS})
  endif()
  if(ARG_INCLUDE_DIRS)
    target_include_directories("${_elf_target}" PRIVATE ${ARG_INCLUDE_DIRS})
  endif()
  if(ARG_LIBS)
    target_link_libraries("${_elf_target}" PRIVATE ${ARG_LIBS})
  endif()
  target_link_options("${_elf_target}" PRIVATE
    -shared -nostdlib -nostartfiles -Wl,-Bsymbolic -Wl,--no-undefined -Wl,-z,noexecstack
    "-Wl,-e${ARG_ENTRY_SYMBOL}"
    "-L${_ld_dir}" "-T${_ld_dir}/esp32s3_world1_gbx.ld"
    "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/${target_name}.gbx.map"
  )
  set_target_properties("${_elf_target}" PROPERTIES
    LINK_DEPENDS "${_ld_dir}/esp32s3_world1_gbx.ld"
  )
endfunction()
