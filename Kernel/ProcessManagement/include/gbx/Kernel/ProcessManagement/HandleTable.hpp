/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Process Management)
 * Module: GbxKernelProcess
 * File:   HandleTable.hpp
 *
 * Per-process generation-tagged capability handle table with strict rights
 * attenuation and quota enforcement. Closed or replaced slots bump their
 * generation counter so stale handles deterministically fail lookup.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/ReferenceCounted.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Kernel/ProcessManagement/KernelObject.hpp"

namespace gbx::kernel::process {

/// Result of resolving a validated handle into its KernelObject reference and effective rights.
struct ResolvedHandle {
  foundation::ReferencePointer<KernelObject> object{};
  GbxHandleRights rights{GBX_RIGHT_NONE};
};

/// Per-Process generation-tagged handle table with strict rights attenuation and quota ceiling.
/// Closed or replaced slots bump their generation counter so stale handles fail with StaleHandle.
class HandleTable {
 public:
  static constexpr std::size_t kMaxHandlesPerProcess = 64;

  HandleTable() noexcept = default;
  HandleTable(const HandleTable&) = delete;
  HandleTable& operator=(const HandleTable&) = delete;

  void set_handle_limit(std::uint16_t max_allowed_handles) noexcept {
    foundation::ScopedLock guard(lock_);
    const std::size_t clamped = (max_allowed_handles == 0 || max_allowed_handles > kMaxHandlesPerProcess)
                                    ? kMaxHandlesPerProcess
                                    : static_cast<std::size_t>(max_allowed_handles);
    configured_limit_ = clamped;
  }

  [[nodiscard]] std::size_t handle_limit() const noexcept {
    foundation::ScopedLock guard(lock_);
    return configured_limit_;
  }

  [[nodiscard]] foundation::Expected<GbxHandle> insert(
      foundation::ReferencePointer<KernelObject> object, GbxHandleRights rights,
      std::uint8_t handle_flags = 0) noexcept;

  /// Installs an initial bootstrap/stdio/namespace handle at a specific slot index during spawn.
  [[nodiscard]] foundation::Expected<GbxHandle> insert_at_slot(
      std::uint16_t fixed_slot_index, foundation::ReferencePointer<KernelObject> object,
      GbxHandleRights rights, std::uint8_t handle_flags = 0) noexcept;

  [[nodiscard]] foundation::Expected<ResolvedHandle> lookup(
      GbxHandle handle, GbxObjectType expected_type, GbxHandleRights required_rights) const noexcept;

  /// Type-agnostic lookup for polymorphic waitable KernelObjects (e.g. WaitSet::add_watch).
  [[nodiscard]] foundation::Expected<ResolvedHandle> lookup_any(
      GbxHandle handle, GbxHandleRights required_rights) const noexcept;

  [[nodiscard]] foundation::Expected<GbxHandleInfo> query_info(GbxHandle handle) const noexcept;

  /// Duplicates a handle with equal or strictly narrower rights (never escalates).
  [[nodiscard]] foundation::Expected<GbxHandle> duplicate(
      GbxHandle source, GbxHandleRights requested_rights) noexcept;

  /// Atomically invalidates `source` (bumping generation) and issues a new handle with narrower rights.
  [[nodiscard]] foundation::Expected<GbxHandle> replace(
      GbxHandle source, GbxHandleRights requested_rights) noexcept;

  /// Extracts handle ownership for transfer across an IPC Channel (requires GBX_RIGHT_TRANSFER).
  [[nodiscard]] foundation::Expected<ResolvedHandle> take_for_transfer(
      GbxHandle source, GbxHandleRights attenuated_rights) noexcept;

  [[nodiscard]] foundation::Status close(GbxHandle handle) noexcept;
  void close_all() noexcept;

  [[nodiscard]] std::size_t active_count() const noexcept {
    foundation::ScopedLock guard(lock_);
    return active_count_;
  }

 private:
  struct Slot {
    foundation::ReferencePointer<KernelObject> object{};
    GbxHandleRights rights{GBX_RIGHT_NONE};
    std::uint16_t generation{1};  // Starts at 1 so handle value 0 is always invalid
    std::uint8_t flags{0};
    bool occupied{false};
  };

  mutable foundation::SpinLock lock_{};
  std::array<Slot, kMaxHandlesPerProcess> slots_{};
  std::size_t configured_limit_{kMaxHandlesPerProcess};
  std::size_t active_count_{0};
};

}  // namespace gbx::kernel::process
