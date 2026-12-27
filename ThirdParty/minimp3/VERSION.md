# minimp3

- **Upstream repository:** https://github.com/lieff/minimp3
- **Pinned commit:** `43ca0d8` (`Fix the 8 kHz mixed-block scalefactor bands`)
- **License:** CC0 1.0 Universal (Public Domain) — see `LICENSE`
- **Vendored files:** `minimp3.h`, `LICENSE`
- **Gearbox6 wrapper:** `gbx_minimp3.c` (`#define MINIMP3_NO_SIMD`, `#define MINIMP3_IMPLEMENTATION`)
- **Build flags:** `-std=c11 -Os -fno-builtin -ffunction-sections -fdata-sections -Wno-unused-function`
- **ESP32-S3 footprint:** `.text` ~11.6 KiB, `.rodata` ~7.7 KiB, `.data` = 0 B, `.bss` = 0 B
- **Runtime state:** `sizeof(mp3dec_t)` = 6,668 B (caller-supplied via `Mp3StreamDecoder::BindWorkArena`, zero heap)
- **External symbols:** `__divsf3`, `memcmp`, `memcpy`, `memset`
