/*
 * Gearbox6 OS — Third-Party Freestanding MP3 Layer III Decoder Wrapper
 *
 * Compiles CC0 Public-Domain lieff/minimp3 (pinned commit 43ca0d8) as a
 * standalone C11 object with SIMD disabled, zero heap allocation, and zero
 * static DRAM state.
 */

#define MINIMP3_NO_SIMD
#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"
