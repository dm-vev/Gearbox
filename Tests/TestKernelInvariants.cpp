/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestKernelInvariants.cpp
 *
 * Unit tests for kernel invariants, capability masks, and syscall dispatch.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstdint>
#include <cstdio>

#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Kernel/Abi/Architecture/EspressifEsp32S3/Esp32S3SoC.h"
#include "gbx/Kernel/Abi/Architecture/HostCpu/HostCpuIsa.h"
#include "gbx/Kernel/Abi/Architecture/Xtensa/XtensaIsa.h"
#include "gbx/Kernel/Abi/BinaryFormat/DynamicLibrary.h"
#include "gbx/Kernel/Abi/BinaryFormat/Elf32.h"
#include "gbx/Kernel/Abi/BinaryFormat/ExecutableImage.h"
#include "gbx/Kernel/Abi/BinaryFormat/PackageSignature.h"
#include "gbx/Kernel/Abi/BinaryFormat/StaticLibrary.h"
#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/Core/Clock.h"
#include "gbx/Kernel/Abi/Core/CrashReport.h"
#include "gbx/Kernel/Abi/Core/Diagnostics.h"
#include "gbx/Kernel/Abi/Core/DirectMemoryAccess.h"
#include "gbx/Kernel/Abi/Core/Event.h"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/Interrupt.h"
#include "gbx/Kernel/Abi/Core/SecurityIdentity.h"
#include "gbx/Kernel/Abi/Core/Semaphore.h"
#include "gbx/Kernel/Abi/Core/Status.h"
#include "gbx/Kernel/Abi/Core/Synchronization.h"
#include "gbx/Kernel/Abi/Core/SystemCallGate.h"
#include "gbx/Kernel/Abi/Core/SystemControl.h"
#include "gbx/Kernel/Abi/Core/SystemInfo.h"
#include "gbx/Kernel/Abi/Core/Timer.h"
#include "gbx/Kernel/Abi/Core/WaitSet.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryOperations.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"
#include "gbx/Kernel/Abi/Messaging/MessageChannel.h"
#include "gbx/Kernel/Abi/Messaging/Pulse.h"
#include "gbx/Kernel/Abi/ProcessManagement/Checkpoint.h"
#include "gbx/Kernel/Abi/ProcessManagement/Debugging.h"
#include "gbx/Kernel/Abi/ProcessManagement/ProcessLifecycle.h"
#include "gbx/Kernel/Abi/ProcessManagement/ProcessSpawn.h"
#include "gbx/Kernel/Abi/ProcessManagement/ProcessTypes.h"
#include "gbx/Kernel/Abi/ProcessManagement/ResourceAccounting.h"
#include "gbx/Kernel/Abi/ProcessManagement/ThreadControl.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/DeviceControl.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/FileSystemWatch.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/Mount.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/ResourceManagerProtocol.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/VfsTypes.h"
#include "gbx/Kernel/Messaging/BootstrapEndpointTable.hpp"
#include "gbx/Kernel/ProcessManagement/KernelObject.hpp"
#include "gbx/Kernel/VirtualFileSystem/DirectoryEntryCache.hpp"
#include "gbx/Kernel/VirtualFileSystem/MountNamespace.hpp"

namespace {

int g_failures = 0;

void check_true(bool cond, const char* expr, int line) noexcept {
  if (!cond) {
    std::fprintf(stderr, "FAIL TestKernelInvariants:%d: %s\n", line, expr);
    ++g_failures;
  }
}

#define CHECK(expr) check_true(static_cast<bool>(expr), #expr, __LINE__)

class StubSuperblockOps final : public gbx::kernel::virtual_file_system::ISuperblockOperations {
 public:
  gbx::foundation::Expected<GbxFileSystemStats> query_stats(
      gbx::kernel::virtual_file_system::Superblock&,
      const gbx::kernel::virtual_file_system::OperationCallerContext&) noexcept override {
    GbxFileSystemStats stats{};
    stats.struct_size = sizeof(GbxFileSystemStats);
    return stats;
  }
};

class StubVirtualNodeOps final : public gbx::kernel::virtual_file_system::IVirtualNodeOperations {
};

class StubEndpointObject final : public gbx::kernel::process::KernelObject {
 public:
  explicit StubEndpointObject(GbxKernelObjectId id) noexcept
      : KernelObject(id, GBX_OBJ_CHANNEL) {}
  void destroy_self() noexcept override {}
};

void test_kernel_abi_invariants() noexcept {
  CHECK(!gbx_memory_protection_violates_wx(GBX_MEM_PROT_READ | GBX_MEM_PROT_WRITE));
  CHECK(!gbx_memory_protection_violates_wx(GBX_MEM_PROT_READ | GBX_MEM_PROT_EXECUTE));
  CHECK(gbx_memory_protection_violates_wx(GBX_MEM_PROT_WRITE | GBX_MEM_PROT_EXECUTE));

  const GbxHandle h = gbx_handle_make(17U, 3U, 0U);
  CHECK(gbx_handle_slot(h) == 17U);
  CHECK(gbx_handle_generation(h) == 3U);
}

void test_directory_entry_cache() noexcept {
  using namespace gbx::kernel::virtual_file_system;
  StubSuperblockOps sb_ops{};
  StubVirtualNodeOps vn_ops{};
  Superblock sb{1U, FileSystemKind::FatExfat, GBX_MOUNT_FLAG_NONE, 10U, sb_ops};
  VirtualNode file_node{&sb, 1U, 100U, GBX_NODE_REGULAR_FILE, 0644U, 10U, vn_ops};

  DirectoryEntryCache<32U> cache{};
  cache.set_device_media_generation(1U, 10U, true);

  cache.insert_positive(1U, 1U, "launcher.gbx",
                        gbx::foundation::ReferencePointer<VirtualNode>::retain(&file_node), 10U);
  cache.insert_negative(1U, 1U, "missing.gbdl", 10U);

  const auto pos = cache.lookup(1U, 1U, "launcher.gbx", 10U);
  CHECK(pos.hit_kind == DirectoryCacheHitKind::HitPositive);
  CHECK(pos.node.get() == &file_node);

  const auto neg = cache.lookup(1U, 1U, "missing.gbdl", 10U);
  CHECK(neg.hit_kind == DirectoryCacheHitKind::HitNegativeNotFound);

  // Media swap bumps media_generation -> O(1) invalidation of stale SD entries!
  cache.set_device_media_generation(1U, 11U, true);
  const auto stale_pos = cache.lookup(1U, 1U, "launcher.gbx", 11U);
  const auto stale_neg = cache.lookup(1U, 1U, "missing.gbdl", 11U);
  CHECK(stale_pos.hit_kind == DirectoryCacheHitKind::CacheMiss);
  CHECK(stale_neg.hit_kind == DirectoryCacheHitKind::CacheMiss);
  CHECK(cache.telemetry().generation_invalidations >= 2U);
}

void test_mount_namespace() noexcept {
  using namespace gbx::kernel::virtual_file_system;
  StubSuperblockOps sb_ops{};
  StubVirtualNodeOps vn_ops{};
  Superblock sb_base{1U, FileSystemKind::LittleFs, GBX_MOUNT_FLAG_READ_ONLY, 1U, sb_ops};
  Superblock sb_overlay{2U, FileSystemKind::FatExfat, GBX_MOUNT_FLAG_NONE, 2U, sb_ops};
  VirtualNode root_base{&sb_base, 1U, 1U, GBX_NODE_DIRECTORY, 0755U, 1U, vn_ops};
  VirtualNode root_overlay{&sb_overlay, 2U, 2U, GBX_NODE_DIRECTORY, 0755U, 2U, vn_ops};

  MountNamespace ns{1U, GBX_SECURITY_DOMAIN_DEFAULT, true};
  const auto m1 = ns.bind_subtree(
      "/srv", gbx::foundation::ReferencePointer<Superblock>::retain(&sb_base),
      gbx::foundation::ReferencePointer<VirtualNode>::retain(&root_base), GBX_MOUNT_BIND_REPLACE,
      GBX_MOUNT_FLAG_READ_ONLY);
  CHECK(m1.has_value());

  const auto m2 = ns.bind_subtree(
      "/srv", gbx::foundation::ReferencePointer<Superblock>::retain(&sb_overlay),
      gbx::foundation::ReferencePointer<VirtualNode>::retain(&root_overlay),
      GBX_MOUNT_BIND_UNION_BEFORE, GBX_MOUNT_FLAG_NONE);
  CHECK(m2.has_value());

  const auto matched = ns.match_longest_prefix("/srv/mesh/status");
  CHECK(matched.has_value());
  CHECK(matched.value().mount_point_path.view() == "/srv");
  CHECK(matched.value().branch_count == 2U);
  CHECK(matched.value().branches[0].superblock.get() == &sb_overlay);
  CHECK(matched.value().branches[1].superblock.get() == &sb_base);

  // Numeric GbxSecurityDomainId prefix rewrite & deny isolation (zero hardcoded OS paths).
  constexpr GbxSecurityDomainId kAltDomain = 2U;
  CHECK(ns.add_domain_path_rule(kAltDomain, "/data/private", "/data/domain2", false).is_ok());
  CHECK(ns.add_domain_path_rule(kAltDomain, "/flash/secrets", "", true).is_ok());

  gbx::foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> rewritten{};
  CHECK(ns.translate_domain_isolated_path("/data/private/notes.md", kAltDomain, true, rewritten)
            .is_ok());
  CHECK(rewritten.view() == "/data/domain2/notes.md");

  CHECK(ns.verify_domain_access("/flash/secrets/key.bin", kAltDomain).code() ==
        gbx::foundation::StatusCode::AccessDenied);
  CHECK(ns.verify_domain_access("/flash/secrets/key.bin", GBX_SECURITY_DOMAIN_SYSTEM).is_ok());
}

void test_bootstrap_endpoint_table() noexcept {
  using namespace gbx::kernel::messaging;
  StubEndpointObject ep{42U};
  BootstrapEndpointTable table{};

  constexpr GbxSecurityDomainId kDomainA = 1U;
  constexpr GbxSecurityDomainId kDomainB = 2U;
  CHECK(table.bind_endpoint("svc.radio",
                            gbx::foundation::ReferencePointer<gbx::kernel::process::KernelObject>::retain(&ep),
                            10U, kDomainA, GBX_CAP_IPC_ENDPOINT_CONNECT)
            .is_ok());
  CHECK(table.active_count() == 1U);

  // Missing capability rejected.
  const auto no_cap = table.lookup_endpoint("svc.radio", kDomainA, GBX_CAP_NONE);
  CHECK(!no_cap.has_value() &&
        no_cap.error().code() == gbx::foundation::StatusCode::CapabilityMissing);

  // Cross-domain non-system caller rejected.
  const auto cross_dom = table.lookup_endpoint("svc.radio", kDomainB, GBX_CAP_IPC_ENDPOINT_CONNECT);
  CHECK(!cross_dom.has_value() &&
        cross_dom.error().code() == gbx::foundation::StatusCode::AccessDenied);

  // Authorized same-domain caller succeeds.
  const auto ok_res = table.lookup_endpoint("svc.radio", kDomainA, GBX_CAP_IPC_ENDPOINT_CONNECT);
  CHECK(ok_res.has_value() && ok_res.value().get() == &ep);

  CHECK(table.unbind_all_for_process(10U) == 1U);
  CHECK(table.active_count() == 0U);
}

void test_boot_partition_table() noexcept {
  using namespace gbx::bootloader;
  CHECK(validate_partition_table(kDefaultFlashPartitionTable));
  const BootPartitionEntry* xip = find_partition(BootPartitionId::FlashXipCache);
  CHECK(xip != nullptr && xip->offset_bytes == 0x720000U && xip->size_bytes == 0x8E0000U);

  BootOtaMetadata meta{};
  meta.active_slot = BootSlotId::SlotB;
  meta.last_known_good_slot = BootSlotId::SlotA;
  meta.slots[0].health_state = BootSlotHealthState::ConfirmedHealthy;
  meta.slots[0].image_size_bytes = 900'000U;
  meta.slots[1].health_state = BootSlotHealthState::PendingVerify;
  meta.slots[1].remaining_boot_attempts = 1U;
  meta.slots[1].image_size_bytes = 950'000U;
  meta.update_crc32();
  CHECK(meta.verify_integrity());

  // First boot tries SlotB (consumes remaining trial attempt).
  CHECK(meta.select_boot_slot_and_record_attempt() == BootSlotId::SlotB);
  CHECK(meta.slots[1].remaining_boot_attempts == 0U);
  CHECK(meta.verify_integrity());

  // Second boot without confirmation rolls back to SlotA!
  CHECK(meta.select_boot_slot_and_record_attempt() == BootSlotId::SlotA);
  CHECK(meta.slots[1].health_state == BootSlotHealthState::RolledBack);
  CHECK(meta.slots[1].rollback_counter == 1U);
  CHECK(meta.active_slot == BootSlotId::SlotA);
  CHECK(meta.confirm_active_slot().is_ok());
  CHECK(meta.verify_integrity());
}

}  // namespace

int main() {
  test_kernel_abi_invariants();
  test_directory_entry_cache();
  test_mount_namespace();
  test_bootstrap_endpoint_table();
  test_boot_partition_table();

  if (g_failures != 0) {
    std::fprintf(stderr, "TestKernelInvariants: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("TestKernelInvariants: PASS\n");
  return 0;
}
