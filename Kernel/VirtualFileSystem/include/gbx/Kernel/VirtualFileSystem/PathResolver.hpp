/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Virtual File System)
 * Module: GbxKernelVfs
 * File:   PathResolver.hpp
 *
 * Canonical UTF-8 VFS path resolver combining MountNamespace lookup,
 * DirectoryEntryCache probing, bounded symlink traversal, and caller access
 * checks using fixed stack buffers with zero heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/Mount.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/VfsTypes.h"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/ReferenceCounted.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Utf8.hpp"
#include "gbx/Kernel/ProcessManagement/Process.hpp"
#include "gbx/Kernel/VirtualFileSystem/DirectoryEntryCache.hpp"
#include "gbx/Kernel/VirtualFileSystem/MountNamespace.hpp"
#include "gbx/Kernel/VirtualFileSystem/Superblock.hpp"
#include "gbx/Kernel/VirtualFileSystem/VirtualNode.hpp"

namespace gbx::kernel::virtual_file_system {

/// Bit flags controlling symlink traversal and intent checks during path resolution.
enum class PathResolutionOption : std::uint32_t {
  None = 0U,
  NoFollowFinalSymlink = (1U << 0),
  RequireDirectory = (1U << 1),
  WriteIntent = (1U << 2),
  ExecuteIntent = (1U << 3),
};

using PathResolutionOptions = foundation::Flags<PathResolutionOption>;

struct ResolvedPathNode {
  foundation::ReferencePointer<VirtualNode> node{};
  foundation::ReferencePointer<Superblock> superblock{};
  GbxMountFlags effective_mount_flags{GBX_MOUNT_FLAG_NONE};
  std::size_t symlink_hops_used{0};
  foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> canonical_logical_path{};
  foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> canonical_effective_path{};
};

struct ResolvedParentForMutation {
  foundation::ReferencePointer<VirtualNode> parent_directory{};
  foundation::ReferencePointer<Superblock> superblock{};
  GbxMountFlags effective_mount_flags{GBX_MOUNT_FLAG_NONE};
  std::size_t symlink_hops_used{0};
  foundation::StaticString<GBX_VFS_MAX_NAME_BYTES - 1U> final_component_name{};
  foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> canonical_parent_path{};
  foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> canonical_target_path{};
};

// Non-recursive, bounded-stack iterative path walker for Gearbox6 World0 Kernel.
//
// Security & architectural guarantees:
//   - Zero recursion: runs in bounded stack frames on ESP32-S3 Xtensa LX7.
//   - Full UTF-8 validation (Latin + Russian Cyrillic filenames).
//   - Handles `.` and `..` cleanly, crossing mount roots upward on `..` and never escaping `"/"`.
//   - Iterative symbolic link resolution bounded strictly by `kMaxSymlinkHops = 8`
//     (returns `StatusCode::SymbolicLinkLoop` on hop 9).
//   - Plan 9 union mount traversal (`UnionBefore` -> base -> `UnionAfter`) and writable
//     `UnionCreateHere` branch selection for `create` / `mkdir` / `symlink`.
//   - Per-component `process::CapabilityEnforcer` scope verification (`GBX_SCOPE_VFS_PATH_PREFIX`,
//     `GBX_SCOPE_DEVICE_NODE`, `GBX_CAP_FLASH_SYSTEM`) AND generic `GbxSecurityDomainId` domain
//     rule verification at EVERY intermediate step and AFTER every symlink splice!
template <std::size_t CacheCapacity = 256>
class PathResolver {
 public:
  static constexpr std::size_t kMaxSymlinkHops = GBX_VFS_MAX_SYMLINK_HOPS;  // 8
  static constexpr std::size_t kMaxComponentDepth = 24;

  explicit PathResolver(DirectoryEntryCache<CacheCapacity>& directory_cache) noexcept
      : cache_(directory_cache) {}

  PathResolver(const PathResolver&) = delete;
  PathResolver& operator=(const PathResolver&) = delete;

  [[nodiscard]] foundation::Expected<ResolvedPathNode> resolve_node(
      std::string_view raw_path, std::string_view working_directory,
      const MountNamespace& mount_namespace, const process::CapabilityEnforcer& capabilities,
      const OperationCallerContext& caller, PathResolutionOptions options = {},
      foundation::MonotonicTime now = foundation::MonotonicTime{0}) noexcept {
    foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> initial_combined{};
    const auto prep_st = build_initial_absolute_buffer(raw_path, working_directory, initial_combined);
    if (!prep_st.is_ok()) {
      return prep_st;
    }

    const bool trailing_slash = (raw_path.size() > 1U) && (raw_path.back() == '/');
    if (trailing_slash) {
      options.set(PathResolutionOption::RequireDirectory);
    }

    WalkState walk{};
    walk.pending_path.assign(initial_combined.view());
    walk.logical_stack_path.assign("/");

    for (;;) {
      const auto step_st = canonicalize_and_walk_iterative(
          walk, mount_namespace, capabilities, caller, options, /*stop_at_parent=*/false, now);
      if (!step_st.is_ok()) {
        return step_st;
      }
      if (!walk.restart_for_symlink) {
        break;
      }
      walk.restart_for_symlink = false;
    }

    if (!walk.current_node) {
      return foundation::Status{foundation::StatusCode::NotFound};
    }
    if (options.has(PathResolutionOption::RequireDirectory) && !walk.current_node->is_directory()) {
      return foundation::Status{foundation::StatusCode::NotDirectory};
    }
    if (options.has(PathResolutionOption::WriteIntent) &&
        (walk.effective_mount_flags & GBX_MOUNT_FLAG_READ_ONLY) != 0U) {
      return foundation::Status{foundation::StatusCode::ReadOnlyFileSystem};
    }
    if (options.has(PathResolutionOption::ExecuteIntent) &&
        (walk.effective_mount_flags & GBX_MOUNT_FLAG_NO_EXECUTE) != 0U) {
      return foundation::Status{foundation::StatusCode::AccessDenied};
    }
    if (walk.current_node->is_device_node() &&
        (walk.effective_mount_flags & GBX_MOUNT_FLAG_NO_DEVICES) != 0U) {
      return foundation::Status{foundation::StatusCode::AccessDenied};
    }

    ResolvedPathNode result{};
    result.node = std::move(walk.current_node);
    result.superblock = std::move(walk.current_superblock);
    result.effective_mount_flags = walk.effective_mount_flags;
    result.symlink_hops_used = walk.symlink_hops;
    result.canonical_logical_path.assign(walk.logical_stack_path.view());
    result.canonical_effective_path.assign(walk.effective_path.view());
    return result;
  }

  // Resolves the parent directory and validates capability + profile write permissions on the
  // target leaf path, selecting the writable `UnionCreateHere` branch when the parent is a Plan 9
  // union mount!
  [[nodiscard]] foundation::Expected<ResolvedParentForMutation> resolve_parent_for_mutation(
      std::string_view raw_path, std::string_view working_directory,
      const MountNamespace& mount_namespace, const process::CapabilityEnforcer& capabilities,
      const OperationCallerContext& caller,
      foundation::MonotonicTime now = foundation::MonotonicTime{0}) noexcept {
    foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> initial_combined{};
    const auto prep_st = build_initial_absolute_buffer(raw_path, working_directory, initial_combined);
    if (!prep_st.is_ok()) {
      return prep_st;
    }

    PathResolutionOptions parent_opts{};
    parent_opts.set(PathResolutionOption::WriteIntent);

    WalkState walk{};
    walk.pending_path.assign(initial_combined.view());
    walk.logical_stack_path.assign("/");

    for (;;) {
      const auto step_st = canonicalize_and_walk_iterative(
          walk, mount_namespace, capabilities, caller, parent_opts, /*stop_at_parent=*/true, now);
      if (!step_st.is_ok()) {
        return step_st;
      }
      if (!walk.restart_for_symlink) {
        break;
      }
      walk.restart_for_symlink = false;
    }

    if (walk.final_leaf_name.empty() || walk.final_leaf_name.view() == "." ||
        walk.final_leaf_name.view() == "..") {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    if (!walk.current_node || !walk.current_node->is_directory()) {
      return foundation::Status{foundation::StatusCode::NotDirectory};
    }
    if ((walk.effective_mount_flags & GBX_MOUNT_FLAG_READ_ONLY) != 0U) {
      return foundation::Status{foundation::StatusCode::ReadOnlyFileSystem};
    }

    ResolvedParentForMutation out{};
    out.parent_directory = std::move(walk.current_node);
    out.superblock = std::move(walk.current_superblock);
    out.effective_mount_flags = walk.effective_mount_flags;
    out.symlink_hops_used = walk.symlink_hops;
    out.final_component_name.assign(walk.final_leaf_name.view());
    out.canonical_parent_path.assign(walk.logical_stack_path.view());
    out.canonical_target_path.assign(walk.full_target_logical_path.view());
    return out;
  }

  [[nodiscard]] static PathResolutionOptions options_from_open_flags(
      GbxOpenFlags open_flags) noexcept {
    PathResolutionOptions opts{};
    if ((open_flags & GBX_OPEN_NO_FOLLOW_SYMLINKS) != 0U) {
      opts.set(PathResolutionOption::NoFollowFinalSymlink);
    }
    if ((open_flags & GBX_OPEN_DIRECTORY_ONLY) != 0U) {
      opts.set(PathResolutionOption::RequireDirectory);
    }
    if ((open_flags & (GBX_OPEN_WRITE | GBX_OPEN_CREATE | GBX_OPEN_TRUNCATE | GBX_OPEN_APPEND)) !=
        0U) {
      opts.set(PathResolutionOption::WriteIntent);
    }
    if ((open_flags & GBX_OPEN_EXECUTE) != 0U) {
      opts.set(PathResolutionOption::ExecuteIntent);
    }
    return opts;
  }

 private:
  struct WalkState {
    foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> pending_path{};
    foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> logical_stack_path{};
    foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> full_target_logical_path{};
    foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> effective_path{};
    foundation::StaticString<GBX_VFS_MAX_NAME_BYTES - 1U> final_leaf_name{};
    foundation::ReferencePointer<VirtualNode> current_node{};
    foundation::ReferencePointer<Superblock> current_superblock{};
    GbxMountFlags effective_mount_flags{GBX_MOUNT_FLAG_NONE};
    std::size_t symlink_hops{0};
    bool restart_for_symlink{false};
  };

  [[nodiscard]] static constexpr bool is_valid_utf8_text(std::string_view text) noexcept {
    std::size_t pos = 0;
    while (pos < text.size()) {
      const auto decoded = foundation::utf8::decode_one(text.substr(pos));
      if (!decoded.valid || decoded.byte_length == 0) {
        return false;
      }
      pos += decoded.byte_length;
    }
    return true;
  }

  [[nodiscard]] static foundation::Status build_initial_absolute_buffer(
      std::string_view raw_path, std::string_view working_directory,
      foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U>& out_buffer) noexcept {
    if (raw_path.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (raw_path.size() >= GBX_VFS_MAX_PATH_BYTES) {
      return foundation::StatusCode::PathTooLong;
    }
    if (!is_valid_utf8_text(raw_path)) {
      return foundation::StatusCode::InvalidArgument;
    }
    for (char ch : raw_path) {
      if (ch == '\0') {
        return foundation::StatusCode::InvalidArgument;
      }
    }

    out_buffer.clear();
    if (raw_path.front() == '/') {
      if (!out_buffer.assign(raw_path)) {
        return foundation::StatusCode::PathTooLong;
      }
      return foundation::Status::ok();
    }

    if (working_directory.empty() || working_directory.front() != '/' ||
        !is_valid_utf8_text(working_directory)) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (!out_buffer.append(working_directory)) {
      return foundation::StatusCode::PathTooLong;
    }
    if (out_buffer.view().back() != '/') {
      if (!out_buffer.append_char('/')) {
        return foundation::StatusCode::PathTooLong;
      }
    }
    if (!out_buffer.append(raw_path)) {
      return foundation::StatusCode::PathTooLong;
    }
    return foundation::Status::ok();
  }

  // Enforces CapabilityEnforcer mask + scoped rules for a canonical path step.
  [[nodiscard]] static foundation::Status enforce_step_capabilities(
      std::string_view canonical_path, const process::CapabilityEnforcer& capabilities,
      bool is_final_target, PathResolutionOptions options) noexcept {
    const bool needs_write = is_final_target && options.has(PathResolutionOption::WriteIntent);
    const GbxCapabilityMask base_cap =
        needs_write ? (GBX_CAP_VFS_READ | GBX_CAP_VFS_WRITE) : GBX_CAP_VFS_READ;
    const std::uint8_t scope_access =
        needs_write ? static_cast<std::uint8_t>(GBX_CAP_SCOPE_ACCESS_READ | GBX_CAP_SCOPE_ACCESS_WRITE)
                    : static_cast<std::uint8_t>(GBX_CAP_SCOPE_ACCESS_READ);

    if (MountNamespace::is_path_prefix("/flash", canonical_path)) {
      const auto flash_st = capabilities.require(GBX_CAP_FLASH_SYSTEM);
      if (!flash_st.is_ok()) {
        return flash_st;
      }
    }

    if (MountNamespace::is_path_prefix("/dev", canonical_path) &&
        canonical_path.size() > std::string_view{"/dev"}.size()) {
      return capabilities.require_scoped(base_cap, GBX_SCOPE_DEVICE_NODE, canonical_path,
                                         scope_access);
    }

    // Root "/" and top-level mount anchors allow traversal when the caller possesses
    // GBX_CAP_VFS_READ; deeper subtrees verify scoped prefix!
    const bool is_single_segment_mount =
        (canonical_path == "/") ||
        (canonical_path.size() > 1U && canonical_path.find('/', 1U) == std::string_view::npos);
    if (is_single_segment_mount) {
      return capabilities.require(GBX_CAP_VFS_READ);
    }

    return capabilities.require_scoped(base_cap, GBX_SCOPE_VFS_PATH_PREFIX, canonical_path,
                                       scope_access);
  }

  // Splits `pending_path` into normalized lexical components (collapsing `.` and `..`), verifies
  // capabilities & Primary/Decoy profile isolation on every prefix, crosses mount points + union
  // directories physically, and splices symlinks iteratively up to `kMaxSymlinkHops`.
  [[nodiscard]] foundation::Status canonicalize_and_walk_iterative(
      WalkState& walk, const MountNamespace& mount_namespace,
      const process::CapabilityEnforcer& capabilities, const OperationCallerContext& caller,
      PathResolutionOptions options, bool stop_at_parent,
      foundation::MonotonicTime now) noexcept {
    // 1. Tokenize and collapse `.` and `..` on a fixed stack of string_views into `pending_path`.
    std::array<std::string_view, kMaxComponentDepth> segments{};
    std::size_t depth = 0;

    const std::string_view input = walk.pending_path.view();
    std::size_t cursor = 0;
    while (cursor < input.size()) {
      while (cursor < input.size() && input[cursor] == '/') {
        ++cursor;
      }
      if (cursor >= input.size()) {
        break;
      }
      const std::size_t start = cursor;
      while (cursor < input.size() && input[cursor] != '/') {
        ++cursor;
      }
      const std::string_view token = input.substr(start, cursor - start);
      if (token.size() >= GBX_VFS_MAX_NAME_BYTES) {
        return foundation::StatusCode::PathTooLong;
      }
      if (token == ".") {
        continue;
      }
      if (token == "..") {
        if (depth > 0) {
          --depth;
        }
        continue;
      }
      if (depth >= kMaxComponentDepth) {
        return foundation::StatusCode::PathTooLong;
      }
      segments[depth++] = token;
    }

    // 2. Build canonical logical path and verify per-component CapabilityEnforcer + Domain rules!
    foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> prefix_builder{};
    prefix_builder.assign("/");
    {
      const auto root_dom = mount_namespace.verify_domain_access("/", caller.security_domain_id);
      if (!root_dom.is_ok()) {
        return root_dom;
      }
      const auto root_cap =
          enforce_step_capabilities("/", capabilities, depth == 0, options);
      if (!root_cap.is_ok()) {
        return root_cap;
      }
    }

    for (std::size_t i = 0; i < depth; ++i) {
      if (prefix_builder.size() > 1U) {
        if (!prefix_builder.append_char('/')) {
          return foundation::StatusCode::PathTooLong;
        }
      }
      if (!prefix_builder.append(segments[i])) {
        return foundation::StatusCode::PathTooLong;
      }

      const bool is_last = (i + 1U == depth);
      const auto dom_st =
          mount_namespace.verify_domain_access(prefix_builder.view(), caller.security_domain_id);
      if (!dom_st.is_ok()) {
        return dom_st;
      }
      const auto cap_st =
          enforce_step_capabilities(prefix_builder.view(), capabilities, is_last, options);
      if (!cap_st.is_ok()) {
        return cap_st;
      }
    }

    walk.full_target_logical_path.assign(prefix_builder.view());

    std::size_t walk_depth = depth;
    if (stop_at_parent) {
      if (depth == 0) {
        return foundation::StatusCode::InvalidArgument;
      }
      walk.final_leaf_name.assign(segments[depth - 1U]);
      walk_depth = depth - 1U;

      // Recompute canonical logical parent path.
      walk.logical_stack_path.assign("/");
      for (std::size_t i = 0; i < walk_depth; ++i) {
        if (walk.logical_stack_path.size() > 1U) {
          (void)walk.logical_stack_path.append_char('/');
        }
        (void)walk.logical_stack_path.append(segments[i]);
      }
    } else {
      walk.logical_stack_path.assign(prefix_builder.view());
    }

    // 3. Apply generic security domain path translation (`translate_domain_isolated_path`).
    const auto initial_mount_probe =
        mount_namespace.match_longest_prefix(walk.logical_stack_path.view());
    bool mount_requests_isolation = false;
    if (initial_mount_probe.has_value() && initial_mount_probe->branch_count > 0) {
      mount_requests_isolation =
          (initial_mount_probe->branches[0].mount_flags & GBX_MOUNT_FLAG_DOMAIN_ISOLATED) != 0U;
    }

    const auto trans_st = mount_namespace.translate_domain_isolated_path(
        walk.logical_stack_path.view(), caller.security_domain_id, mount_requests_isolation,
        walk.effective_path);
    if (!trans_st.is_ok()) {
      return trans_st;
    }

    // 4. Locate deepest mounted union covering `walk.effective_path`.
    auto mount_match = mount_namespace.match_longest_prefix(walk.effective_path.view());
    if (!mount_match.has_value()) {
      return mount_match.error();
    }

    ResolvedMountMatch active_mount = std::move(mount_match.value());
    std::string_view remaining_within_mount =
        walk.effective_path.view().substr(active_mount.matched_prefix_bytes);
    while (!remaining_within_mount.empty() && remaining_within_mount.front() == '/') {
      remaining_within_mount.remove_prefix(1U);
    }

    // If `walk.effective_path` lands directly on the mount point itself:
    if (remaining_within_mount.empty()) {
      const UnionMountBranch* const chosen =
          select_root_branch(active_mount, stop_at_parent ||
                                               options.has(PathResolutionOption::WriteIntent));
      if (chosen == nullptr || !chosen->root_node) {
        return stop_at_parent ? foundation::Status{foundation::StatusCode::ReadOnlyFileSystem}
                              : foundation::Status{foundation::StatusCode::NotFound};
      }
      const auto usable = chosen->root_node->verify_usable();
      if (!usable.is_ok()) {
        return usable;
      }
      walk.current_node = chosen->root_node;
      walk.current_superblock = chosen->superblock;
      walk.effective_mount_flags = chosen->mount_flags;
      return foundation::Status::ok();
    }

    // 5. Walk remaining components inside the mounted filesystem (with union fallback at mount
    //    root, DirectoryEntryCache acceleration, downward mountpoint crossing, and symlink hops).
    std::array<std::string_view, kMaxComponentDepth> rel_parts{};
    std::size_t rel_count = 0;
    {
      std::size_t pos = 0;
      while (pos < remaining_within_mount.size()) {
        while (pos < remaining_within_mount.size() && remaining_within_mount[pos] == '/') {
          ++pos;
        }
        if (pos >= remaining_within_mount.size()) {
          break;
        }
        const std::size_t s = pos;
        while (pos < remaining_within_mount.size() && remaining_within_mount[pos] != '/') {
          ++pos;
        }
        if (rel_count >= kMaxComponentDepth) {
          return foundation::StatusCode::PathTooLong;
        }
        rel_parts[rel_count++] = remaining_within_mount.substr(s, pos - s);
      }
    }

    foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> traversed_effective{};
    traversed_effective.assign(active_mount.mount_point_path.view());

    foundation::ReferencePointer<VirtualNode> cur_dir{};
    foundation::ReferencePointer<Superblock> cur_sb{};
    GbxMountFlags cur_flags = GBX_MOUNT_FLAG_NONE;
    bool at_union_root = true;

    for (std::size_t idx = 0; idx < rel_count; ++idx) {
      const std::string_view comp = rel_parts[idx];
      const bool is_final_rel = (idx + 1U == rel_count);

      if (traversed_effective.size() > 1U) {
        (void)traversed_effective.append_char('/');
      }
      (void)traversed_effective.append(comp);

      foundation::ReferencePointer<VirtualNode> next_node{};
      foundation::ReferencePointer<Superblock> next_sb{};
      GbxMountFlags next_flags = cur_flags;

      if (at_union_root) {
        auto union_res = lookup_across_union_branches(active_mount, comp, caller, now);
        if (!union_res.has_value()) {
          return union_res.error();
        }
        next_node = std::move(union_res->node);
        next_sb = std::move(union_res->superblock);
        next_flags = union_res->mount_flags;
        at_union_root = false;
      } else {
        if (!cur_dir || !cur_dir->is_directory()) {
          return foundation::StatusCode::NotDirectory;
        }
        auto single_res = lookup_single_directory(*cur_dir, cur_sb.get(), comp, caller, now);
        if (!single_res.has_value()) {
          return single_res.error();
        }
        next_node = std::move(single_res.value());
        next_sb = cur_sb;
      }

      // Check downward mountpoint crossing if an exact sub-mount covers `traversed_effective`.
      ResolvedMountMatch crossed_mount{};
      if (mount_namespace.find_exact_mount(traversed_effective.view(), crossed_mount)) {
        const UnionMountBranch* const crossed_root = select_root_branch(
            crossed_mount, is_final_rel && (stop_at_parent ||
                                            options.has(PathResolutionOption::WriteIntent)));
        if (crossed_root != nullptr && crossed_root->root_node) {
          active_mount = std::move(crossed_mount);
          next_node = crossed_root->root_node;
          next_sb = crossed_root->superblock;
          next_flags = crossed_root->mount_flags;
          at_union_root = true;
        }
      }

      // Iterative symbolic link splice (bounded by kMaxSymlinkHops = 8).
      const bool should_follow_symlink =
          next_node->is_symbolic_link() &&
          (!is_final_rel || stop_at_parent ||
           !options.has(PathResolutionOption::NoFollowFinalSymlink));

      if (should_follow_symlink) {
        if (walk.symlink_hops >= kMaxSymlinkHops) {
          return foundation::StatusCode::SymbolicLinkLoop;
        }
        ++walk.symlink_hops;

        std::array<char, GBX_VFS_MAX_PATH_BYTES> link_buf{};
        const auto link_len_res = next_node->operations().readlink(
            *next_node, std::span<char>{link_buf.data(), link_buf.size() - 1U}, caller);
        if (!link_len_res.has_value()) {
          return link_len_res.error();
        }
        const std::size_t link_len = link_len_res.value();
        if (link_len == 0 || link_len >= GBX_VFS_MAX_PATH_BYTES) {
          return foundation::StatusCode::PathTooLong;
        }
        const std::string_view link_target{link_buf.data(), link_len};
        if (!is_valid_utf8_text(link_target)) {
          return foundation::StatusCode::InvalidArgument;
        }

        // Reconstruct new pending path:
        //   - Absolute link target: `<link_target>/<unconsumed_tail>`
        //   - Relative link target: `<parent_of_traversed>/<link_target>/<unconsumed_tail>`
        foundation::StaticString<GBX_VFS_MAX_PATH_BYTES - 1U> spliced{};
        if (link_target.front() == '/') {
          if (!spliced.assign(link_target)) {
            return foundation::StatusCode::PathTooLong;
          }
        } else {
          const std::string_view parent_prefix = parent_directory_view(traversed_effective.view());
          if (!spliced.assign(parent_prefix)) {
            return foundation::StatusCode::PathTooLong;
          }
          if (spliced.view().back() != '/' && !spliced.append_char('/')) {
            return foundation::StatusCode::PathTooLong;
          }
          if (!spliced.append(link_target)) {
            return foundation::StatusCode::PathTooLong;
          }
        }

        // Append remaining unvisited components (plus `final_leaf_name` if `stop_at_parent`).
        for (std::size_t rem_i = idx + 1U; rem_i < rel_count; ++rem_i) {
          if (spliced.view().back() != '/' && !spliced.append_char('/')) {
            return foundation::StatusCode::PathTooLong;
          }
          if (!spliced.append(rel_parts[rem_i])) {
            return foundation::StatusCode::PathTooLong;
          }
        }
        if (stop_at_parent) {
          if (spliced.view().back() != '/' && !spliced.append_char('/')) {
            return foundation::StatusCode::PathTooLong;
          }
          if (!spliced.append(walk.final_leaf_name.view())) {
            return foundation::StatusCode::PathTooLong;
          }
        }

        walk.pending_path.assign(spliced.view());
        walk.restart_for_symlink = true;
        return foundation::Status::ok();
      }

      cur_dir = std::move(next_node);
      cur_sb = std::move(next_sb);
      cur_flags = next_flags;
    }

    walk.current_node = std::move(cur_dir);
    walk.current_superblock = std::move(cur_sb);
    walk.effective_mount_flags = cur_flags;
    return foundation::Status::ok();
  }

  struct UnionComponentHit {
    foundation::ReferencePointer<VirtualNode> node{};
    foundation::ReferencePointer<Superblock> superblock{};
    GbxMountFlags mount_flags{GBX_MOUNT_FLAG_NONE};
  };

  [[nodiscard]] static const UnionMountBranch* select_root_branch(
      const ResolvedMountMatch& mount_match, bool require_create_writable) noexcept {
    if (mount_match.branch_count == 0) {
      return nullptr;
    }
    if (require_create_writable) {
      for (std::size_t i = 0; i < mount_match.branch_count; ++i) {
        const auto& br = mount_match.branches[i];
        if (br.create_target && (br.mount_flags & GBX_MOUNT_FLAG_READ_ONLY) == 0U &&
            br.root_node && !br.root_node->is_dead()) {
          return &br;
        }
      }
      for (std::size_t i = 0; i < mount_match.branch_count; ++i) {
        const auto& br = mount_match.branches[i];
        if ((br.mount_flags & GBX_MOUNT_FLAG_READ_ONLY) == 0U && br.root_node &&
            !br.root_node->is_dead()) {
          return &br;
        }
      }
      return &mount_match.branches[0];
    }

    for (std::size_t i = 0; i < mount_match.branch_count; ++i) {
      const auto& br = mount_match.branches[i];
      if (br.root_node && !br.root_node->is_dead()) {
        return &br;
      }
    }
    return &mount_match.branches[0];
  }

  [[nodiscard]] foundation::Expected<foundation::ReferencePointer<VirtualNode>>
  lookup_single_directory(VirtualNode& dir_node, const Superblock* sb,
                          std::string_view component_name, const OperationCallerContext& caller,
                          foundation::MonotonicTime now) noexcept {
    const GbxMediaGeneration gen =
        (sb != nullptr) ? sb->media_generation() : dir_node.media_generation();
    const auto usable = dir_node.verify_usable(gen);
    if (!usable.is_ok()) {
      return usable;
    }

    const DirectoryCacheLookupResult cached =
        cache_.lookup(dir_node.device_id(), dir_node.node_id(), component_name, gen, now);
    if (cached.hit_kind == DirectoryCacheHitKind::HitPositive && cached.node) {
      return cached.node;
    }
    if (cached.hit_kind == DirectoryCacheHitKind::HitNegativeNotFound) {
      return foundation::Status{foundation::StatusCode::NotFound};
    }

    auto driver_res = dir_node.operations().lookup(dir_node, component_name, caller);
    if (driver_res.has_value() && driver_res.value()) {
      cache_.insert_positive(dir_node.device_id(), dir_node.node_id(), component_name,
                             driver_res.value(), gen);
      return driver_res;
    }
    if (!driver_res.has_value() && driver_res.error().code() == foundation::StatusCode::NotFound) {
      cache_.insert_negative(dir_node.device_id(), dir_node.node_id(), component_name, gen);
    }
    return driver_res;
  }

  [[nodiscard]] foundation::Expected<UnionComponentHit> lookup_across_union_branches(
      const ResolvedMountMatch& union_mount, std::string_view component_name,
      const OperationCallerContext& caller, foundation::MonotonicTime now) noexcept {
    foundation::Status last_error{foundation::StatusCode::NotFound};

    for (std::size_t i = 0; i < union_mount.branch_count; ++i) {
      const UnionMountBranch& branch = union_mount.branches[i];
      if (!branch.root_node) {
        continue;
      }
      if (branch.root_node->is_dead()) {
        last_error = foundation::StatusCode::MediaRemoved;
        continue;
      }
      auto res = lookup_single_directory(*branch.root_node, branch.superblock.get(),
                                         component_name, caller, now);
      if (res.has_value() && res.value()) {
        UnionComponentHit hit{};
        hit.node = std::move(res.value());
        hit.superblock = branch.superblock;
        hit.mount_flags = branch.mount_flags;
        return hit;
      }
      if (!res.has_value() && res.error().code() != foundation::StatusCode::NotFound) {
        last_error = res.error();
      }
    }
    return last_error;
  }

  [[nodiscard]] static constexpr std::string_view parent_directory_view(
      std::string_view canonical_path) noexcept {
    if (canonical_path.size() <= 1U) {
      return "/";
    }
    const std::size_t slash = canonical_path.rfind('/');
    if (slash == 0 || slash == std::string_view::npos) {
      return "/";
    }
    return canonical_path.substr(0, slash);
  }

  DirectoryEntryCache<CacheCapacity>& cache_;
};

}  // namespace gbx::kernel::virtual_file_system

namespace gbx::kernel {
namespace filesystem = virtual_file_system;
}  // namespace gbx::kernel
