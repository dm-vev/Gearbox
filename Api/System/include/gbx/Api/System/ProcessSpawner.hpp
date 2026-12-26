/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   ProcessSpawner.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for process spawner.
 * Primary types: PathScopeAccess, PathScopePermissions, ScopeTargetKind, PathScopeEntry.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/JobContainer.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Api/System/Thread.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/FixedVector.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/PathView.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::system {

enum class PathScopeAccess : std::uint32_t {
  None = 0U,
  Read = (1U << 0),
  Write = (1U << 1),
  Connect = (1U << 2),
  Bind = (1U << 3),
};

class PathScopePermissions : public foundation::Flags<PathScopeAccess> {
 public:
  using Base = foundation::Flags<PathScopeAccess>;
  using Base::Base;

  constexpr PathScopePermissions() noexcept = default;
  constexpr PathScopePermissions(Base base_flags) noexcept : Base(base_flags) {}

  static constexpr PathScopeAccess None = PathScopeAccess::None;
  static constexpr PathScopeAccess Read = PathScopeAccess::Read;
  static constexpr PathScopeAccess Write = PathScopeAccess::Write;
  static constexpr PathScopeAccess Connect = PathScopeAccess::Connect;
  static constexpr PathScopeAccess Bind = PathScopeAccess::Bind;

  [[nodiscard]] static constexpr PathScopePermissions read_only() noexcept {
    return PathScopePermissions{PathScopeAccess::Read};
  }

  [[nodiscard]] static constexpr PathScopePermissions read_write() noexcept {
    return PathScopePermissions{PathScopeAccess::Read} |
           PathScopePermissions{PathScopeAccess::Write};
  }

  [[nodiscard]] constexpr PathScopePermissions operator|(PathScopePermissions rhs) const noexcept {
    return PathScopePermissions{static_cast<Base>(*this) | static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr PathScopePermissions operator&(PathScopePermissions rhs) const noexcept {
    return PathScopePermissions{static_cast<Base>(*this) & static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr bool operator==(const PathScopePermissions&) const noexcept = default;
};

[[nodiscard]] constexpr PathScopePermissions operator|(PathScopeAccess lhs,
                                                       PathScopeAccess rhs) noexcept {
  return PathScopePermissions{lhs} | PathScopePermissions{rhs};
}

enum class ScopeTargetKind : std::uint8_t {
  FileSystemPathPrefix = 1,
  EndpointNamePrefix = 2,
  DeviceNodePath = 3,
  UserDefinedScope = 4,
};

struct PathScopeEntry {
  static constexpr std::size_t kMaxPatternBytes = 59;  // Matches `char pattern[60]` in GbxCapabilityRule

  ScopeTargetKind kind{ScopeTargetKind::FileSystemPathPrefix};
  PathScopePermissions permissions{PathScopePermissions::read_only()};
  foundation::StaticString<kMaxPatternBytes> prefix{};
};

struct InheritedHandleSpec {
  BorrowedHandle source_handle{};
  HandleRights attenuated_rights{HandleRights::same_rights()};
  std::uint16_t target_slot{static_cast<std::uint16_t>(StartupHandleSlot::UserDefinedBase)};
};

enum class SpawnBehaviorFlag : std::uint32_t {
  None = 0U,
  StartSuspended = (1U << 0),
  ResumeFromCheckpoint = (1U << 1),
  IsolatedMountNamespace = (1U << 2),
};

using SpawnBehaviorFlags = foundation::Flags<SpawnBehaviorFlag>;

[[nodiscard]] constexpr SpawnBehaviorFlags operator|(SpawnBehaviorFlag lhs,
                                                     SpawnBehaviorFlag rhs) noexcept {
  return SpawnBehaviorFlags{lhs} | SpawnBehaviorFlags{rhs};
}

// RAII handles and identifiers returned on successful `.gbx` process launch.
// `main_thread` wraps the spawned main kernel thread (`GbxProcessSpawnResult::main_thread_handle`),
// allowing callers to configure EDF scheduling, affinity, watchdogs, or resume suspended launches.
struct SpawnedProcess {
  ProcessHandle process{};
  Thread main_thread{};
  ProcessId process_id{};
  ThreadId main_thread_id{};

  [[nodiscard]] bool is_valid() const noexcept {
    return process.is_valid() && main_thread.is_valid();
  }
};

// Deterministic zero-heap fluent builder for launching `.gbx` packages inside attenuated
// Job containers with canonicalized 255-byte UTF-8/Cyrillic VFS paths and explicit handle transfer.
class ProcessSpawnBuilder {
 public:
  static constexpr std::size_t kMaxPathBytes = 255;  // Matches GBX_VFS_MAX_PATH_BYTES (256 w/ NUL)
  static constexpr std::size_t kMaxArgumentBytes = 63;
  static constexpr std::size_t kMaxArguments = 16;
  static constexpr std::size_t kMaxEnvironmentVariables = 16;
  static constexpr std::size_t kMaxPathScopes = 16;
  static constexpr std::size_t kMaxInheritedHandles = 8;

  ProcessSpawnBuilder() noexcept { working_directory_.assign("/"); }

  ProcessSpawnBuilder(const ProcessSpawnBuilder&) = delete;
  ProcessSpawnBuilder& operator=(const ProcessSpawnBuilder&) = delete;

  // Sets and lexically normalizes the `.gbx` executable VFS path (rejecting relative or `..` paths).
  ProcessSpawnBuilder& set_executable_path(std::string_view executable_path) noexcept {
    const foundation::PathView view{executable_path};
    if (!view.is_absolute() || view.has_dot_segments() || view.has_invalid_characters()) {
      record_error(foundation::StatusCode::InvalidArgument);
      return *this;
    }
    const foundation::Status norm_st =
        foundation::normalize_lexical_path(executable_path, executable_path_);
    if (!norm_st.is_ok()) {
      record_error(norm_st);
    }
    return *this;
  }

  ProcessSpawnBuilder& set_executable_file_handle(BorrowedHandle package_file) noexcept {
    if (!package_file.is_valid()) {
      record_error(foundation::StatusCode::InvalidHandle);
      return *this;
    }
    package_file_handle_ = package_file;
    return *this;
  }

  ProcessSpawnBuilder& set_working_directory(std::string_view directory_path) noexcept {
    const foundation::PathView view{directory_path};
    if (!view.is_absolute() || view.has_dot_segments() || view.has_invalid_characters()) {
      record_error(foundation::StatusCode::InvalidArgument);
      return *this;
    }
    const foundation::Status norm_st =
        foundation::normalize_lexical_path(directory_path, working_directory_);
    if (!norm_st.is_ok()) {
      record_error(norm_st);
    }
    return *this;
  }

  ProcessSpawnBuilder& set_target_job(BorrowedHandle job_handle) noexcept {
    target_job_handle_ = job_handle;
    return *this;
  }

  ProcessSpawnBuilder& set_target_job(const JobContainer& job) noexcept {
    target_job_handle_ = job.handle();
    return *this;
  }

  ProcessSpawnBuilder& set_security_domain(SecurityDomainId domain_id) noexcept {
    security_domain_ = domain_id;
    has_explicit_security_domain_ = true;
    return *this;
  }

  ProcessSpawnBuilder& set_memory_quota(std::uint32_t max_psram_bytes) noexcept {
    memory_quota_bytes_ = max_psram_bytes;
    return *this;
  }

  ProcessSpawnBuilder& grant_capability_mask(ProcessCapabilityMask capability_mask) noexcept {
    capability_mask_ = capability_mask;
    return *this;
  }

  ProcessSpawnBuilder& grant_capability_mask(std::uint64_t raw_capability_bits) noexcept {
    capability_mask_ = ProcessCapabilityMask{raw_capability_bits};
    return *this;
  }

  // Adds a normalized VFS or endpoint prefix scope rule to the child's capability profile.
  ProcessSpawnBuilder& add_path_scope(
      std::string_view path_prefix,
      PathScopePermissions permissions = PathScopePermissions::read_only(),
      ScopeTargetKind scope_kind = ScopeTargetKind::FileSystemPathPrefix) noexcept {
    if (path_prefix.empty()) {
      record_error(foundation::StatusCode::InvalidArgument);
      return *this;
    }

    PathScopeEntry rule{};
    rule.kind = scope_kind;
    rule.permissions = permissions;

    if (scope_kind == ScopeTargetKind::FileSystemPathPrefix ||
        scope_kind == ScopeTargetKind::DeviceNodePath) {
      const foundation::PathView view{path_prefix};
      if (!view.is_absolute() || view.has_dot_segments() || view.has_invalid_characters()) {
        record_error(foundation::StatusCode::CapabilityScopeViolation);
        return *this;
      }
      const foundation::Status norm_st =
          foundation::normalize_lexical_path(path_prefix, rule.prefix);
      if (!norm_st.is_ok()) {
        record_error(norm_st);
        return *this;
      }
    } else {
      if (!rule.prefix.assign(path_prefix)) {
        record_error(foundation::StatusCode::PathTooLong);
        return *this;
      }
    }

    if (!path_scopes_.push_back(rule)) {
      record_error(foundation::StatusCode::OutOfRange);
    }
    return *this;
  }

  // Transfers an attenuated duplicate of `source_handle` into `target_slot` of the child process.
  ProcessSpawnBuilder& inherit_handle(
      BorrowedHandle source_handle, std::uint16_t target_slot,
      HandleRights attenuated_rights = HandleRights::same_rights()) noexcept {
    if (!source_handle.is_valid()) {
      record_error(foundation::StatusCode::InvalidHandle);
      return *this;
    }
    for (std::size_t idx = 0; idx < inherited_handles_.size(); ++idx) {
      if (inherited_handles_[idx].target_slot == target_slot) {
        record_error(foundation::StatusCode::AlreadyExists);
        return *this;
      }
    }
    if (!inherited_handles_.push_back(
            InheritedHandleSpec{source_handle, attenuated_rights, target_slot})) {
      record_error(foundation::StatusCode::TooManyHandles);
    }
    return *this;
  }

  ProcessSpawnBuilder& inherit_handle(
      BorrowedHandle source_handle, StartupHandleSlot target_slot,
      HandleRights attenuated_rights = HandleRights::same_rights()) noexcept {
    return inherit_handle(source_handle, static_cast<std::uint16_t>(target_slot),
                          attenuated_rights);
  }

  ProcessSpawnBuilder& add_argument(std::string_view argument_text) noexcept {
    foundation::StaticString<kMaxArgumentBytes> entry{};
    if (!entry.assign(argument_text)) {
      record_error(foundation::StatusCode::BufferTooSmall);
      return *this;
    }
    if (!arguments_.push_back(entry)) {
      record_error(foundation::StatusCode::OutOfRange);
    }
    return *this;
  }

  ProcessSpawnBuilder& add_environment_variable(std::string_view key,
                                                std::string_view value) noexcept {
    if (key.empty() || key.find('=') != std::string_view::npos) {
      record_error(foundation::StatusCode::InvalidArgument);
      return *this;
    }
    foundation::StaticString<kMaxArgumentBytes> combined{};
    if (!combined.assign(key) || !combined.append_char('=') || !combined.append(value)) {
      record_error(foundation::StatusCode::BufferTooSmall);
      return *this;
    }
    if (!environment_variables_.push_back(combined)) {
      record_error(foundation::StatusCode::OutOfRange);
    }
    return *this;
  }

  ProcessSpawnBuilder& set_spawn_flags(SpawnBehaviorFlags flags) noexcept {
    spawn_flags_ = flags;
    return *this;
  }

  [[nodiscard]] std::string_view executable_path() const noexcept {
    return executable_path_.view();
  }
  [[nodiscard]] std::string_view working_directory() const noexcept {
    return working_directory_.view();
  }
  [[nodiscard]] SecurityDomainId security_domain() const noexcept { return security_domain_; }
  [[nodiscard]] bool has_explicit_security_domain() const noexcept {
    return has_explicit_security_domain_;
  }
  [[nodiscard]] std::uint32_t memory_quota_bytes() const noexcept { return memory_quota_bytes_; }
  [[nodiscard]] ProcessCapabilityMask capability_mask() const noexcept { return capability_mask_; }
  [[nodiscard]] SpawnBehaviorFlags spawn_flags() const noexcept { return spawn_flags_; }
  [[nodiscard]] BorrowedHandle target_job_handle() const noexcept { return target_job_handle_; }
  [[nodiscard]] BorrowedHandle executable_file_handle() const noexcept {
    return package_file_handle_;
  }

  [[nodiscard]] std::span<const PathScopeEntry> path_scopes() const noexcept {
    return std::span<const PathScopeEntry>{path_scopes_.data(), path_scopes_.size()};
  }

  [[nodiscard]] std::span<const InheritedHandleSpec> inherited_handles() const noexcept {
    return std::span<const InheritedHandleSpec>{inherited_handles_.data(),
                                                inherited_handles_.size()};
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (!deferred_error_.is_ok()) {
      return deferred_error_;
    }
    if (executable_path_.empty() && !package_file_handle_.is_valid()) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }

  // Validates builder invariants, creates an attenuated Job container when memory/domain/scope
  // constraints are configured, and invokes the ProcessSpawn Call Gate.
  [[nodiscard]] foundation::Expected<SpawnedProcess> spawn() const noexcept;

 private:
  void record_error(foundation::Status err) noexcept {
    if (deferred_error_.is_ok() && !err.is_ok()) {
      deferred_error_ = err;
    }
  }

  foundation::StaticString<kMaxPathBytes> executable_path_{};
  foundation::StaticString<kMaxPathBytes> working_directory_{};
  BorrowedHandle target_job_handle_{};
  BorrowedHandle package_file_handle_{};
  SecurityDomainId security_domain_{SecurityDomainId::default_user_domain()};
  bool has_explicit_security_domain_{false};
  std::uint32_t memory_quota_bytes_{0};
  ProcessCapabilityMask capability_mask_{};
  SpawnBehaviorFlags spawn_flags_{};
  foundation::FixedVector<PathScopeEntry, kMaxPathScopes> path_scopes_{};
  foundation::FixedVector<InheritedHandleSpec, kMaxInheritedHandles> inherited_handles_{};
  foundation::FixedVector<foundation::StaticString<kMaxArgumentBytes>, kMaxArguments> arguments_{};
  foundation::FixedVector<foundation::StaticString<kMaxArgumentBytes>, kMaxEnvironmentVariables>
      environment_variables_{};
  foundation::Status deferred_error_{foundation::Status::ok()};
};

static_assert(ProcessSpawnBuilder::kMaxPathBytes + 1U == 256U);

}  // namespace gbx::api::system
