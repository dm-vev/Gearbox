#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Status.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"

#ifdef __cplusplus
extern "C" {
#endif

// Pure kernel execution lifecycle directives delivered to a Process over its lifecycle queue.
typedef enum GbxLifecycleEventKind : uint16_t {
  GBX_LIFECYCLE_EXECUTION_RESUMED = 1,
  GBX_LIFECYCLE_EXECUTION_THROTTLED = 2,
  GBX_LIFECYCLE_REQUEST_SUSPEND_CHECKPOINT = 3,
  GBX_LIFECYCLE_REQUEST_GRACEFUL_TERMINATION = 4,
  GBX_LIFECYCLE_MEMORY_PRESSURE_CHANGED = 5,
} GbxLifecycleEventKind;

typedef struct GbxLifecycleEvent {
  uint32_t struct_size;
  GbxLifecycleEventKind kind;
  uint16_t flags;
  GbxDeadlineNanoseconds response_deadline_ns;
  uint32_t param0;  // e.g. GbxMemoryPressureLevel or target reclaim bytes
  uint32_t param1;
} GbxLifecycleEvent;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxLifecycleEvent>);
#endif
