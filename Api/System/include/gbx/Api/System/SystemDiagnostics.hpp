/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   SystemDiagnostics.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for system diagnostics.
 * Primary types: LogLevel, TraceCategory, TracePhase, SystemSleepDepth.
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

#include "gbx/Api/System/JobContainer.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Api/System/Thread.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::system {

// Structured severity levels for the lock-free kernel diagnostic ring buffer.
enum class LogLevel : std::uint8_t {
  Trace = 0,
  Debug = 1,
  Info = 2,
  Warning = 3,
  Error = 4,
  Critical = 5,
};

enum class TraceCategory : std::uint16_t {
  Scheduler = 1,
  Interrupt = 2,
  SystemCall = 3,
  InterProcessMessaging = 4,
  MemoryManagement = 5,
  FileSystem = 6,
  SpiBusArbiter = 7,
  RadioSubsystem = 8,
  PowerManagement = 9,
  UserApplication = 100,
};

enum class TracePhase : std::uint8_t {
  Instant = 0,
  Begin = 1,
  End = 2,
  Counter = 3,
};

// Low-power SoC sleep states requested by user-space power policy managers.
enum class SystemSleepDepth : std::uint8_t {
  TicklessIdle = 0,         // Per-core `WAITI` until next hardware timer or interrupt
  LightSleepRetainRam = 1,  // Full SRAM + PSRAM retention; wakes on GPIO/Keyboard/LoRa/RTC
  DeepSleepRtcWake = 2,     // Powers down main SoC domains; retains RTC slow memory & wake pins
};

enum class BootSlotId : std::uint8_t {
  SlotA = 0,
  SlotB = 1,
  Recovery = 2,
};

enum class SystemRebootMode : std::uint8_t {
  Normal = 0,
  RecoveryPartition = 1,
  SwitchOtaSlot = 2,
  PowerOff = 3,
};

struct DiagnosticLogEntry {
  static constexpr std::size_t kMaxSubsystemBytes = 15;
  static constexpr std::size_t kMaxMessageBytes = 95;

  foundation::MonotonicTime timestamp{};
  std::uint32_t sequence_number{0};
  ProcessId source_process_id{};
  LogLevel level{LogLevel::Info};
  std::uint8_t cpu_core_id{0};
  foundation::StaticString<kMaxSubsystemBytes> subsystem{};
  foundation::StaticString<kMaxMessageBytes> message{};
};

struct DiagnosticTraceRecord {
  foundation::MonotonicTime timestamp{};
  TraceCategory category{TraceCategory::UserApplication};
  TracePhase phase{TracePhase::Instant};
  std::uint8_t cpu_core_id{0};
  std::uint32_t event_id{0};
  ThreadId thread_id{};
  std::uint32_t argument0{0};
  std::uint64_t argument1{0};
};

// Capability or scope denial record drained from the kernel security audit ring buffer
// (`GBX_SYSCALL_SECURITY_AUDIT_READ` / `GbxSecurityAuditRecord` in `SecurityIdentity.h`).
struct SecurityAuditEntry {
  static constexpr std::size_t kMaxTargetResourceBytes = 47;

  foundation::MonotonicTime timestamp{};
  ProcessId process_id{};
  std::uint32_t principal_id{0};
  SecurityDomainId security_domain{SecurityDomainId::default_user_domain()};
  std::uint8_t denied_scope_kind{0};
  std::uint16_t syscall_number{0};
  ProcessCapabilityMask missing_capability{};
  foundation::StaticString<kMaxTargetResourceBytes> target_resource{};
};

struct HardwareBoardSummary {
  static constexpr std::size_t kMaxBoardNameBytes = 31;

  std::uint16_t kernel_abi_major{1};
  std::uint16_t kernel_abi_minor{0};
  std::uint32_t cpu_core_count{2};
  std::uint32_t cpu_frequency_mhz{240};
  std::uint32_t sram_total_bytes{0};
  std::uint32_t psram_total_bytes{0};
  std::uint32_t flash_total_bytes{0};
  std::uint32_t mmu_page_size_bytes{65536};
  std::uint16_t display_width{320};
  std::uint16_t display_height{240};
  foundation::StaticString<kMaxBoardNameBytes> board_name{};
};

// Real-time World0 SRAM slab, 64 KB PSRAM frame pool, and Flash XIP LRU cache telemetry.
struct KernelMemoryTelemetry {
  std::uint32_t sram_free_bytes{0};
  std::uint32_t sram_slab_used_bytes{0};
  std::uint32_t psram_total_frames{0};
  std::uint32_t psram_free_frames{0};
  std::uint32_t flash_xip_total_slots{0};
  std::uint32_t flash_xip_used_slots{0};
  std::uint32_t flash_xip_cache_hits{0};
  std::uint32_t flash_xip_cache_misses{0};

  [[nodiscard]] constexpr std::uint32_t psram_used_frames() const noexcept {
    return (psram_total_frames >= psram_free_frames) ? (psram_total_frames - psram_free_frames)
                                                     : 0U;
  }

  [[nodiscard]] constexpr std::uint64_t psram_free_bytes(
      std::uint32_t page_size_bytes = 65536U) const noexcept {
    return static_cast<std::uint64_t>(psram_free_frames) * page_size_bytes;
  }

  [[nodiscard]] constexpr std::uint32_t flash_xip_hit_rate_permille() const noexcept {
    const std::uint64_t total_lookups =
        static_cast<std::uint64_t>(flash_xip_cache_hits) + flash_xip_cache_misses;
    if (total_lookups == 0ULL) {
      return 1000U;
    }
    return static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(flash_xip_cache_hits) * 1000ULL) / total_lookups);
  }
};

// Per-core scheduler utilization, interrupt load, and tickless light-sleep residency counters.
struct CpuCoreTelemetry {
  std::uint32_t core_id{0};
  foundation::Duration idle_time{foundation::Duration::zero()};
  foundation::Duration active_time{foundation::Duration::zero()};
  std::uint64_t context_switches{0};
  std::uint64_t interrupt_count{0};
  std::uint64_t light_sleep_entries{0};

  [[nodiscard]] constexpr std::uint32_t active_utilization_permille() const noexcept {
    const std::int64_t active_ns = active_time.nanoseconds();
    const std::int64_t idle_ns = idle_time.nanoseconds();
    if (active_ns <= 0 || idle_ns < 0) {
      return 0U;
    }
    const std::uint64_t total_ns =
        static_cast<std::uint64_t>(active_ns) + static_cast<std::uint64_t>(idle_ns);
    if (total_ns == 0ULL) {
      return 0U;
    }
    return static_cast<std::uint32_t>((static_cast<std::uint64_t>(active_ns) * 1000ULL) /
                                      total_ns);
  }
};

// Bootloader A/B OTA partition health and rollback status.
struct BootSlotHealth {
  BootSlotId running_slot{BootSlotId::SlotA};
  BootSlotId next_boot_slot{BootSlotId::SlotA};
  bool pending_confirmation{false};
  std::uint8_t failed_boot_count{0};
  std::uint8_t max_boot_retries{3};
  std::uint32_t running_kernel_crc32{0};
  std::uint32_t standby_kernel_crc32{0};

  [[nodiscard]] constexpr bool is_healthy_confirmed() const noexcept {
    return !pending_confirmation && failed_boot_count == 0U;
  }
};

// Static user-space client for kernel logs, binary trace points, security audit records,
// memory/CPU telemetry, A/B OTA boot confirmation, low-power sleep transitions, and hardware RNG.
class SystemDiagnostics {
 public:
  SystemDiagnostics() = delete;

  [[nodiscard]] static foundation::Status write_log(LogLevel level, std::string_view subsystem,
                                                    std::string_view message) noexcept;

  [[nodiscard]] static foundation::Expected<std::size_t> read_logs(
      std::span<DiagnosticLogEntry> out_entries,
      std::uint32_t min_sequence_number = 0U) noexcept;

  [[nodiscard]] static foundation::Status emit_trace(
      TraceCategory category, TracePhase phase, std::uint32_t event_id,
      std::uint32_t argument0 = 0U, std::uint64_t argument1 = 0ULL) noexcept;

  [[nodiscard]] static foundation::Expected<std::size_t> read_traces(
      std::span<DiagnosticTraceRecord> out_records) noexcept;

  // Drains capability and path-scope denial records from the kernel security audit ring
  // (`GBX_SYSCALL_SECURITY_AUDIT_READ`).
  [[nodiscard]] static foundation::Expected<std::size_t> read_security_audit_records(
      std::span<SecurityAuditEntry> out_records) noexcept;

  [[nodiscard]] static foundation::Expected<HardwareBoardSummary> hardware_summary() noexcept;

  [[nodiscard]] static foundation::Expected<KernelMemoryTelemetry> memory_telemetry() noexcept;

  [[nodiscard]] static foundation::Expected<CpuCoreTelemetry> core_telemetry(
      std::uint32_t core_id) noexcept;

  [[nodiscard]] static foundation::Expected<BootSlotHealth> boot_slot_health() noexcept;

  // Marks the active A/B OTA kernel slot healthy so the bootloader clears rollback watchdogs.
  [[nodiscard]] static foundation::Status confirm_ota_boot_slot() noexcept;

  // Requests SoC sleep transition (requires `ProcessCapability::SystemControl`).
  [[nodiscard]] static foundation::Status enter_sleep(
      SystemSleepDepth sleep_depth,
      foundation::Duration max_duration = foundation::Duration::infinite()) noexcept;

  // Requests clean kernel reboot, OTA slot switch, recovery boot, or power-off.
  [[nodiscard]] static foundation::Status request_reboot(
      SystemRebootMode mode = SystemRebootMode::Normal) noexcept;

  // Fills `out_entropy` directly from the ESP32-S3 hardware true random number generator.
  [[nodiscard]] static foundation::Status fill_hardware_entropy(
      std::span<std::uint8_t> out_entropy) noexcept;

  [[nodiscard]] static foundation::Status fill_hardware_entropy(
      std::span<std::byte> out_entropy) noexcept {
    return fill_hardware_entropy(
        std::span<std::uint8_t>{reinterpret_cast<std::uint8_t*>(out_entropy.data()),
                                out_entropy.size()});
  }
};

// Zero-overhead RAII profiler scope emitting paired `Begin` and `End` kernel trace events.
class ScopedTraceZone {
 public:
  ScopedTraceZone(TraceCategory category, std::uint32_t event_id, std::uint32_t argument0 = 0U,
                  std::uint64_t argument1 = 0ULL) noexcept
      : category_(category), event_id_(event_id), argument0_(argument0), argument1_(argument1) {
    (void)SystemDiagnostics::emit_trace(category_, TracePhase::Begin, event_id_, argument0_,
                                        argument1_);
  }

  ScopedTraceZone(const ScopedTraceZone&) = delete;
  ScopedTraceZone& operator=(const ScopedTraceZone&) = delete;
  ScopedTraceZone(ScopedTraceZone&&) = delete;
  ScopedTraceZone& operator=(ScopedTraceZone&&) = delete;

  ~ScopedTraceZone() noexcept {
    (void)SystemDiagnostics::emit_trace(category_, TracePhase::End, event_id_, argument0_,
                                        argument1_);
  }

 private:
  TraceCategory category_;
  std::uint32_t event_id_;
  std::uint32_t argument0_;
  std::uint64_t argument1_;
};

}  // namespace gbx::api::system
