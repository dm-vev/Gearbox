#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/WaitSet.h"

#ifdef __cplusplus
extern "C" {
#endif

// WaitSet-multiplexable kernel event and linked event-pair synchronization objects.
typedef uint32_t GbxEventFlags;
#define GBX_EVENT_MANUAL_RESET ((GbxEventFlags)0U)
#define GBX_EVENT_AUTO_RESET ((GbxEventFlags)(1U << 0))
#define GBX_EVENT_INITIAL_SIGNALED ((GbxEventFlags)(1U << 1))

typedef struct GbxEventPairHandles {
  GbxHandle first_peer;
  GbxHandle second_peer;
} GbxEventPairHandles;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(sizeof(GbxEventPairHandles) == 8);
static_assert(std::is_trivially_copyable_v<GbxEventPairHandles>);
#endif
