/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Virtual File System)
 * Module: GbxKernelVfs
 * File:   MountNamespace.hpp
 *
 * Per-domain VFS mount namespace supporting union directory bindings, mount
 * point prefix resolution, and path redirection/deny rules. Uses fixed-size
 * static tables with zero dynamic kernel allocation.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/ReferenceCounted.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/SecurityIdentity.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/Mount.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/VfsTypes.h"
#include "gbx/Kernel/ProcessManagement/KernelObject.hpp"
#include "gbx/Kernel/VirtualFileSystem/Superblock.hpp"
#include "gbx/Kernel/VirtualFileSystem/VirtualNode.hpp"

namespace gbx::kernel::virtual_file_system {

/// Single branch inside a Plan 9 union directory binding.
struct UnionMountBranch {
  GbxMountId mount_id{GBX_MOUNT_ID_INVALID};
  GbxMountBindMode bind_mode{GBX_MOUNT_BIND_REPLACE};
  GbxMountFlags mount_flags{GBX_MOUNT_FLAG_NONE};
  bool create_target{false};
  foundation::ReferencePointer<Superblock> superblock{};
  foundation::ReferencePointer<VirtualNode> root_node{};
  foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> source_root_path{};
};

struct ResolvedMountMatch {
  foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> mount_point_path{};
  std::size_t matched_prefix_bytes{0};
  std::size_t branch_count{0};
  std::array<UnionMountBranch, 4> branches{};
};

// Generic per-domain path redirection or deny rule configured by privileged user-space bootstrap.
// The Kernel enforces prefix rewriting and denial purely over opaque paths and numeric
// GbxSecurityDomainId values with zero hardcoded OS directory or profile semantics.
struct SecurityDomainPathRule {
  GbxSecurityDomainId domain_id{GBX_SECURITY_DOMAIN_DEFAULT};
  bool deny_access{false};
  foundation::StaticString<95> match_prefix{};
  foundation::StaticString<95> rewrite_prefix{};
};

// Plan 9 per-process private MountNamespace (GBX_OBJ_MOUNT_NAMESPACE).
class MountNamespace : public process::KernelObject {
 public:
  using ReclaimCallback = void (*)(void* pool_context, MountNamespace* instance) noexcept;

  static constexpr std::size_t kMaxMountPoints = 24;
  static constexpr std::size_t kMaxUnionBranchesPerMount = 4;
  static constexpr std::size_t kMaxDomainPathRules = 16;

  explicit MountNamespace(GbxKernelObjectId kernel_obj_id,
                          GbxSecurityDomainId owner_domain = GBX_SECURITY_DOMAIN_DEFAULT,
                          bool enable_domain_isolation = true) noexcept
      : KernelObject(kernel_obj_id, GBX_OBJ_MOUNT_NAMESPACE),
        bound_security_domain_(owner_domain),
        domain_isolation_enabled_(enable_domain_isolation) {}

  ~MountNamespace() override = default;

  [[nodiscard]] GbxSecurityDomainId bound_security_domain() const noexcept {
    return bound_security_domain_.load(std::memory_order_acquire);
  }

  void set_bound_security_domain(GbxSecurityDomainId domain_id) noexcept {
    bound_security_domain_.store(domain_id, std::memory_order_release);
  }

  [[nodiscard]] bool is_domain_isolation_enabled() const noexcept {
    return domain_isolation_enabled_.load(std::memory_order_acquire);
  }

  void set_domain_isolation_enabled(bool enabled) noexcept {
    domain_isolation_enabled_.store(enabled, std::memory_order_release);
  }

  [[nodiscard]] foundation::Status add_domain_path_rule(
      GbxSecurityDomainId domain_id, std::string_view match_prefix,
      std::string_view rewrite_prefix, bool deny_access) noexcept {
    foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> norm_match{};
    if (!normalize_mount_path(match_prefix, norm_match) || norm_match.size() > 95U) {
      return foundation::StatusCode::InvalidArgument;
    }
    foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> norm_rewrite{};
    if (!deny_access) {
      if (!normalize_mount_path(rewrite_prefix, norm_rewrite) || norm_rewrite.size() > 95U) {
        return foundation::StatusCode::InvalidArgument;
      }
    }

    foundation::ScopedLock guard(lock_);
    if (domain_rule_count_ >= kMaxDomainPathRules) {
      return foundation::StatusCode::QuotaExceeded;
    }
    SecurityDomainPathRule& rule = domain_rules_[domain_rule_count_++];
    rule.domain_id = domain_id;
    rule.deny_access = deny_access;
    rule.match_prefix.assign(norm_match.view());
    rule.rewrite_prefix.assign(norm_rewrite.view());
    return foundation::Status::ok();
  }

  void clear_domain_path_rules() noexcept {
    foundation::ScopedLock guard(lock_);
    domain_rule_count_ = 0;
  }

  [[nodiscard]] foundation::Expected<GbxMountId> bind_subtree(
      std::string_view target_mount_path, foundation::ReferencePointer<Superblock> superblock,
      foundation::ReferencePointer<VirtualNode> root_node, GbxMountBindMode bind_mode,
      GbxMountFlags mount_flags, std::string_view source_root_path = "/") noexcept {
    if (!superblock || !root_node || root_node->is_dead()) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }

    foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> normalized_target{};
    if (!normalize_mount_path(target_mount_path, normalized_target)) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }

    foundation::ScopedLock guard(lock_);
    MountSlot* slot = find_exact_slot_locked(normalized_target.view());
    if (slot == nullptr) {
      slot = allocate_slot_locked(normalized_target.view());
      if (slot == nullptr) {
        return foundation::Status{foundation::StatusCode::QuotaExceeded};
      }
    }

    const GbxMountId assigned_id = next_mount_id_.fetch_add(1U, std::memory_order_relaxed);
    const bool writable_mount = (mount_flags & GBX_MOUNT_FLAG_READ_ONLY) == 0U;

    UnionMountBranch fresh{};
    fresh.mount_id = assigned_id;
    fresh.bind_mode = bind_mode;
    fresh.mount_flags = mount_flags;
    fresh.create_target =
        writable_mount && ((bind_mode == GBX_MOUNT_BIND_REPLACE) ||
                           (bind_mode == GBX_MOUNT_BIND_UNION_CREATE_HERE) ||
                           ((mount_flags & GBX_MOUNT_FLAG_UNION_CREATE_ELIGIBLE) != 0U));
    fresh.superblock = std::move(superblock);
    fresh.root_node = std::move(root_node);
    fresh.source_root_path.assign(source_root_path);

    if (bind_mode == GBX_MOUNT_BIND_REPLACE || slot->branch_count == 0) {
      slot->branches[0] = std::move(fresh);
      for (std::size_t i = 1; i < kMaxUnionBranchesPerMount; ++i) {
        slot->branches[i] = UnionMountBranch{};
      }
      slot->branch_count = 1;
      return assigned_id;
    }

    if (slot->branch_count >= kMaxUnionBranchesPerMount) {
      return foundation::Status{foundation::StatusCode::QuotaExceeded};
    }

    if (bind_mode == GBX_MOUNT_BIND_UNION_CREATE_HERE && fresh.create_target) {
      for (std::size_t i = 0; i < slot->branch_count; ++i) {
        if ((slot->branches[i].mount_flags & GBX_MOUNT_FLAG_UNION_CREATE_ELIGIBLE) == 0U) {
          slot->branches[i].create_target = false;
        }
      }
    }

    if (bind_mode == GBX_MOUNT_BIND_UNION_BEFORE ||
        bind_mode == GBX_MOUNT_BIND_UNION_CREATE_HERE) {
      for (std::size_t i = slot->branch_count; i > 0; --i) {
        slot->branches[i] = std::move(slot->branches[i - 1]);
      }
      slot->branches[0] = std::move(fresh);
      ++slot->branch_count;
    } else {
      slot->branches[slot->branch_count++] = std::move(fresh);
    }

    return assigned_id;
  }

  [[nodiscard]] foundation::Status unbind_path(std::string_view target_mount_path,
                                               GbxUnmountFlags unmount_flags,
                                               const OperationCallerContext& caller) noexcept {
    foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> normalized_target{};
    if (!normalize_mount_path(target_mount_path, normalized_target)) {
      return foundation::StatusCode::InvalidArgument;
    }

    std::array<foundation::ReferencePointer<Superblock>, kMaxUnionBranchesPerMount> detached_sbs{};
    std::size_t detached_count = 0;

    {
      foundation::ScopedLock guard(lock_);
      MountSlot* const slot = find_exact_slot_locked(normalized_target.view());
      if (slot == nullptr) {
        return foundation::StatusCode::NotFound;
      }

      if ((unmount_flags & (GBX_UNMOUNT_FLAG_DETACH_LAZY |
                            GBX_UNMOUNT_FLAG_FORCE_SURPRISE_REMOVAL)) == 0U) {
        for (std::size_t i = 0; i < slot->branch_count; ++i) {
          const Superblock* const sb = slot->branches[i].superblock.get();
          if (sb != nullptr && sb->reference_count() <= 2U && sb->active_open_file_count() > 0U) {
            return foundation::StatusCode::Busy;
          }
        }
      }

      for (std::size_t i = 0; i < slot->branch_count; ++i) {
        detached_sbs[detached_count++] = std::move(slot->branches[i].superblock);
        slot->branches[i] = UnionMountBranch{};
      }
      slot->occupied = false;
      slot->branch_count = 0;
      slot->mount_path.clear();
      if (active_mount_points_ > 0) {
        --active_mount_points_;
      }
    }

    for (std::size_t i = 0; i < detached_count; ++i) {
      if (detached_sbs[i] && detached_sbs[i]->reference_count() == 1U) {
        (void)detached_sbs[i]->unmount(unmount_flags, caller);
      }
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Expected<ResolvedMountMatch> match_longest_prefix(
      std::string_view canonical_path) const noexcept {
    if (canonical_path.empty() || canonical_path.front() != '/') {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }

    foundation::ScopedLock guard(lock_);
    const MountSlot* best = nullptr;
    std::size_t best_len = 0;

    for (const auto& slot : slots_) {
      if (!slot.occupied || slot.branch_count == 0) {
        continue;
      }
      const std::string_view mp = slot.mount_path.view();
      if (!is_path_prefix(mp, canonical_path)) {
        continue;
      }
      if (best == nullptr || mp.size() > best_len) {
        best = &slot;
        best_len = mp.size();
      }
    }

    if (best == nullptr) {
      return foundation::Status{foundation::StatusCode::NotFound};
    }

    ResolvedMountMatch out{};
    out.mount_point_path.assign(best->mount_path.view());
    out.matched_prefix_bytes = best_len;
    out.branch_count = best->branch_count;
    for (std::size_t i = 0; i < best->branch_count; ++i) {
      out.branches[i] = best->branches[i];
    }
    return out;
  }

  [[nodiscard]] bool find_exact_mount(std::string_view canonical_directory_path,
                                      ResolvedMountMatch& out_match) const noexcept {
    foundation::ScopedLock guard(lock_);
    const MountSlot* const slot = find_exact_slot_locked(canonical_directory_path);
    if (slot == nullptr || slot->branch_count == 0) {
      return false;
    }
    out_match.mount_point_path.assign(slot->mount_path.view());
    out_match.matched_prefix_bytes = slot->mount_path.size();
    out_match.branch_count = slot->branch_count;
    for (std::size_t i = 0; i < slot->branch_count; ++i) {
      out_match.branches[i] = slot->branches[i];
    }
    return true;
  }

  [[nodiscard]] foundation::Status clone_for_child_process(
      MountNamespace& out_child_namespace,
      GbxSecurityDomainId child_domain_override = 0xFFFFFFFFU) const noexcept {
    if (&out_child_namespace == this) {
      return foundation::StatusCode::InvalidArgument;
    }

    foundation::ScopedLock src_guard(lock_);
    foundation::ScopedLock dst_guard(out_child_namespace.lock_);

    const GbxSecurityDomainId effective_domain =
        (child_domain_override == 0xFFFFFFFFU) ? bound_security_domain() : child_domain_override;

    out_child_namespace.bound_security_domain_.store(effective_domain, std::memory_order_release);
    out_child_namespace.domain_isolation_enabled_.store(is_domain_isolation_enabled(),
                                                        std::memory_order_release);
    out_child_namespace.active_mount_points_ = active_mount_points_;
    out_child_namespace.next_mount_id_.store(next_mount_id_.load(std::memory_order_relaxed),
                                             std::memory_order_relaxed);
    out_child_namespace.domain_rule_count_ = domain_rule_count_;
    for (std::size_t r = 0; r < domain_rule_count_; ++r) {
      out_child_namespace.domain_rules_[r] = domain_rules_[r];
    }

    for (std::size_t i = 0; i < kMaxMountPoints; ++i) {
      const MountSlot& src_slot = slots_[i];
      MountSlot& dst_slot = out_child_namespace.slots_[i];
      dst_slot.occupied = src_slot.occupied;
      dst_slot.branch_count = src_slot.branch_count;
      dst_slot.mount_path.assign(src_slot.mount_path.view());
      for (std::size_t b = 0; b < kMaxUnionBranchesPerMount; ++b) {
        if (src_slot.occupied && b < src_slot.branch_count) {
          dst_slot.branches[b] = src_slot.branches[b];
        } else {
          dst_slot.branches[b] = UnionMountBranch{};
        }
      }
    }
    return foundation::Status::ok();
  }

  // Evaluates generic configured deny rules for `caller_domain` (zero hardcoded OS paths).
  [[nodiscard]] foundation::Status verify_domain_access(
      std::string_view canonical_path, GbxSecurityDomainId caller_domain) const noexcept {
    if (!is_domain_isolation_enabled() || caller_domain == GBX_SECURITY_DOMAIN_SYSTEM) {
      return foundation::Status::ok();
    }

    foundation::ScopedLock guard(lock_);
    for (std::size_t i = 0; i < domain_rule_count_; ++i) {
      const SecurityDomainPathRule& rule = domain_rules_[i];
      if (rule.deny_access && rule.domain_id == caller_domain &&
          is_path_prefix(rule.match_prefix.view(), canonical_path)) {
        return foundation::StatusCode::AccessDenied;
      }
    }
    return foundation::Status::ok();
  }

  // Evaluates generic configured prefix rewrites for `caller_domain` when domain isolation is active.
  [[nodiscard]] foundation::Status translate_domain_isolated_path(
      std::string_view canonical_logical_path, GbxSecurityDomainId caller_domain,
      bool mount_flagged_domain_isolated,
      foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U>& out_effective_path) const noexcept {
    const auto allowed = verify_domain_access(canonical_logical_path, caller_domain);
    if (!allowed.is_ok()) {
      return allowed;
    }

    if ((!is_domain_isolation_enabled() && !mount_flagged_domain_isolated) ||
        caller_domain == GBX_SECURITY_DOMAIN_SYSTEM) {
      if (!out_effective_path.assign(canonical_logical_path)) {
        return foundation::StatusCode::PathTooLong;
      }
      return foundation::Status::ok();
    }

    foundation::ScopedLock guard(lock_);
    for (std::size_t i = 0; i < domain_rule_count_; ++i) {
      const SecurityDomainPathRule& rule = domain_rules_[i];
      if (!rule.deny_access && rule.domain_id == caller_domain &&
          is_path_prefix(rule.match_prefix.view(), canonical_logical_path)) {
        const std::string_view remainder =
            canonical_logical_path.substr(rule.match_prefix.size());
        out_effective_path.clear();
        if (!out_effective_path.append(rule.rewrite_prefix.view()) ||
            !out_effective_path.append(remainder)) {
          return foundation::StatusCode::PathTooLong;
        }
        return foundation::Status::ok();
      }
    }

    if (!out_effective_path.assign(canonical_logical_path)) {
      return foundation::StatusCode::PathTooLong;
    }
    return foundation::Status::ok();
  }

  std::size_t purge_dead_device_mounts(GbxFileSystemDeviceId device_id) noexcept {
    foundation::ScopedLock guard(lock_);
    std::size_t removed = 0;
    for (auto& slot : slots_) {
      if (!slot.occupied) {
        continue;
      }
      std::size_t write_idx = 0;
      for (std::size_t read_idx = 0; read_idx < slot.branch_count; ++read_idx) {
        const auto& br = slot.branches[read_idx];
        const bool matches_dead_dev =
            (br.superblock && br.superblock->device_id() == device_id) ||
            (br.root_node && br.root_node->device_id() == device_id);
        if (matches_dead_dev) {
          ++removed;
        } else {
          if (write_idx != read_idx) {
            slot.branches[write_idx] = std::move(slot.branches[read_idx]);
          }
          ++write_idx;
        }
      }
      for (std::size_t k = write_idx; k < slot.branch_count; ++k) {
        slot.branches[k] = UnionMountBranch{};
      }
      slot.branch_count = write_idx;
      if (slot.branch_count == 0) {
        slot.occupied = false;
        slot.mount_path.clear();
        if (active_mount_points_ > 0) {
          --active_mount_points_;
        }
      }
    }
    return removed;
  }

  [[nodiscard]] std::size_t enumerate_mounts(
      std::span<GbxMountEntryInfo> out_entries) const noexcept {
    foundation::ScopedLock guard(lock_);
    std::size_t written = 0;
    const GbxSecurityDomainId dom = bound_security_domain();

    for (const auto& slot : slots_) {
      if (!slot.occupied) {
        continue;
      }
      for (std::size_t b = 0; b < slot.branch_count; ++b) {
        if (written >= out_entries.size()) {
          return written;
        }
        const UnionMountBranch& br = slot.branches[b];
        GbxMountEntryInfo& info = out_entries[written++];
        info = GbxMountEntryInfo{};
        info.struct_size = sizeof(GbxMountEntryInfo);
        info.mount_id = br.mount_id;
        info.device_id = br.superblock ? br.superblock->device_id() : 0U;
        info.media_generation =
            br.superblock ? br.superblock->media_generation() : GBX_MEDIA_GENERATION_NONE;
        info.bind_mode = br.bind_mode;
        info.union_order_index = static_cast<std::uint16_t>(b);
        info.security_domain_id = dom;
        info.mount_flags = br.mount_flags;

        if (br.superblock) {
          const std::string_view tn = br.superblock->type_name();
          const std::size_t n =
              (tn.size() < sizeof(info.fs_type_name) - 1U) ? tn.size() : (sizeof(info.fs_type_name) - 1U);
          std::memcpy(info.fs_type_name, tn.data(), n);
        }
        std::memcpy(info.source_root_path, br.source_root_path.c_str(),
                    br.source_root_path.size());
        std::memcpy(info.target_mount_path, slot.mount_path.c_str(), slot.mount_path.size());
      }
    }
    return written;
  }

  [[nodiscard]] std::size_t mount_point_count() const noexcept {
    foundation::ScopedLock guard(lock_);
    return active_mount_points_;
  }

  [[nodiscard]] static constexpr bool is_path_prefix(std::string_view prefix,
                                                     std::string_view full_path) noexcept {
    if (prefix == "/") {
      return !full_path.empty() && full_path.front() == '/';
    }
    if (!full_path.starts_with(prefix)) {
      return false;
    }
    return (full_path.size() == prefix.size()) || (full_path[prefix.size()] == '/');
  }

  [[nodiscard]] static bool normalize_mount_path(
      std::string_view raw,
      foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U>& out_normalized) noexcept {
    if (raw.empty() || raw.front() != '/' || raw.size() >= GBX_VFS_MAX_PATH_BYTES) {
      return false;
    }
    out_normalized.clear();
    bool prev_slash = false;
    for (char ch : raw) {
      if (ch == '\0') {
        return false;
      }
      if (ch == '/') {
        if (prev_slash) {
          continue;
        }
        prev_slash = true;
      } else {
        prev_slash = false;
      }
      if (!out_normalized.append_char(ch)) {
        return false;
      }
    }
    if (out_normalized.size() > 1U && out_normalized.view().back() == '/') {
      const std::string_view trimmed =
          out_normalized.view().substr(0, out_normalized.size() - 1U);
      foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> temp{};
      (void)temp.assign(trimmed);
      out_normalized.assign(temp.view());
    }
    return !out_normalized.empty();
  }

  void bind_reclaim_callback(ReclaimCallback fn, void* pool_context) noexcept {
    reclaim_fn_ = fn;
    reclaim_context_ = pool_context;
  }

  void destroy_self() noexcept override {
    if (reclaim_fn_ != nullptr) {
      const ReclaimCallback fn = reclaim_fn_;
      void* const ctx = reclaim_context_;
      fn(ctx, this);
    }
  }

 private:
  struct MountSlot {
    bool occupied{false};
    foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> mount_path{};
    std::size_t branch_count{0};
    std::array<UnionMountBranch, kMaxUnionBranchesPerMount> branches{};
  };

  [[nodiscard]] MountSlot* find_exact_slot_locked(std::string_view normalized_path) noexcept {
    for (auto& slot : slots_) {
      if (slot.occupied && slot.mount_path.view() == normalized_path) {
        return &slot;
      }
    }
    return nullptr;
  }

  [[nodiscard]] const MountSlot* find_exact_slot_locked(
      std::string_view normalized_path) const noexcept {
    for (const auto& slot : slots_) {
      if (slot.occupied && slot.mount_path.view() == normalized_path) {
        return &slot;
      }
    }
    return nullptr;
  }

  [[nodiscard]] MountSlot* allocate_slot_locked(std::string_view normalized_path) noexcept {
    for (auto& slot : slots_) {
      if (!slot.occupied) {
        slot.occupied = true;
        slot.branch_count = 0;
        slot.mount_path.assign(normalized_path);
        ++active_mount_points_;
        return &slot;
      }
    }
    return nullptr;
  }

  mutable foundation::SpinLock lock_{};
  std::atomic<GbxSecurityDomainId> bound_security_domain_{GBX_SECURITY_DOMAIN_DEFAULT};
  std::atomic<bool> domain_isolation_enabled_{true};
  std::atomic<GbxMountId> next_mount_id_{1};
  std::array<MountSlot, kMaxMountPoints> slots_{};
  std::size_t active_mount_points_{0};
  std::array<SecurityDomainPathRule, kMaxDomainPathRules> domain_rules_{};
  std::size_t domain_rule_count_{0};
  ReclaimCallback reclaim_fn_{nullptr};
  void* reclaim_context_{nullptr};
};

}  // namespace gbx::kernel::virtual_file_system
