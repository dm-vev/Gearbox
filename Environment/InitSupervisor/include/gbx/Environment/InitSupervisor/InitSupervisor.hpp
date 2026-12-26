/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   InitSupervisor.hpp
 *
 * World1 init supervisor daemon bootstrapping environment services, monitoring
 * health heartbeats, enforcing restart backoff, and publishing readiness.
 *
 * Invariants:
 *   - Uses Layer 2 Api/ and Libraries/{Foundation,Coroutines} only.
 *   - Static service registry; deterministic dependency start ordering.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Application/ServiceCapability.hpp"
#include "gbx/Api/Ipc/Channel.hpp"
#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/RpcEndpoint.hpp"
#include "gbx/Api/Ipc/RpcServer.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Api/System/ProcessSpawner.hpp"
#include "gbx/Api/System/Thread.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/PathView.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::environment::init_supervisor {

struct SupervisedUnitIdTag {};
using SupervisedUnitId = foundation::StrongId<SupervisedUnitIdTag, std::uint16_t>;

enum class ServiceCriticality : std::uint8_t {
  EssentialBootCritical = 0U,
  RestartableSystemService = 1U,
  OnDemandUserService = 2U,
};

enum class JobPartitionKind : std::uint8_t {
  SystemServices = 0U,
  UserApplications = 1U,
};

enum class SupervisedUnitState : std::uint8_t {
  Configured = 0U,
  Spawning = 1U,
  RunningHealthy = 2U,
  BackoffScheduled = 3U,
  QuarantinedCrashLoop = 4U,
  StoppedCleanly = 5U,
};

enum class SupervisorUnitFlag : std::uint32_t {
  None = 0U,
  PinCore0Realtime = (1U << 0),
  IsolatedMountNamespace = (1U << 1),
  AutoStartOnBoot = (1U << 2),
  PassServiceDirectoryBootstrap = (1U << 3),
};

using SupervisorUnitFlags = foundation::Flags<SupervisorUnitFlag>;

[[nodiscard]] constexpr SupervisorUnitFlags operator|(SupervisorUnitFlag lhs,
                                                      SupervisorUnitFlag rhs) noexcept {
  return SupervisorUnitFlags{lhs} | SupervisorUnitFlags{rhs};
}

// Deterministic exponential backoff policy (`base * 2^attempt` capped at `max_delay`) with
// sliding-window crash-storm quarantine for non-critical World1 daemons.
struct ExponentialBackoffPolicy {
  foundation::Duration initial_delay{foundation::Duration::from_milliseconds(150)};
  foundation::Duration maximum_delay{foundation::Duration::from_seconds(30)};
  foundation::Duration healthy_uptime_reset_window{foundation::Duration::from_seconds(60)};
  std::uint16_t max_consecutive_restarts{6U};

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (initial_delay.nanoseconds() <= 0 || maximum_delay < initial_delay ||
        healthy_uptime_reset_window.nanoseconds() <= 0 || max_consecutive_restarts == 0U) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] constexpr foundation::Duration compute_delay_for_attempt(
      std::uint16_t attempt_index) const noexcept {
    const std::uint16_t clamped_shift = (attempt_index < 16U) ? attempt_index : 16U;
    const std::int64_t base_ms = initial_delay.milliseconds();
    const std::int64_t max_ms = maximum_delay.milliseconds();
    if (base_ms <= 0) {
      return initial_delay;
    }
    const std::uint64_t factor = 1ULL << clamped_shift;
    const std::uint64_t ubase = static_cast<std::uint64_t>(base_ms);
    if (ubase > (static_cast<std::uint64_t>(max_ms) / factor)) {
      return maximum_delay;
    }
    return foundation::Duration::from_milliseconds(static_cast<std::int64_t>(ubase * factor));
  }
};

// Parsed daemon specification from `/flash/config/services.cfg`.
// Line grammar (`#` comments, whitespace-trimmed, pipe-delimited):
//   `<service_name>|<gbx_path>|<psram_kib>|<criticality:essential|restartable|ondemand>|<core:0|1|any>[|<capabilities>[|<dir_scopes>]]`
// Optional directive lines attached to an already-declared service:
//   `@caps <service_name> <comma_separated_caps>`
//   `@scope <service_name> <comma_separated_scopes>`
struct SupervisedServiceEntry {
  static constexpr std::size_t kMaxUnitNameBytes = api::ipc::kMaxServiceNameBytes;
  static constexpr std::size_t kMaxBinaryPathBytes = 95U;
  static constexpr std::size_t kMaxDirectoryScopes = 4U;
  static constexpr std::uint32_t kDefaultPsramQuotaBytes = 192U * 1024U;
  static constexpr std::uint32_t kMaxSingleServicePsramQuotaBytes = 3840U * 1024U;

  SupervisedUnitId unit_id{};
  foundation::StaticString<kMaxUnitNameBytes> service_name{};
  foundation::StaticString<kMaxBinaryPathBytes> executable_path{};
  JobPartitionKind target_job{JobPartitionKind::SystemServices};
  ServiceCriticality criticality{ServiceCriticality::RestartableSystemService};
  api::system::CpuCoreAffinity core_affinity{api::system::CpuCoreAffinity::GeneralCore1};
  std::uint32_t psram_quota_bytes{kDefaultPsramQuotaBytes};
  api::system::ProcessCapabilityMask kernel_capabilities{
      api::system::ProcessCapability::EndpointBind |
      api::system::ProcessCapability::EndpointConnect |
      api::system::ProcessCapability::FileSystemRead};
  api::application::ServiceCapabilityMask service_capabilities{};
  std::array<api::system::PathScopeEntry, kMaxDirectoryScopes> directory_scopes{};
  std::uint8_t directory_scope_count{0U};
  SupervisorUnitFlags flags{SupervisorUnitFlag::AutoStartOnBoot |
                            SupervisorUnitFlag::PassServiceDirectoryBootstrap};

  [[nodiscard]] std::span<const api::system::PathScopeEntry> active_directory_scopes()
      const noexcept {
    return std::span<const api::system::PathScopeEntry>{directory_scopes.data(),
                                                        directory_scope_count};
  }

  [[nodiscard]] constexpr api::system::ProcessCapabilityMask combined_capability_mask()
      const noexcept {
    return service_capabilities.to_process_capability_mask(kernel_capabilities);
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (service_name.empty() || executable_path.empty() ||
        executable_path.view().front() != '/') {
      return foundation::StatusCode::InvalidArgument;
    }
    if (psram_quota_bytes < 16U * 1024U || psram_quota_bytes > kMaxSingleServicePsramQuotaBytes) {
      return foundation::StatusCode::OutOfRange;
    }
    return foundation::Status::ok();
  }
};

// Zero-heap line-oriented `/flash/config/services.cfg` parser.
class ServicesConfigParser {
 public:
  ServicesConfigParser() = delete;

  [[nodiscard]] static foundation::Expected<std::size_t> parse_document(
      std::string_view config_utf8,
      std::span<SupervisedServiceEntry> out_entries) noexcept {
    std::size_t parsed_count = 0U;
    std::size_t cursor = 0U;

    while (cursor < config_utf8.size()) {
      const std::size_t nl = config_utf8.find('\n', cursor);
      std::string_view line = (nl == std::string_view::npos)
                                  ? config_utf8.substr(cursor)
                                  : config_utf8.substr(cursor, nl - cursor);
      cursor = (nl == std::string_view::npos) ? config_utf8.size() : (nl + 1U);

      if (!line.empty() && line.back() == '\r') {
        line.remove_suffix(1U);
      }
      line = trim_spaces(line);
      if (line.empty() || line.front() == '#') {
        continue;
      }
      if (line.front() == '@') {
        const foundation::Status dir_st =
            apply_directive_line(line, out_entries.subspan(0U, parsed_count));
        if (!dir_st.is_ok()) {
          return foundation::unexpected(dir_st);
        }
        continue;
      }
      if (parsed_count >= out_entries.size()) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
      }

      auto entry_res = parse_single_line(
          line, SupervisedUnitId{static_cast<std::uint16_t>(parsed_count + 1U)});
      if (!entry_res.has_value()) {
        return foundation::unexpected(entry_res.error());
      }
      out_entries[parsed_count++] = entry_res.value();
    }
    return parsed_count;
  }

  [[nodiscard]] static foundation::Expected<SupervisedServiceEntry> parse_single_line(
      std::string_view line, SupervisedUnitId assigned_id = SupervisedUnitId{1U}) noexcept {
    std::array<std::string_view, 7U> fields{};
    std::size_t field_idx = 0U;
    std::size_t pos = 0U;
    while (pos <= line.size() && field_idx < fields.size()) {
      const std::size_t bar = line.find('|', pos);
      if (bar == std::string_view::npos) {
        fields[field_idx++] = trim_spaces(line.substr(pos));
        pos = line.size() + 1U;
        break;
      }
      fields[field_idx++] = trim_spaces(line.substr(pos, bar - pos));
      pos = bar + 1U;
    }
    if (field_idx < 5U || field_idx > 7U || pos <= line.size()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    SupervisedServiceEntry entry{};
    entry.unit_id = assigned_id;
    if (!entry.service_name.assign(fields[0]) || entry.service_name.size() != fields[0].size() ||
        !entry.executable_path.assign(fields[1]) ||
        entry.executable_path.size() != fields[1].size()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
    }

    std::uint32_t quota_kib = 0U;
    if (!parse_u32(fields[2], quota_kib) || quota_kib < 16U ||
        quota_kib > (SupervisedServiceEntry::kMaxSingleServicePsramQuotaBytes / 1024U)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    entry.psram_quota_bytes = quota_kib * 1024U;

    if (fields[3] == "essential") {
      entry.criticality = ServiceCriticality::EssentialBootCritical;
    } else if (fields[3] == "restartable") {
      entry.criticality = ServiceCriticality::RestartableSystemService;
    } else if (fields[3] == "ondemand") {
      entry.criticality = ServiceCriticality::OnDemandUserService;
      entry.flags.clear(SupervisorUnitFlag::AutoStartOnBoot);
    } else {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    if (fields[4] == "0" || fields[4] == "core0") {
      entry.core_affinity = api::system::CpuCoreAffinity::RealtimeCore0;
      entry.flags.set(SupervisorUnitFlag::PinCore0Realtime);
    } else if (fields[4] == "1" || fields[4] == "core1") {
      entry.core_affinity = api::system::CpuCoreAffinity::GeneralCore1;
    } else if (fields[4] == "any") {
      entry.core_affinity = api::system::CpuCoreAffinity::Any;
    } else {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    if (field_idx >= 6U && !fields[5].empty() && fields[5] != "default" && fields[5] != "-") {
      const foundation::Status cap_st = parse_capability_list(fields[5], entry);
      if (!cap_st.is_ok()) {
        return foundation::unexpected(cap_st);
      }
    }

    if (field_idx >= 7U && !fields[6].empty() && fields[6] != "-") {
      const foundation::Status scope_st = parse_directory_scope_list(fields[6], entry);
      if (!scope_st.is_ok()) {
        return foundation::unexpected(scope_st);
      }
    }

    const foundation::Status valid_st = entry.validate();
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    return entry;
  }

  [[nodiscard]] static foundation::Status apply_directive_line(
      std::string_view line, std::span<SupervisedServiceEntry> existing_entries) noexcept {
    if (line.empty() || line.front() != '@') {
      return foundation::StatusCode::MalformedPayload;
    }
    const std::size_t first_sp = find_whitespace(line, 0U);
    if (first_sp == std::string_view::npos) {
      return foundation::StatusCode::MalformedPayload;
    }
    const std::string_view directive = line.substr(0U, first_sp);
    const std::string_view rest = trim_spaces(line.substr(first_sp));
    const std::size_t second_sp = find_whitespace(rest, 0U);
    if (second_sp == std::string_view::npos) {
      return foundation::StatusCode::MalformedPayload;
    }
    const std::string_view target_service = rest.substr(0U, second_sp);
    const std::string_view argument = trim_spaces(rest.substr(second_sp));
    if (target_service.empty() || argument.empty()) {
      return foundation::StatusCode::MalformedPayload;
    }

    SupervisedServiceEntry* target = nullptr;
    for (SupervisedServiceEntry& entry : existing_entries) {
      if (entry.service_name.view() == target_service) {
        target = &entry;
        break;
      }
    }
    if (target == nullptr) {
      return foundation::StatusCode::NotFound;
    }
    if (directive == "@caps") {
      return parse_capability_list(argument, *target);
    }
    if (directive == "@scope" || directive == "@scopes") {
      return parse_directory_scope_list(argument, *target);
    }
    return foundation::StatusCode::MalformedPayload;
  }

  [[nodiscard]] static foundation::Status parse_capability_list(
      std::string_view cap_csv, SupervisedServiceEntry& target_entry) noexcept {
    std::size_t cursor = 0U;
    bool parsed_any = false;
    while (cursor < cap_csv.size()) {
      const std::size_t comma = cap_csv.find(',', cursor);
      const std::string_view tok = trim_spaces(
          (comma == std::string_view::npos) ? cap_csv.substr(cursor)
                                            : cap_csv.substr(cursor, comma - cursor));
      cursor = (comma == std::string_view::npos) ? cap_csv.size() : (comma + 1U);
      if (tok.empty()) {
        continue;
      }
      parsed_any = true;

      if (tok.size() > 2U && tok[0] == '0' && (tok[1] == 'x' || tok[1] == 'X')) {
        std::uint64_t raw_mask = 0ULL;
        if (!parse_hex_u64(tok.substr(2U), raw_mask)) {
          return foundation::StatusCode::MalformedPayload;
        }
        const std::uint64_t kernel_bits =
            raw_mask & (~api::application::kUserServiceCapabilityBitWindow);
        const std::uint64_t service_bits =
            raw_mask & api::application::kUserServiceCapabilityBitWindow;
        target_entry.kernel_capabilities |= api::system::ProcessCapabilityMask{kernel_bits};
        target_entry.service_capabilities |=
            api::application::ServiceCapabilityMask{service_bits};
        continue;
      }

      if (const auto svc_cap = api::application::parse_service_capability(tok);
          svc_cap.has_value()) {
        target_entry.service_capabilities |=
            api::application::ServiceCapabilityMask{svc_cap.value()};
        continue;
      }

      const auto kern_cap = parse_kernel_capability_slug(tok);
      if (!kern_cap.has_value()) {
        return foundation::StatusCode::MalformedPayload;
      }
      target_entry.kernel_capabilities |=
          api::system::ProcessCapabilityMask{kern_cap.value()};
    }
    return parsed_any ? foundation::Status::ok()
                      : foundation::Status{foundation::StatusCode::MalformedPayload};
  }

  [[nodiscard]] static foundation::Status parse_directory_scope_list(
      std::string_view scope_csv, SupervisedServiceEntry& target_entry) noexcept {
    std::size_t cursor = 0U;
    bool parsed_any = false;
    while (cursor < scope_csv.size()) {
      const std::size_t comma = scope_csv.find(',', cursor);
      std::string_view tok = trim_spaces(
          (comma == std::string_view::npos) ? scope_csv.substr(cursor)
                                            : scope_csv.substr(cursor, comma - cursor));
      cursor = (comma == std::string_view::npos) ? scope_csv.size() : (comma + 1U);
      if (tok.empty()) {
        continue;
      }
      parsed_any = true;

      api::system::PathScopeEntry scope{};
      scope.kind = api::system::ScopeTargetKind::FileSystemPathPrefix;
      scope.permissions = api::system::PathScopePermissions::read_only();

      if (tok.starts_with("rw:")) {
        scope.permissions = api::system::PathScopePermissions::read_write();
        tok.remove_prefix(3U);
      } else if (tok.starts_with("ro:")) {
        scope.permissions = api::system::PathScopePermissions::read_only();
        tok.remove_prefix(3U);
      } else if (tok.starts_with("dev:")) {
        scope.kind = api::system::ScopeTargetKind::DeviceNodePath;
        scope.permissions = api::system::PathScopePermissions::read_write();
        tok.remove_prefix(4U);
      } else if (tok.starts_with("bind:")) {
        scope.kind = api::system::ScopeTargetKind::EndpointNamePrefix;
        scope.permissions = api::system::PathScopePermissions{api::system::PathScopeAccess::Bind};
        tok.remove_prefix(5U);
      } else if (tok.starts_with("connect:")) {
        scope.kind = api::system::ScopeTargetKind::EndpointNamePrefix;
        scope.permissions =
            api::system::PathScopePermissions{api::system::PathScopeAccess::Connect};
        tok.remove_prefix(8U);
      }

      if (tok.empty()) {
        return foundation::StatusCode::MalformedPayload;
      }
      if (scope.kind == api::system::ScopeTargetKind::FileSystemPathPrefix ||
          scope.kind == api::system::ScopeTargetKind::DeviceNodePath) {
        const foundation::PathView pv{tok};
        if (!pv.is_absolute() || pv.has_dot_segments() || pv.has_invalid_characters()) {
          return foundation::StatusCode::CapabilityScopeViolation;
        }
        const foundation::Status norm_st = foundation::normalize_lexical_path(tok, scope.prefix);
        if (!norm_st.is_ok()) {
          return norm_st;
        }
      } else if (!scope.prefix.assign(tok) || scope.prefix.size() != tok.size()) {
        return foundation::StatusCode::PathTooLong;
      }

      if (target_entry.directory_scope_count >= SupervisedServiceEntry::kMaxDirectoryScopes) {
        return foundation::StatusCode::OutOfRange;
      }
      target_entry.directory_scopes[target_entry.directory_scope_count++] = scope;
    }
    return parsed_any ? foundation::Status::ok()
                      : foundation::Status{foundation::StatusCode::MalformedPayload};
  }

 private:
  [[nodiscard]] static constexpr std::size_t find_whitespace(std::string_view sv,
                                                             std::size_t start) noexcept {
    for (std::size_t i = start; i < sv.size(); ++i) {
      if (sv[i] == ' ' || sv[i] == '\t') {
        return i;
      }
    }
    return std::string_view::npos;
  }

  [[nodiscard]] static constexpr foundation::Optional<api::system::ProcessCapability>
  parse_kernel_capability_slug(std::string_view slug) noexcept {
    if (slug == "fs.read") {
      return api::system::ProcessCapability::FileSystemRead;
    }
    if (slug == "fs.write") {
      return api::system::ProcessCapability::FileSystemWrite;
    }
    if (slug == "fs.mount") {
      return api::system::ProcessCapability::FileSystemPrivateMount;
    }
    if (slug == "fs.resmgr") {
      return api::system::ProcessCapability::FileSystemResourceManager;
    }
    if (slug == "flash.sys") {
      return api::system::ProcessCapability::FlashSystemAccess;
    }
    if (slug == "ipc.bind") {
      return api::system::ProcessCapability::EndpointBind;
    }
    if (slug == "ipc.connect") {
      return api::system::ProcessCapability::EndpointConnect;
    }
    if (slug == "proc.spawn") {
      return api::system::ProcessCapability::ProcessSpawn;
    }
    if (slug == "proc.inspect") {
      return api::system::ProcessCapability::ProcessInspectAll;
    }
    if (slug == "mem.exec") {
      return api::system::ProcessCapability::MemoryMapExecutable;
    }
    if (slug == "mem.dma") {
      return api::system::ProcessCapability::MemoryPinDma;
    }
    if (slug == "hw.irq") {
      return api::system::ProcessCapability::HardwareInterruptBind;
    }
    if (slug == "hw.ctrl") {
      return api::system::ProcessCapability::HardwareDeviceControl;
    }
    if (slug == "clock.set") {
      return api::system::ProcessCapability::ClockSet;
    }
    if (slug == "sys.ctrl") {
      return api::system::ProcessCapability::SystemControl;
    }
    return foundation::kNullOpt;
  }

  [[nodiscard]] static constexpr bool parse_hex_u64(std::string_view hex_digits,
                                                    std::uint64_t& out_value) noexcept {
    if (hex_digits.empty() || hex_digits.size() > 16U) {
      return false;
    }
    std::uint64_t acc = 0ULL;
    for (const char ch : hex_digits) {
      std::uint64_t nibble = 0ULL;
      if (ch >= '0' && ch <= '9') {
        nibble = static_cast<std::uint64_t>(ch - '0');
      } else if (ch >= 'a' && ch <= 'f') {
        nibble = static_cast<std::uint64_t>(10 + (ch - 'a'));
      } else if (ch >= 'A' && ch <= 'F') {
        nibble = static_cast<std::uint64_t>(10 + (ch - 'A'));
      } else {
        return false;
      }
      acc = (acc << 4U) | nibble;
    }
    out_value = acc;
    return true;
  }

  [[nodiscard]] static constexpr std::string_view trim_spaces(std::string_view sv) noexcept {
    std::size_t start = 0U;
    while (start < sv.size() && (sv[start] == ' ' || sv[start] == '\t')) {
      ++start;
    }
    std::size_t end = sv.size();
    while (end > start && (sv[end - 1U] == ' ' || sv[end - 1U] == '\t')) {
      --end;
    }
    return sv.substr(start, end - start);
  }

  [[nodiscard]] static constexpr bool parse_u32(std::string_view sv,
                                                std::uint32_t& out_value) noexcept {
    if (sv.empty()) {
      return false;
    }
    std::uint64_t acc = 0ULL;
    for (const char ch : sv) {
      if (ch < '0' || ch > '9') {
        return false;
      }
      acc = (acc * 10ULL) + static_cast<std::uint64_t>(ch - '0');
      if (acc > 0xFFFFFFFFULL) {
        return false;
      }
    }
    out_value = static_cast<std::uint32_t>(acc);
    return true;
  }
};

struct SupervisedUnitStatus {
  SupervisedUnitId unit_id{};
  foundation::StaticString<api::ipc::kMaxServiceNameBytes> service_name{};
  SupervisedUnitState state{SupervisedUnitState::Configured};
  ServiceCriticality criticality{ServiceCriticality::RestartableSystemService};
  api::system::ProcessId active_process_id{};
  std::uint16_t consecutive_restart_count{0U};
  std::uint32_t total_spawn_count{0U};
  std::int32_t last_exit_code{0};
  foundation::MonotonicTime last_started_at{};
  foundation::Deadline next_restart_deadline{foundation::Deadline::infinite()};
};

struct SupervisorHealthSnapshot {
  api::system::JobId system_services_job_id{};
  api::system::JobId user_applications_job_id{};
  std::uint16_t configured_units{0U};
  std::uint16_t running_units{0U};
  std::uint16_t backoff_units{0U};
  std::uint16_t quarantined_units{0U};
  bool service_directory_mounted{false};
  bool event_bus_mounted{false};
};

class InitSupervisorConfig {
 public:
  static constexpr std::string_view kDefaultServicesConfigPath = "/flash/config/services.cfg";
  // 8 MB ESP32-S3 PSRAM budget: cap World1 Jobs at <= 6.5 MB combined (`2.75 MB + 3.75 MB`) so
  // World0 kernel pools, ST7789 framebuffers, and XIP caches retain >= 1.5 MB headroom.
  static constexpr std::uint32_t kMaxCombinedPsramCeilingBytes = 6656U * 1024U;
  static constexpr std::uint32_t kDefaultSystemJobPsramBytes = 2816U * 1024U;
  static constexpr std::uint32_t kDefaultUserJobPsramBytes = 3840U * 1024U;

  InitSupervisorConfig() noexcept {
    (void)config_path_.assign(kDefaultServicesConfigPath);
    const api::system::ProcessCapabilityMask system_kernel_ceiling =
        api::system::ProcessCapability::FileSystemRead |
        api::system::ProcessCapability::FileSystemWrite |
        api::system::ProcessCapability::FileSystemPrivateMount |
        api::system::ProcessCapability::FileSystemResourceManager |
        api::system::ProcessCapability::FlashSystemAccess |
        api::system::ProcessCapability::EndpointBind |
        api::system::ProcessCapability::EndpointConnect |
        api::system::ProcessCapability::ProcessSpawn |
        api::system::ProcessCapability::ProcessInspectAll |
        api::system::ProcessCapability::MemoryMapExecutable |
        api::system::ProcessCapability::MemoryPinDma |
        api::system::ProcessCapability::HardwareInterruptBind |
        api::system::ProcessCapability::HardwareDeviceControl |
        api::system::ProcessCapability::ClockSet |
        api::system::ProcessCapability::SystemControl;
    system_job_policy_.capability_ceiling =
        system_kernel_ceiling |
        api::system::ProcessCapabilityMask{api::application::kUserServiceCapabilityBitWindow};
    system_job_policy_.max_psram_bytes = kDefaultSystemJobPsramBytes;
    system_job_policy_.max_processes = 20U;
    system_job_policy_.max_threads = 64U;
    system_job_policy_.max_handles = 512U;
    system_job_policy_.out_of_memory_protected = true;

    const api::system::ProcessCapabilityMask user_kernel_ceiling =
        api::system::ProcessCapability::FileSystemRead |
        api::system::ProcessCapability::FileSystemWrite |
        api::system::ProcessCapability::EndpointConnect |
        api::system::ProcessCapability::MemoryMapExecutable;
    // User apps may request user-facing service capabilities via manifest grants, while
    // privileged system-only capabilities (`PackageAdmin`, `EmergencyWipe`) stay confined to
    // SystemServices daemons.
    const api::application::ServiceCapabilityMask user_service_ceiling =
        api::application::ServiceCapability::DisplayAccess |
        api::application::ServiceCapability::InputConsume |
        api::application::ServiceCapability::GlobalHotkeys |
        api::application::ServiceCapability::ClipboardAccess |
        api::application::ServiceCapability::NetworkClient |
        api::application::ServiceCapability::NetworkServer |
        api::application::ServiceCapability::WifiControl |
        api::application::ServiceCapability::MeshMessaging |
        api::application::ServiceCapability::MeshRadioAdmin |
        api::application::ServiceCapability::PowerWakeLock |
        api::application::ServiceCapability::ProfileControl |
        api::application::ServiceCapability::AudioPlayback |
        api::application::ServiceCapability::AudioCapture |
        api::application::ServiceCapability::GnssLocation |
        api::application::ServiceCapability::SerialHardware |
        api::application::ServiceCapability::UsbModeControl |
        api::application::ServiceCapability::VaultAccess |
        api::application::ServiceCapability::TotpGenerate |
        api::application::ServiceCapability::SshSign |
        api::application::ServiceCapability::SettingsWrite |
        api::application::ServiceCapability::NotificationPost |
        api::application::ServiceCapability::IntentDispatch |
        api::application::ServiceCapability::ExpansionBusHardware;
    user_job_policy_.capability_ceiling =
        user_service_ceiling.to_process_capability_mask(user_kernel_ceiling);
    user_job_policy_.max_psram_bytes = kDefaultUserJobPsramBytes;
    user_job_policy_.max_processes = 16U;
    user_job_policy_.max_threads = 48U;
    user_job_policy_.max_handles = 384U;
    user_job_policy_.out_of_memory_protected = false;
  }

  InitSupervisorConfig& with_services_config_path(std::string_view vfs_path) noexcept {
    (void)config_path_.assign(vfs_path);
    return *this;
  }

  constexpr InitSupervisorConfig& with_backoff_policy(
      const ExponentialBackoffPolicy& policy) noexcept {
    backoff_policy_ = policy;
    return *this;
  }

  constexpr InitSupervisorConfig& with_system_services_job_policy(
      const api::system::JobContainerPolicy& policy) noexcept {
    system_job_policy_ = policy;
    return *this;
  }

  constexpr InitSupervisorConfig& with_user_applications_job_policy(
      const api::system::JobContainerPolicy& policy) noexcept {
    user_job_policy_ = policy;
    return *this;
  }

  [[nodiscard]] std::string_view services_config_path() const noexcept {
    return config_path_.view();
  }
  [[nodiscard]] constexpr const ExponentialBackoffPolicy& backoff_policy() const noexcept {
    return backoff_policy_;
  }
  [[nodiscard]] constexpr const api::system::JobContainerPolicy& system_services_job_policy()
      const noexcept {
    return system_job_policy_;
  }
  [[nodiscard]] constexpr const api::system::JobContainerPolicy& user_applications_job_policy()
      const noexcept {
    return user_job_policy_;
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (config_path_.empty() || config_path_.view().front() != '/') {
      return foundation::StatusCode::InvalidArgument;
    }
    const std::uint64_t combined_psram =
        static_cast<std::uint64_t>(system_job_policy_.max_psram_bytes) +
        static_cast<std::uint64_t>(user_job_policy_.max_psram_bytes);
    if (combined_psram > kMaxCombinedPsramCeilingBytes) {
      return foundation::StatusCode::QuotaExceeded;
    }
    return backoff_policy_.validate();
  }

 private:
  foundation::StaticString<95U> config_path_{};
  ExponentialBackoffPolicy backoff_policy_{};
  api::system::JobContainerPolicy system_job_policy_{};
  api::system::JobContainerPolicy user_job_policy_{};
};

// PID 1 World1 InitSupervisor managing `/flash/config/services.cfg`, creating attenuated
// `SystemServices` and `UserApplications` Job containers, hosting/mounting `ServiceDirectory`
// and `EventBusClient`, and supervising non-critical daemon crashes with exponential backoff.
class InitSupervisor {
 public:
  static constexpr std::size_t kMaxSupervisedUnits = 24U;
  static constexpr std::size_t kMaxConfigFileBytes = 4096U;
  static constexpr std::string_view kServiceName = "gbx.env.init_supervisor";

  explicit InitSupervisor(const InitSupervisorConfig& config = InitSupervisorConfig{}) noexcept
      : config_(config), event_loop_(frame_pool_) {}

  InitSupervisor(const InitSupervisor&) = delete;
  InitSupervisor& operator=(const InitSupervisor&) = delete;
  ~InitSupervisor() noexcept = default;

  [[nodiscard]] api::system::EventLoop& event_loop() noexcept { return event_loop_; }
  [[nodiscard]] const InitSupervisorConfig& config() const noexcept { return config_; }

  [[nodiscard]] const api::system::JobContainer& system_services_job() const noexcept {
    return system_services_job_;
  }
  [[nodiscard]] const api::system::JobContainer& user_applications_job() const noexcept {
    return user_applications_job_;
  }

  // Loads `/flash/config/services.cfg` (or parses an injected config buffer in host tests).
  // Uses member staging storage so thread stack usage stays strictly < 1 KB on ESP32-S3.
  [[nodiscard]] foundation::Expected<std::size_t> load_services_configuration_from_text(
      std::string_view config_utf8) noexcept {
    const foundation::Status cfg_st = config_.validate();
    if (!cfg_st.is_ok()) {
      return foundation::unexpected(cfg_st);
    }
    const auto count_res =
        ServicesConfigParser::parse_document(config_utf8, parsed_entries_scratch_);
    if (!count_res.has_value()) {
      return foundation::unexpected(count_res.error());
    }
    unit_count_ = count_res.value();
    for (std::size_t idx = 0U; idx < unit_count_; ++idx) {
      units_[idx] = LiveUnitSlot{};
      units_[idx].spec = parsed_entries_scratch_[idx];
      units_[idx].status.unit_id = parsed_entries_scratch_[idx].unit_id;
      units_[idx].status.service_name = parsed_entries_scratch_[idx].service_name;
      units_[idx].status.criticality = parsed_entries_scratch_[idx].criticality;
      units_[idx].status.state = SupervisedUnitState::Configured;
    }
    return unit_count_;
  }

  [[nodiscard]] foundation::Expected<std::size_t> load_services_configuration_from_flash() noexcept {
    const auto parsed_path = api::storage::Path::parse_normalized(config_.services_config_path());
    if (!parsed_path.has_value()) {
      return foundation::unexpected(parsed_path.error());
    }
    auto cfg_file =
        api::storage::File::open(parsed_path.value(), api::storage::OpenOptions::read_only());
    if (!cfg_file.has_value()) {
      return foundation::unexpected(cfg_file.error());
    }
    std::size_t total_read = 0U;
    while (total_read < config_file_scratch_.size()) {
      const auto chunk = cfg_file.value().read(
          std::span<std::uint8_t>{config_file_scratch_.data() + total_read,
                                  config_file_scratch_.size() - total_read});
      if (!chunk.has_value()) {
        return foundation::unexpected(chunk.error());
      }
      if (chunk.value() == 0U) {
        break;
      }
      total_read += chunk.value();
    }
    const std::string_view text_view{reinterpret_cast<const char*>(config_file_scratch_.data()),
                                     total_read};
    return load_services_configuration_from_text(text_view);
  }

  // Initializes the isolated `SystemServices` and `UserApplications` Job containers, mounts
  // `ServiceDirectory` & `EventBus`, and spawns all `AutoStartOnBoot` daemons.
  [[nodiscard]] foundation::Status bootstrap_world1() noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_bootstrap_world1() noexcept {
    co_await event_loop_.schedule();
    co_return bootstrap_world1();
  }

  // Spawns (or respawns) a configured unit inside its assigned `SystemServices` or
  // `UserApplications` Job container via `api::system::ProcessSpawnBuilder`.
  [[nodiscard]] foundation::Expected<api::system::ProcessId> spawn_unit(
      SupervisedUnitId unit_id, foundation::MonotonicTime now) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<api::system::ProcessId>> async_spawn_unit(
      SupervisedUnitId unit_id, foundation::MonotonicTime now) noexcept {
    co_await event_loop_.schedule();
    co_return spawn_unit(unit_id, now);
  }

  // Evaluates a child process exit, computing exponential backoff or quarantine transitions
  // deterministically (testable standalone on Linux Host without live kernel processes).
  [[nodiscard]] foundation::Status record_child_exit(
      SupervisedUnitId unit_id, std::int32_t exit_code, foundation::MonotonicTime now) noexcept {
    LiveUnitSlot* slot = find_slot_mut(unit_id);
    if (slot == nullptr) {
      return foundation::StatusCode::NotFound;
    }

    slot->process = api::system::ProcessHandle{};
    slot->status.active_process_id = api::system::ProcessId::invalid();
    slot->status.last_exit_code = exit_code;

    if (exit_code == 0 &&
        slot->spec.criticality == ServiceCriticality::OnDemandUserService) {
      slot->status.state = SupervisedUnitState::StoppedCleanly;
      slot->status.consecutive_restart_count = 0U;
      slot->status.next_restart_deadline = foundation::Deadline::infinite();
      return foundation::Status::ok();
    }

    if (slot->spec.criticality == ServiceCriticality::EssentialBootCritical) {
      slot->status.state = SupervisedUnitState::QuarantinedCrashLoop;
      return foundation::StatusCode::ProcessFaulted;
    }

    const foundation::Duration uptime = now - slot->status.last_started_at;
    if (slot->status.last_started_at.nanoseconds() > 0ULL &&
        uptime >= config_.backoff_policy().healthy_uptime_reset_window) {
      slot->status.consecutive_restart_count = 0U;
    }

    if (slot->status.consecutive_restart_count >=
        config_.backoff_policy().max_consecutive_restarts) {
      slot->status.state = SupervisedUnitState::QuarantinedCrashLoop;
      slot->status.next_restart_deadline = foundation::Deadline::infinite();
      return foundation::StatusCode::WatchdogExpired;
    }

    const foundation::Duration backoff_delay =
        config_.backoff_policy().compute_delay_for_attempt(slot->status.consecutive_restart_count);
    ++slot->status.consecutive_restart_count;
    slot->status.state = SupervisedUnitState::BackoffScheduled;
    slot->status.next_restart_deadline = foundation::Deadline::after(now, backoff_delay);
    return foundation::Status::ok();
  }

  // Triggers any scheduled backoff restarts whose deadlines have expired at `now`.
  [[nodiscard]] foundation::Expected<std::size_t> poll_due_backoff_restarts(
      foundation::MonotonicTime now) noexcept {
    std::size_t restarted = 0U;
    for (std::size_t idx = 0U; idx < unit_count_; ++idx) {
      LiveUnitSlot& slot = units_[idx];
      if (slot.status.state == SupervisedUnitState::BackoffScheduled &&
          slot.status.next_restart_deadline.is_expired(now)) {
        const auto pid_res = spawn_unit(slot.status.unit_id, now);
        if (pid_res.has_value()) {
          ++restarted;
        }
      }
    }
    return restarted;
  }

  [[nodiscard]] foundation::Status clear_unit_quarantine(SupervisedUnitId unit_id) noexcept {
    LiveUnitSlot* slot = find_slot_mut(unit_id);
    if (slot == nullptr) {
      return foundation::StatusCode::NotFound;
    }
    slot->status.consecutive_restart_count = 0U;
    slot->status.next_restart_deadline = foundation::Deadline::infinite();
    if (slot->status.state == SupervisedUnitState::QuarantinedCrashLoop) {
      slot->status.state = SupervisedUnitState::Configured;
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Optional<SupervisedUnitStatus> inspect_unit(
      SupervisedUnitId unit_id) const noexcept {
    for (std::size_t idx = 0U; idx < unit_count_; ++idx) {
      if (units_[idx].status.unit_id == unit_id) {
        return units_[idx].status;
      }
    }
    return foundation::kNullOpt;
  }

  [[nodiscard]] SupervisorHealthSnapshot health_snapshot() const noexcept {
    SupervisorHealthSnapshot snap{};
    snap.system_services_job_id = system_services_job_.id();
    snap.user_applications_job_id = user_applications_job_.id();
    snap.configured_units = static_cast<std::uint16_t>(unit_count_);
    snap.service_directory_mounted = service_directory_.is_connected();
    snap.event_bus_mounted = event_bus_.is_connected();
    for (std::size_t idx = 0U; idx < unit_count_; ++idx) {
      switch (units_[idx].status.state) {
        case SupervisedUnitState::RunningHealthy:
        case SupervisedUnitState::Spawning:
          ++snap.running_units;
          break;
        case SupervisedUnitState::BackoffScheduled:
          ++snap.backoff_units;
          break;
        case SupervisedUnitState::QuarantinedCrashLoop:
          ++snap.quarantined_units;
          break;
        case SupervisedUnitState::Configured:
        case SupervisedUnitState::StoppedCleanly:
          break;
      }
    }
    return snap;
  }

  [[nodiscard]] coroutines::Task<foundation::Status> run_supervisor_loop() noexcept;

 private:
  struct LiveUnitSlot {
    SupervisedServiceEntry spec{};
    SupervisedUnitStatus status{};
    api::system::ProcessHandle process{};
    api::ipc::Channel lifecycle_channel{};
  };

  [[nodiscard]] LiveUnitSlot* find_slot_mut(SupervisedUnitId unit_id) noexcept {
    for (std::size_t idx = 0U; idx < unit_count_; ++idx) {
      if (units_[idx].status.unit_id == unit_id) {
        return &units_[idx];
      }
    }
    return nullptr;
  }

  InitSupervisorConfig config_{};
  coroutines::CoroutineFramePool<128U, 32U, 256U, 16U, 512U, 8U> frame_pool_{};
  api::system::EventLoop event_loop_;

  api::system::JobContainer system_services_job_{};
  api::system::JobContainer user_applications_job_{};
  api::ipc::ServiceDirectory service_directory_{};
  api::ipc::ServiceRegistrationLease registration_lease_{};
  api::ipc::EventBusClient event_bus_{};

  std::array<LiveUnitSlot, kMaxSupervisedUnits> units_{};
  std::size_t unit_count_{0U};
  std::array<SupervisedServiceEntry, kMaxSupervisedUnits> parsed_entries_scratch_{};
  std::array<std::uint8_t, kMaxConfigFileBytes> config_file_scratch_{};
};

static_assert(InitSupervisorConfig::kDefaultSystemJobPsramBytes +
                  InitSupervisorConfig::kDefaultUserJobPsramBytes <=
              InitSupervisorConfig::kMaxCombinedPsramCeilingBytes);
static_assert(14U * SupervisedServiceEntry::kDefaultPsramQuotaBytes <=
              InitSupervisorConfig::kDefaultSystemJobPsramBytes);
static_assert(ExponentialBackoffPolicy{}
                  .compute_delay_for_attempt(0U)
                  .milliseconds() == 150);
static_assert(ExponentialBackoffPolicy{}
                  .compute_delay_for_attempt(3U)
                  .milliseconds() == 1200);

}  // namespace gbx::environment::init_supervisor
