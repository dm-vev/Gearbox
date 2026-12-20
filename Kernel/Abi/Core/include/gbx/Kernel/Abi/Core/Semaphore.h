#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// WaitSet-multiplexable kernel counting semaphore options.
typedef struct GbxSemaphoreCreateOptions {
  uint32_t struct_size;
  uint32_t initial_count;
  uint32_t maximum_count;
  uint32_t flags;
} GbxSemaphoreCreateOptions;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxSemaphoreCreateOptions>);
#endif
