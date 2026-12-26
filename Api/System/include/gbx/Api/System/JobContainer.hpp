/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   JobContainer.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for job container.
 * Primary types: JobIdTag, SecurityDomainId, ProcessCapability, ProcessCapabilityMask.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstdint>
#include <utility>

#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::system {

struct JobIdTag {};
using JobId = foundation::StrongId<JobIdTag, std::uint32_t>;

// Opaque numeric security domain stamped by the kernel on Processes, MountNamespaces, and IPC
// headers. Domain `0` represents core system services; non-zero values isolate user profiles.
class SecurityDomainId {
 public:
  constexpr SecurityDomainId() noexcept = default;
  constexpr explicit SecurityDomainId(std::uint32_t raw_domain) noexcept : raw_(raw_domain) {}

  [[nodiscard]] static constexpr SecurityDomainId system_domain() noexcept {
    return SecurityDomainId{0U};
  }

  [[nodiscard]] static constexpr SecurityDomainId default_user_domain() noexcept {
    return SecurityDomainId{1U};
  }

  [[nodiscard]] constexpr std::uint32_t raw() const noexcept { return raw_; }
  [[nodiscard]] constexpr bool is_system_domain() const noexcept { return raw_ == 0U; }
  [[nodiscard]] constexpr auto operator<=>(const SecurityDomainId&) const noexcept = default;

 private:
  std::uint32_t raw_{1U};
};

// 64-bit capability flags enforced monotonically across Jobs and Processes.
// Bits [0..31] authorize pure kernel mechanisms; bits [32..63] carry user-space service tokens.
enum class ProcessCapability : std::uint64_t {
  None = 0ULL,
  FileSystemRead = (1ULL << 0),
  FileSystemWrite = (1ULL << 1),
  FileSystemPrivateMount = (1ULL << 2),
  FileSystemResourceManager = (1ULL << 3),
  FlashSystemAccess = (1ULL << 4),
  EndpointBind = (1ULL << 5),
  EndpointConnect = (1ULL << 6),
  ProcessSpawn = (1ULL << 7),
  ProcessInspectAll = (1ULL << 8),
  ProcessDebug = (1ULL << 9),
  JobManage = (1ULL << 10),
  MemoryMapExecutable = (1ULL << 11),
  MemoryPinDma = (1ULL << 12),
  HardwareInterruptBind = (1ULL << 13),
  HardwareDeviceControl = (1ULL << 14),
  ClockSet = (1ULL << 15),
  SystemControl = (1ULL << 16),
};

class ProcessCapabilityMask : public foundation::Flags<ProcessCapability> {
 public:
  using Base = foundation::Flags<ProcessCapability>;
  using Base::Base;

  constexpr ProcessCapabilityMask() noexcept = default;
  constexpr ProcessCapabilityMask(Base base_flags) noexcept : Base(base_flags) {}

  [[nodiscard]] static constexpr ProcessCapabilityMask user_service_bit(
      std::uint8_t service_bit_index) noexcept {
    if (service_bit_index >= 32U) {
      return ProcessCapabilityMask{};
    }
    return ProcessCapabilityMask{1ULL << (32U + service_bit_index)};
  }

  [[nodiscard]] constexpr ProcessCapabilityMask operator|(
      ProcessCapabilityMask rhs) const noexcept {
    return ProcessCapabilityMask{static_cast<Base>(*this) | static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr ProcessCapabilityMask operator&(
      ProcessCapabilityMask rhs) const noexcept {
    return ProcessCapabilityMask{static_cast<Base>(*this) & static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr ProcessCapabilityMask operator~() const noexcept {
    return ProcessCapabilityMask{~static_cast<Base>(*this)};
  }

  constexpr ProcessCapabilityMask& operator|=(ProcessCapabilityMask rhs) noexcept {
    static_cast<Base&>(*this) |= static_cast<Base>(rhs);
    return *this;
  }

  constexpr ProcessCapabilityMask& operator&=(ProcessCapabilityMask rhs) noexcept {
    static_cast<Base&>(*this) &= static_cast<Base>(rhs);
    return *this;
  }

  [[nodiscard]] constexpr bool operator==(const ProcessCapabilityMask&) const noexcept = default;
};

[[nodiscard]] constexpr ProcessCapabilityMask operator|(ProcessCapability lhs,
                                                        ProcessCapability rhs) noexcept {
  return ProcessCapabilityMask{lhs} | ProcessCapabilityMask{rhs};
}

struct JobContainerPolicy {
  ProcessCapabilityMask capability_ceiling{};
  std::uint32_t max_psram_bytes{0};
  std::uint16_t max_processes{1};
  std::uint16_t max_threads{8};
  std::uint16_t max_handles{64};
  bool out_of_memory_protected{false};
};

// Runtime telemetry and policy snapshot queried via `GBX_SYSCALL_JOB_INFO`.
struct JobContainerSnapshot {
  JobId job_id{};
  JobId parent_job_id{};
  JobContainerPolicy policy{};
  std::uint32_t active_process_count{0};
  std::uint32_t child_job_count{0};
  std::uint32_t aggregate_psram_used_bytes{0};
};

// Move-only RAII handle to an attenuated hierarchical Job container (`ObjectKind::Job`)
// bounding capabilities, PSRAM quotas, OOM protection, and exception handling for child Processes.
class JobContainer {
 public:
  JobContainer() noexcept = default;
  JobContainer(DescriptorHandle job_handle, JobId job_id) noexcept
      : handle_(std::move(job_handle)), id_(job_id) {}

  JobContainer(const JobContainer&) = delete;
  JobContainer& operator=(const JobContainer&) = delete;

  JobContainer(JobContainer&& other) noexcept
      : handle_(std::move(other.handle_)),
        id_(std::exchange(other.id_, JobId::invalid())) {}

  JobContainer& operator=(JobContainer&& other) noexcept {
    if (this != &other) {
      handle_ = std::move(other.handle_);
      id_ = std::exchange(other.id_, JobId::invalid());
    }
    return *this;
  }

  ~JobContainer() noexcept = default;

  [[nodiscard]] static foundation::Expected<JobContainer> create_child_job(
      const JobContainerPolicy& policy,
      BorrowedHandle parent_job = BorrowedHandle::invalid()) noexcept;

  [[nodiscard]] bool is_valid() const noexcept { return handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] JobId id() const noexcept { return id_; }
  [[nodiscard]] BorrowedHandle handle() const noexcept { return handle_.borrow(); }
  [[nodiscard]] DescriptorHandle release_handle() noexcept {
    id_ = JobId::invalid();
    return std::move(handle_);
  }

  // Monotonically tightens capability and resource ceilings (`GBX_SYSCALL_JOB_SET_POLICY`).
  [[nodiscard]] foundation::Status update_policy(const JobContainerPolicy& policy) const noexcept;

  // Queries current Job policy, containment counts, and PSRAM usage (`GBX_SYSCALL_JOB_INFO`).
  [[nodiscard]] foundation::Expected<JobContainerSnapshot> inspect_job() const noexcept;

  // Binds an IPC Channel receiving `ProcessExceptionReport` messages for unhandled child faults.
  [[nodiscard]] foundation::Status bind_exception_channel(
      BorrowedHandle exception_channel) const noexcept;

  // Recursively terminates all Processes and child Jobs inside this containment tree.
  [[nodiscard]] foundation::Status kill_all(std::int32_t exit_code = -1) const noexcept;

 private:
  DescriptorHandle handle_{};
  JobId id_{};
};

}  // namespace gbx::api::system
