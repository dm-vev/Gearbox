/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiApplication
 * File:   TaskDirectoryClient.hpp
 *
 * Layer 2 application lifecycle, manifest, settings, and runtime API header for task directory client.
 * Primary types: TaskResidency, TaskClosePolicy, TaskDirectoryEntry, TaskDirectoryClient.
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
#include <utility>

#include "gbx/Api/Application/LocaleCatalog.hpp"
#include "gbx/Api/Application/PackageManifest.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::application {

inline constexpr std::string_view kTaskDirectoryServiceName = "gbx.app.task_directory";
inline constexpr ipc::ProtocolId kTaskDirectoryProtocol =
    ipc::protocol_id_from_name(kTaskDirectoryServiceName);

// Symbian-style application residency states unifying live PSRAM processes and frozen SD snapshots.
enum class TaskResidency : std::uint8_t {
  ForegroundActive = 0U,        // Currently owns 320x240 display focus & keyboard input
  BackgroundLivePsram = 1U,     // Resident in PSRAM TLSF arena; instant zero-IO switch
  CheckpointedOnSdCard = 2U,    // Frozen to `/sd/sys/state/<app_id>.chk` (0 bytes PSRAM used!)
  BackgroundSystemDaemon = 3U,  // Persistent headless World1 service (`meshd`, `syncd`, `audiod`)
};

enum class TaskClosePolicy : std::uint8_t {
  SaveCheckpointThenClose = 0U,  // Freezes state to SD `.chk` and frees PSRAM arena
  CloseDiscardingState = 1U,     // Requests graceful quit and removes any `.chk` snapshot
  ForceTerminateImmediate = 2U,  // Unconditional kernel process kill if hung
};

// Entry displayed inside the Symbian E90/E71-inspired Task Switcher overlay (`Hold Home / Sym+Tab`).
struct TaskDirectoryEntry {
  foundation::StaticString<31U> app_id{};
  foundation::StaticString<39U> display_title_en{};
  foundation::StaticString<63U> display_title_ru{};
  input::PhysicalKeyCode shortcut_key{input::PhysicalKeyCode::None};
  TaskResidency residency{TaskResidency::BackgroundLivePsram};
  system::ProcessId live_process_id{};
  std::uint16_t unread_badge_count{0U};
  bool has_priority_unread{false};
  std::uint32_t psram_footprint_bytes{0U};
  std::uint32_t sd_checkpoint_bytes{0U};
  foundation::MonotonicTime last_focused_at{};

  [[nodiscard]] std::string_view localized_title(LocaleId active_locale) const noexcept {
    if (active_locale == LocaleId::Russian && !display_title_ru.empty()) {
      return display_title_ru.view();
    }
    return !display_title_en.empty() ? display_title_en.view() : app_id.view();
  }

  [[nodiscard]] constexpr bool is_resident_in_psram() const noexcept {
    return residency != TaskResidency::CheckpointedOnSdCard;
  }

  [[nodiscard]] constexpr bool is_frozen_on_sd() const noexcept {
    return residency == TaskResidency::CheckpointedOnSdCard;
  }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_string(app_id.view());
    (void)writer.write_string(display_title_en.view());
    (void)writer.write_string(display_title_ru.view());
    (void)writer.write_u8(static_cast<std::uint8_t>(shortcut_key));
    (void)writer.write_u8(static_cast<std::uint8_t>(residency));
    (void)writer.write_u32(live_process_id.raw());
    (void)writer.write_u16(unread_badge_count);
    (void)writer.write_bool(has_priority_unread);
    (void)writer.write_u32(psram_footprint_bytes);
    (void)writer.write_u32(sd_checkpoint_bytes);
    return writer.write_monotonic_time(last_focused_at);
  }

  [[nodiscard]] static foundation::Expected<TaskDirectoryEntry> decode(
      ipc::MessageReader& reader) noexcept {
    const auto id_sv = reader.read_string(31U);
    const auto en_sv = reader.read_string(39U);
    const auto ru_sv = reader.read_string(63U);
    const auto raw_key = reader.read_u8();
    const auto raw_res = reader.read_u8();
    const auto raw_pid = reader.read_u32();
    const auto badge = reader.read_u16();
    const auto prio = reader.read_bool();
    const auto psram_b = reader.read_u32();
    const auto sd_b = reader.read_u32();
    const auto focused_ts = reader.read_monotonic_time();
    if (!id_sv.has_value() || !en_sv.has_value() || !ru_sv.has_value() || !raw_key.has_value() ||
        !raw_res.has_value() || !raw_pid.has_value() || !badge.has_value() || !prio.has_value() ||
        !psram_b.has_value() || !sd_b.has_value() || !focused_ts.has_value() ||
        raw_res.value() > static_cast<std::uint8_t>(TaskResidency::BackgroundSystemDaemon)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    TaskDirectoryEntry out{};
    (void)out.app_id.assign(id_sv.value());
    (void)out.display_title_en.assign(en_sv.value());
    (void)out.display_title_ru.assign(ru_sv.value());
    out.shortcut_key = static_cast<input::PhysicalKeyCode>(raw_key.value());
    out.residency = static_cast<TaskResidency>(raw_res.value());
    out.live_process_id = system::ProcessId{raw_pid.value()};
    out.unread_badge_count = badge.value();
    out.has_priority_unread = prio.value();
    out.psram_footprint_bytes = psram_b.value();
    out.sd_checkpoint_bytes = sd_b.value();
    out.last_focused_at = focused_ts.value();
    return out;
  }
};

// Symbian-style Task Switcher client enumerating running + SD-checkpointed applications, switching
// focus or cold-launching by `app_id` or single-letter BBOS shortcut key, and closing tasks.
// All `async_*` methods suspend non-blockingly on `WaitSet` / `EventLoop` via `ipc::RpcClient`.
class TaskDirectoryClient {
 public:
  static constexpr ipc::MethodOrdinal kMethodListTasksPage = 1U;
  static constexpr ipc::MethodOrdinal kMethodActivateOrLaunch = 2U;
  static constexpr ipc::MethodOrdinal kMethodActivateByShortcut = 3U;
  static constexpr ipc::MethodOrdinal kMethodFreezeToCheckpoint = 4U;
  static constexpr ipc::MethodOrdinal kMethodCloseTask = 5U;
  static constexpr std::size_t kMaxTasksPerRpcPage = 8U;

  TaskDirectoryClient() noexcept = default;
  explicit TaskDirectoryClient(system::DescriptorHandle directory_endpoint) noexcept
      : rpc_(std::move(directory_endpoint), kTaskDirectoryProtocol) {}
  explicit TaskDirectoryClient(ipc::RpcClient rpc_client) noexcept : rpc_(std::move(rpc_client)) {}

  TaskDirectoryClient(const TaskDirectoryClient&) = delete;
  TaskDirectoryClient& operator=(const TaskDirectoryClient&) = delete;
  TaskDirectoryClient(TaskDirectoryClient&&) noexcept = default;
  TaskDirectoryClient& operator=(TaskDirectoryClient&&) noexcept = default;
  ~TaskDirectoryClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<TaskDirectoryClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<TaskDirectoryClient>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto dir = ipc::ServiceDirectory::connect(foundation::Deadline::immediate());
    if (!dir.has_value()) {
      co_return foundation::unexpected(dir.error());
    }
    auto endpoint_res = co_await dir.value().async_connect_service(
        kTaskDirectoryServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!endpoint_res.has_value()) {
      co_return foundation::unexpected(endpoint_res.error());
    }
    co_return TaskDirectoryClient{std::move(endpoint_res).value()};
  }

  [[nodiscard]] static TaskDirectoryClient adopt(
      system::DescriptorHandle directory_endpoint) noexcept {
    return TaskDirectoryClient{std::move(directory_endpoint)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  // Populates `out_tasks` ordered by MRU activation time (running + SD-checkpointed user apps).
  [[nodiscard]] foundation::Expected<std::size_t> list_tasks(
      std::span<TaskDirectoryEntry> out_tasks,
      bool include_background_daemons = false) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_list_tasks(
      std::span<TaskDirectoryEntry> out_tasks, bool include_background_daemons = false,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (out_tasks.empty()) {
      co_return std::size_t{0U};
    }
    std::size_t total_written = 0U;
    std::uint16_t start_offset = 0U;

    while (total_written < out_tasks.size()) {
      const std::size_t remaining = out_tasks.size() - total_written;
      const auto page_limit = static_cast<std::uint16_t>(
          (remaining < kMaxTasksPerRpcPage) ? remaining : kMaxTasksPerRpcPage);

      ipc::InlineMessageWriter<32U> req{};
      (void)req.write_u16(start_offset);
      (void)req.write_u16(page_limit);
      (void)req.write_bool(include_background_daemons);

      ipc::InlineMessageReceiveBuffer<2048U> rep_buf{};
      ipc::MessageReader rep = rep_buf.prepare_reader();
      const foundation::Status st =
          co_await rpc_.async_call(kMethodListTasksPage, req, rep, deadline, executor);
      if (!st.is_ok()) {
        co_return foundation::unexpected(st);
      }

      const auto page_count = rep.read_u16();
      const auto has_more = rep.read_bool();
      if (!page_count.has_value() || !has_more.has_value() || page_count.value() > page_limit) {
        co_return foundation::unexpected(
            foundation::Status{foundation::StatusCode::MalformedPayload});
      }
      for (std::uint16_t idx = 0U; idx < page_count.value(); ++idx) {
        auto item = TaskDirectoryEntry::decode(rep);
        if (!item.has_value()) {
          co_return foundation::unexpected(item.error());
        }
        out_tasks[total_written++] = item.value();
      }
      if (!has_more.value() || page_count.value() == 0U) {
        break;
      }
      start_offset = static_cast<std::uint16_t>(start_offset + page_count.value());
    }
    co_return total_written;
  }

  // Raises `app_id` immediately if live in PSRAM, thaws `/sd/sys/state/<app_id>.chk` seamlessly
  // if suspended on SD, or cold-spawns `/sd/apps/<app_id>/app.gbx`.
  [[nodiscard]] foundation::Expected<system::ProcessId> activate_or_launch(
      std::string_view app_id) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<system::ProcessId>> async_activate_or_launch(
      std::string_view app_id, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_valid_app_identifier(app_id)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    ipc::InlineMessageWriter<64U> req{};
    (void)req.write_string(app_id);

    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status st =
        co_await rpc_.async_call(kMethodActivateOrLaunch, req, rep, deadline, executor);
    if (!st.is_ok()) {
      co_return foundation::unexpected(st);
    }
    const auto raw_pid = rep.read_u32();
    if (!raw_pid.has_value()) {
      co_return foundation::unexpected(raw_pid.error());
    }
    co_return system::ProcessId{raw_pid.value()};
  }

  // BBOS single-letter home/global quick launch (`A..Z` mapped via `PackageManifest`).
  [[nodiscard]] foundation::Expected<system::ProcessId> activate_by_shortcut(
      input::PhysicalKeyCode letter_shortcut) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<system::ProcessId>>
  async_activate_by_shortcut(
      input::PhysicalKeyCode letter_shortcut, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!input::is_letter_key(letter_shortcut)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    ipc::InlineMessageWriter<16U> req{};
    (void)req.write_u8(static_cast<std::uint8_t>(letter_shortcut));

    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status st =
        co_await rpc_.async_call(kMethodActivateByShortcut, req, rep, deadline, executor);
    if (!st.is_ok()) {
      co_return foundation::unexpected(st);
    }
    const auto raw_pid = rep.read_u32();
    if (!raw_pid.has_value()) {
      co_return foundation::unexpected(raw_pid.error());
    }
    co_return system::ProcessId{raw_pid.value()};
  }

  // Requests `app_id` to write its `.chk` snapshot to SD and yield its PSRAM arena immediately.
  [[nodiscard]] foundation::Status freeze_task_to_checkpoint(
      std::string_view app_id) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_freeze_task_to_checkpoint(
      std::string_view app_id, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_valid_app_identifier(app_id)) {
      co_return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    ipc::InlineMessageWriter<64U> req{};
    (void)req.write_string(app_id);

    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(kMethodFreezeToCheckpoint, req, rep, deadline, executor);
  }

  // Closes a running or SD-checkpointed task according to `close_policy`.
  [[nodiscard]] foundation::Status close_task(
      std::string_view app_id,
      TaskClosePolicy close_policy = TaskClosePolicy::CloseDiscardingState) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_close_task(
      std::string_view app_id,
      TaskClosePolicy close_policy = TaskClosePolicy::CloseDiscardingState,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_valid_app_identifier(app_id) ||
        static_cast<std::uint8_t>(close_policy) >
            static_cast<std::uint8_t>(TaskClosePolicy::ForceTerminateImmediate)) {
      co_return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    ipc::InlineMessageWriter<64U> req{};
    (void)req.write_string(app_id);
    (void)req.write_u8(static_cast<std::uint8_t>(close_policy));

    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(kMethodCloseTask, req, rep, deadline, executor);
  }

 private:
  ipc::RpcClient rpc_{};
};

}  // namespace gbx::api::application
