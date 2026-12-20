#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/Status.h"

#ifdef __cplusplus
extern "C" {
#endif

// Opaque numeric security domain identifier stamped by World0 Kernel on Processes, MountNamespaces,
// and IPC deliveries. Kernel enforces numeric domain isolation generically without knowing higher
// user-space session or profile concepts.
typedef uint32_t GbxSecurityDomainId;

#define GBX_SECURITY_DOMAIN_SYSTEM ((GbxSecurityDomainId)0U)
#define GBX_SECURITY_DOMAIN_DEFAULT ((GbxSecurityDomainId)1U)

typedef struct GbxSecurityContext {
  uint32_t struct_size;
  uint32_t principal_id;
  GbxSecurityDomainId security_domain_id;
  uint8_t trust_tier;  // Matches GbxTrustTier from PackageSignature.h
  uint8_t reserved;
  uint16_t flags;
  uint64_t package_hash64;  // Cryptographic identity of the loaded .gbx executable image
} GbxSecurityContext;

typedef struct GbxSecurityAuditRecord {
  GbxMonotonicNanoseconds timestamp_ns;
  GbxProcessId process_id;
  uint32_t principal_id;
  GbxSecurityDomainId security_domain_id;
  uint8_t denied_scope_kind;
  uint8_t reserved;
  uint16_t syscall_number;
  GbxCapabilityMask missing_capability;
  char target_resource[48];
} GbxSecurityAuditRecord;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxSecurityContext>);
static_assert(std::is_trivially_copyable_v<GbxSecurityAuditRecord>);
#endif
