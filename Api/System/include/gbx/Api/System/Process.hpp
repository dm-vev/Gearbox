/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   Process.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for process.
 * Primary types: EventLoop, ProcessIdTag, ProcessExecutionState, StartupHandleSlot.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/JobContainer.hpp"
#include "gbx/Api/System/Thread.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::system {

class EventLoop;

struct ProcessIdTag {};
using ProcessId = foundation::StrongId<ProcessIdTag, std::uint32_t>;

enum class ProcessExecutionState : std::uint8_t {
  Created = 0,
  Starting = 1,
  Active = 2,
  Background = 3,
  Suspending = 4,
  SuspendedCheckpointed = 5,
  Resuming = 6,
  Exiting = 7,
  Zombie = 8,
  Faulted = 9,
};

// Well-known startup handle table slots populated by `ProcessSpawnBuilder::inherit_handle`.
enum class StartupHandleSlot : std::uint16_t {
  BootstrapChannel = 0,
  StandardInput = 1,
  StandardOutput = 2,
  StandardError = 3,
  WorkingDirectory = 4,
  MountNamespace = 5,
  UserDefinedBase = 16,
};

// Pure kernel execution lifecycle directives (`GbxLifecycleEventKind` in `ProcessLifecycle.h`).
enum class ProcessLifecycleDirective : std::uint16_t {
  ExecutionResumed = 1,
  ExecutionThrottled = 2,
  RequestSuspendCheckpoint = 3,
  RequestGracefulTermination = 4,
  MemoryPressureChanged = 5,
};

struct ProcessLifecycleEvent {
  ProcessLifecycleDirective directive{ProcessLifecycleDirective::ExecutionResumed};
  std::uint16_t flags{0};
  foundation::Deadline response_deadline{foundation::Deadline::infinite()};
  std::uint32_t parameter0{0};  // e.g. MemoryPressureLevel or target reclaim bytes
  std::uint32_t parameter1{0};
};

// Portable fault classification matching `GbxFaultReason` (`Kernel/Abi/Core/CrashReport.h`).
enum class FaultReason : std::uint32_t {
  Unknown = 0,
  MemoryProtectionViolation = 1,
  IllegalInstruction = 2,
  BusOrAccessError = 3,
  UnalignedAccess = 4,
  ArithmeticError = 5,
  StackOverflow = 6,
  WatchdogTimeout = 7,
  AssertionPanic = 8,
};

// Hierarchical exception delivery scope and resolution disposition (`Debugging.h`).
enum class ExceptionScope : std::uint8_t {
  Thread = 1,
  Process = 2,
  Job = 3,
};

enum class ExceptionDisposition : std::uint8_t {
  PassToNextScope = 0,
  ResumeThread = 1,
  TerminateProcess = 2,
};

// Portable crash minidump snapshot matching `GbxCrashMinidump` (`CrashReport.h`).
struct CrashMinidumpSnapshot {
  static constexpr std::uint32_t kMinidumpMagic = 0x48535243U;  // "CRSH"
  static constexpr std::size_t kMaxProcessNameBytes = 31;
  static constexpr std::size_t kMaxBacktraceDepth = 16;
  static constexpr std::size_t kMaxArchRegisterBytes = 128;

  ProcessId process_id{};
  ThreadId thread_id{};
  FaultReason reason{FaultReason::Unknown};
  std::uint32_t core_id{0};
  foundation::MonotonicTime timestamp{};
  std::uint64_t instruction_pointer{0};
  std::uint64_t stack_pointer{0};
  std::uint64_t fault_address{0};
  foundation::StaticString<kMaxProcessNameBytes> process_name{};
  std::uint32_t backtrace_depth{0};
  std::array<std::uint64_t, kMaxBacktraceDepth> backtrace_addresses{};
  std::uint32_t architecture_tag{0};
  std::uint32_t arch_register_size{0};
  std::array<std::uint8_t, kMaxArchRegisterBytes> arch_register_bytes{};

  [[nodiscard]] std::span<const std::uint64_t> active_backtrace() const noexcept {
    const std::size_t depth =
        (backtrace_depth <= kMaxBacktraceDepth) ? backtrace_depth : kMaxBacktraceDepth;
    return std::span<const std::uint64_t>{backtrace_addresses.data(), depth};
  }
};

// Structured exception message received over a bound Process or Job exception channel.
struct ProcessExceptionReport {
  ExceptionScope delivered_scope{ExceptionScope::Process};
  DescriptorHandle exception_token{};
  CrashMinidumpSnapshot minidump{};
};

// Deterministic suspend-to-SD checkpoint section classifications (`Checkpoint.h`).
enum class CheckpointSectionKind : std::uint16_t {
  AppState = 1,
  UiNavigation = 2,
  OpenHandles = 3,
  CoroutineState = 4,
  TimerState = 5,
  MemorySummary = 6,
  Custom = 100,
};

struct CheckpointSectionDescriptor {
  CheckpointSectionKind kind{CheckpointSectionKind::AppState};
  std::uint16_t flags{0};
  std::span<const std::uint8_t> payload{};
};

struct CheckpointValidationSummary {
  foundation::Status validation_status{foundation::Status::ok()};
  std::uint64_t saved_package_hash64{0};
  foundation::MonotonicTime saved_at{};
  std::uint32_t total_payload_bytes{0};
  std::uint16_t section_count{0};
  bool abi_compatible{false};
  bool integrity_verified{false};
};

struct ProcessSecurityIdentity {
  std::uint32_t principal_id{0};
  SecurityDomainId security_domain{SecurityDomainId::default_user_domain()};
  std::uint8_t trust_tier{0};
  std::uint16_t flags{0};
  std::uint64_t package_hash64{0};
};

struct ProcessResourceQuotas {
  std::uint32_t max_user_heap_bytes{0};
  std::uint32_t max_mapped_memory_bytes{0};
  std::uint32_t max_pinned_dma_bytes{0};
  std::uint32_t max_ipc_queued_bytes{0};
  std::uint16_t max_handles{0};
  std::uint16_t max_open_files{0};
  std::uint16_t max_threads{0};
  std::uint16_t cpu_bandwidth_permille{1000};
};

struct ProcessIoCounters {
  foundation::Duration cpu_active_time{foundation::Duration::zero()};
  std::uint64_t dma_bytes_transferred{0};
  std::uint64_t file_system_bytes_read{0};
  std::uint64_t file_system_bytes_written{0};
  std::uint64_t ipc_messages_sent{0};
  std::uint64_t ipc_bytes_transferred{0};
  std::uint32_t page_fault_count{0};
  std::uint32_t context_switch_count{0};
};

struct ProcessSnapshot {
  static constexpr std::size_t kMaxImageIdentifierBytes = 31;

  ProcessId process_id{};
  JobId parent_job_id{};
  SecurityDomainId security_domain{SecurityDomainId::default_user_domain()};
  ProcessExecutionState state{ProcessExecutionState::Created};
  bool is_privileged_daemon{false};
  std::uint16_t thread_count{0};
  std::uint32_t psram_used_bytes{0};
  std::uint32_t psram_quota_bytes{0};
  std::uint32_t handle_count{0};
  std::int32_t exit_code{0};
  foundation::MonotonicTime start_time{};
  foundation::MonotonicTime last_active_time{};
  foundation::StaticString<kMaxImageIdentifierBytes> image_identifier{};
};

// Move-only RAII handle referencing a live, checkpointed, or exited Process (`ObjectKind::Process`).
class ProcessHandle {
 public:
  ProcessHandle() noexcept = default;
  ProcessHandle(DescriptorHandle owned_handle, ProcessId assigned_id) noexcept
      : handle_(std::move(owned_handle)), id_(assigned_id) {}

  ProcessHandle(const ProcessHandle&) = delete;
  ProcessHandle& operator=(const ProcessHandle&) = delete;

  ProcessHandle(ProcessHandle&& other) noexcept
      : handle_(std::move(other.handle_)),
        id_(std::exchange(other.id_, ProcessId::invalid())) {}

  ProcessHandle& operator=(ProcessHandle&& other) noexcept {
    if (this != &other) {
      handle_ = std::move(other.handle_);
      id_ = std::exchange(other.id_, ProcessId::invalid());
    }
    return *this;
  }

  ~ProcessHandle() noexcept = default;

  [[nodiscard]] bool is_valid() const noexcept { return handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] ProcessId id() const noexcept { return id_; }
  [[nodiscard]] BorrowedHandle handle() const noexcept { return handle_.borrow(); }
  [[nodiscard]] DescriptorHandle release_handle() noexcept { return std::move(handle_); }

  [[nodiscard]] foundation::Expected<ProcessSnapshot> snapshot() const noexcept;
  [[nodiscard]] foundation::Expected<ProcessResourceQuotas> quotas() const noexcept;
  [[nodiscard]] foundation::Expected<ProcessIoCounters> io_counters() const noexcept;
  [[nodiscard]] foundation::Expected<ProcessSecurityIdentity> security_identity() const noexcept;

  // Enqueues a lifecycle directive (`GBX_SYSCALL_PROCESS_LIFECYCLE_CMD`).
  [[nodiscard]] foundation::Status send_lifecycle_directive(
      const ProcessLifecycleEvent& directive) const noexcept;

  // Binds an IPC Channel receiving `ProcessExceptionReport` packets on unhandled thread faults
  // (`GBX_SYSCALL_PROCESS_SET_EXCEPTION_CHANNEL`).
  [[nodiscard]] foundation::Status bind_exception_channel(
      BorrowedHandle exception_channel) const noexcept;

  // Resolves a suspended faulted thread using its delivered `exception_token`
  // (`GBX_SYSCALL_PROCESS_EXCEPTION_RESOLVE`).
  [[nodiscard]] static foundation::Status resolve_exception(
      DescriptorHandle exception_token, ExceptionDisposition disposition) noexcept;

  // Debugger / crash-inspector remote address-space access (`ProcessCapability::ProcessDebug`).
  [[nodiscard]] foundation::Expected<std::size_t> read_memory(
      std::uintptr_t remote_virtual_address, std::span<std::uint8_t> destination) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> write_memory(
      std::uintptr_t remote_virtual_address, std::span<const std::uint8_t> source) const noexcept;

  // Initiates deterministic suspend-to-SD checkpointing (`GBX_SYSCALL_PROCESS_CHECKPOINT_SUSPEND`).
  [[nodiscard]] foundation::Status request_checkpoint_suspend(
      foundation::Duration grace_timeout =
          foundation::Duration::from_milliseconds(250)) const noexcept;

  // Validates `/sd/sys/state/<app_id>.chk` and transitions a suspended process back into execution
  // (`GBX_SYSCALL_PROCESS_CHECKPOINT_RESUME`).
  [[nodiscard]] foundation::Expected<CheckpointValidationSummary> resume_from_checkpoint(
      bool enter_foreground = true, bool discard_consumed_checkpoint = true) const noexcept;

  // Deletes a persisted `/sd/sys/state/<app_id>.chk` image (`GBX_SYSCALL_PROCESS_CHECKPOINT_DISCARD`).
  [[nodiscard]] static foundation::Status discard_saved_checkpoint(
      std::string_view app_identifier) noexcept;

  [[nodiscard]] foundation::Status kill(std::int32_t exit_code = -1) const noexcept;

  // Waits for `WaitSignal::ChildExited` on the process handle and returns its exit status code.
  [[nodiscard]] foundation::Expected<std::int32_t> wait_for_exit(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-blocking C++20 coroutine exit wait registered directly on `event_loop` (`-fno-rtti`).
  [[nodiscard]] coroutines::Task<foundation::Expected<std::int32_t>> async_wait_for_exit(
      EventLoop& event_loop,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::int32_t>> async_wait_for_exit(
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr) const noexcept;

 private:
  DescriptorHandle handle_{};
  ProcessId id_{};
};

// Static interface inspecting, checkpointing, and controlling the calling World1 process.
class CurrentProcess {
 public:
  CurrentProcess() = delete;

  [[nodiscard]] static ProcessId id() noexcept;
  [[nodiscard]] static JobId job_id() noexcept;
  [[nodiscard]] static SecurityDomainId security_domain() noexcept;
  [[nodiscard]] static foundation::Expected<ProcessSecurityIdentity> security_identity() noexcept;

  // Returns the unforgeable bootstrap IPC channel handle injected into slot 0 at process startup.
  [[nodiscard]] static BorrowedHandle bootstrap_handle() noexcept;

  // Queries any startup handle transferred into `slot` by `ProcessSpawnBuilder::inherit_handle`.
  [[nodiscard]] static BorrowedHandle startup_handle(StartupHandleSlot slot) noexcept;
  [[nodiscard]] static BorrowedHandle startup_handle_raw(std::uint16_t raw_slot) noexcept;

  [[nodiscard]] static foundation::Expected<ProcessResourceQuotas> quotas() noexcept;
  [[nodiscard]] static foundation::Expected<ProcessIoCounters> io_counters() noexcept;
  [[nodiscard]] static foundation::Expected<ProcessSnapshot> snapshot() noexcept;

  // Non-blocking dequeue of the next pending kernel `ProcessLifecycleEvent`
  // (`ExecutionResumed`, `ExecutionThrottled`, `RequestSuspendCheckpoint`, `MemoryPressureChanged`).
  [[nodiscard]] static foundation::Expected<foundation::Optional<ProcessLifecycleEvent>>
  poll_lifecycle_event() noexcept;

  // Atomically commits serialized state sections to `/sd/sys/state/<app_id>.chk` and yields
  // the process PSRAM arena during suspend (`GBX_SYSCALL_PROCESS_CHECKPOINT_COMMIT`).
  [[nodiscard]] static foundation::Expected<std::size_t> commit_checkpoint(
      std::span<const CheckpointSectionDescriptor> sections) noexcept;

  // Reads and CRC-verifies a saved checkpoint section during `SpawnBehaviorFlag::ResumeFromCheckpoint`
  // (`GBX_SYSCALL_PROCESS_CHECKPOINT_READ_SECTION`).
  [[nodiscard]] static foundation::Expected<std::size_t> read_checkpoint_section(
      CheckpointSectionKind section_kind, std::span<std::uint8_t> out_payload) noexcept;

  // Writes active process snapshots visible to the caller's security domain into `out_processes`.
  [[nodiscard]] static foundation::Expected<std::size_t> enumerate_processes(
      std::span<ProcessSnapshot> out_processes) noexcept;

  [[noreturn]] static void exit(std::int32_t exit_code) noexcept;
};

}  // namespace gbx::api::system
