# CC0 Public-Domain lieff/minimp3 (pinned commit 43ca0d8) — freestanding MP3 Layer III decoder.
add_library(GbxThirdPartyMiniMp3 STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/gbx_minimp3.c"
)

target_include_directories(GbxThirdPartyMiniMp3 PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_options(GbxThirdPartyMiniMp3 PRIVATE
  -std=c11
  -Os
  -fno-builtin
  -ffunction-sections
  -fdata-sections
  -Wno-unused-function
)

if(GEARBOX_TARGET STREQUAL "host" AND GEARBOX_ENABLE_SANITIZERS)
  target_compile_options(GbxThirdPartyMiniMp3 PRIVATE
    -fsanitize=address,undefined
    -fno-omit-frame-pointer
  )
endif()
