#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/Status.h"

#ifdef __cplusplus
extern "C" {
#endif

// User-space fast synchronization (Futex + Priority-Inheriting Futex).
// Uncontended acquire/release runs entirely in World1 via 32-bit atomics with zero syscall trap;
// World0 is entered only on contention, with optional Priority Inheritance via owner_thread_id.
typedef uint32_t GbxFutexWord;

typedef uint32_t GbxFutexFlags;
#define GBX_FUTEX_FLAG_PRIVATE ((GbxFutexFlags)0U)
#define GBX_FUTEX_FLAG_SHARED_VMO ((GbxFutexFlags)(1U << 0))  // Cross-process futex inside shared VMO
#define GBX_FUTEX_FLAG_PRIORITY_INHERIT ((GbxFutexFlags)(1U << 1))

typedef struct GbxFutexWaitParams {
  const GbxFutexWord* address;
  GbxFutexWord expected_value;
  GbxThreadId owner_thread_hint;  // Non-zero for PI futex lock contention
  GbxFutexFlags flags;
  uint32_t reserved;
  GbxDeadlineNanoseconds deadline_ns;
} GbxFutexWaitParams;

typedef struct GbxFutexRequeueParams {
  const GbxFutexWord* wake_address;
  GbxFutexWord expected_wake_value;
  uint32_t wake_count;
  uint32_t requeue_count;
  const GbxFutexWord* requeue_address;
  GbxThreadId new_owner_hint;
  GbxFutexFlags flags;
} GbxFutexRequeueParams;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxFutexWaitParams>);
static_assert(std::is_trivially_copyable_v<GbxFutexRequeueParams>);
#endif
