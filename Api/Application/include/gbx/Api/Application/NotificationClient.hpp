/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiApplication
 * File:   NotificationClient.hpp
 *
 * Layer 2 application lifecycle, manifest, settings, and runtime API header for notification client.
 * Primary types: ApplicationBadgeState, NotificationClient.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Application/Notification.hpp"
#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::application {

inline constexpr std::string_view kNotificationServiceName = "gbx.app.notifications";
inline constexpr ipc::ProtocolId kNotificationProtocol =
    ipc::protocol_id_from_name(kNotificationServiceName);

// Per-application unread badge snapshot rendered simultaneously on:
//   1. Home Launcher application grid cell
//   2. Persistent 18px top `StatusBarModel` aggregate unread pill
//   3. Symbian-style `TaskDirectoryClient` Task Switcher row
struct ApplicationBadgeState {
  foundation::StaticString<31U> app_id{};
  std::uint16_t unread_count{0U};
  bool has_priority_direct_message{false};

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_string(app_id.view());
    (void)writer.write_u16(unread_count);
    return writer.write_bool(has_priority_direct_message);
  }

  [[nodiscard]] static foundation::Expected<ApplicationBadgeState> decode(
      ipc::MessageReader& reader) noexcept {
    const auto id_sv = reader.read_string(31U);
    const auto count = reader.read_u16();
    const auto prio = reader.read_bool();
    if (!id_sv.has_value() || !count.has_value() || !prio.has_value()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    ApplicationBadgeState out{};
    (void)out.app_id.assign(id_sv.value());
    out.unread_count = count.value();
    out.has_priority_direct_message = prio.value();
    return out;
  }
};

// Move-only RAII client posting, updating, and dismissing communicator notifications and
// synchronizing unread badge counts across the Launcher, StatusBar, and Task Switcher.
// All `async_*` methods suspend non-blockingly on `WaitSet` / `EventLoop` via `ipc::RpcClient`.
// Requires `ServiceCapability::NotificationPost`.
class NotificationClient {
 public:
  static constexpr ipc::MethodOrdinal kMethodPost = 1U;
  static constexpr ipc::MethodOrdinal kMethodUpdate = 2U;
  static constexpr ipc::MethodOrdinal kMethodDismiss = 3U;
  static constexpr ipc::MethodOrdinal kMethodDismissByCollapseKey = 4U;
  static constexpr ipc::MethodOrdinal kMethodDismissAllForCaller = 5U;
  static constexpr ipc::MethodOrdinal kMethodSetUnreadBadge = 6U;
  static constexpr ipc::MethodOrdinal kMethodQueryUnreadBadge = 7U;

  NotificationClient() noexcept = default;
  explicit NotificationClient(system::DescriptorHandle broker_endpoint) noexcept
      : rpc_(std::move(broker_endpoint), kNotificationProtocol) {}
  explicit NotificationClient(ipc::RpcClient rpc_client) noexcept : rpc_(std::move(rpc_client)) {}

  NotificationClient(const NotificationClient&) = delete;
  NotificationClient& operator=(const NotificationClient&) = delete;
  NotificationClient(NotificationClient&&) noexcept = default;
  NotificationClient& operator=(NotificationClient&&) noexcept = default;
  ~NotificationClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<NotificationClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<NotificationClient>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto dir = ipc::ServiceDirectory::connect(foundation::Deadline::immediate());
    if (!dir.has_value()) {
      co_return foundation::unexpected(dir.error());
    }
    auto endpoint_res = co_await dir.value().async_connect_service(
        kNotificationServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!endpoint_res.has_value()) {
      co_return foundation::unexpected(endpoint_res.error());
    }
    co_return NotificationClient{std::move(endpoint_res).value()};
  }

  [[nodiscard]] static NotificationClient adopt(system::DescriptorHandle broker_endpoint) noexcept {
    return NotificationClient{std::move(broker_endpoint)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  // Posts a new communicator notification (or coalesces in-place if `collapse_key` matches).
  [[nodiscard]] foundation::Expected<NotificationId> post(
      const Notification& alert_descriptor) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<NotificationId>> async_post(
      Notification alert_descriptor, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    const foundation::Status valid_st = alert_descriptor.validate();
    if (!valid_st.is_ok()) {
      co_return foundation::unexpected(valid_st);
    }
    ipc::InlineMessageWriter<4096U> req{};
    const foundation::Status enc_st = alert_descriptor.encode(req);
    if (!enc_st.is_ok()) {
      co_return foundation::unexpected(enc_st);
    }

    ipc::InlineMessageReceiveBuffer<64U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status call_st =
        co_await rpc_.async_call(kMethodPost, req, rep, deadline, executor);
    if (!call_st.is_ok()) {
      co_return foundation::unexpected(call_st);
    }
    const auto raw_id = rep.read_u64();
    if (!raw_id.has_value()) {
      co_return foundation::unexpected(raw_id.error());
    }
    co_return NotificationId{raw_id.value()};
  }

  // Updates an existing notification banner/entry without re-triggering intrusive audio alarms
  // unless `retrigger_cue` is true.
  [[nodiscard]] foundation::Status update(NotificationId target_id,
                                          const Notification& updated_alert,
                                          bool retrigger_cue = false) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_update(
      NotificationId target_id, Notification updated_alert, bool retrigger_cue = false,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!target_id.is_valid()) {
      co_return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    const foundation::Status valid_st = updated_alert.validate();
    if (!valid_st.is_ok()) {
      co_return valid_st;
    }
    ipc::InlineMessageWriter<4096U> req{};
    (void)req.write_u64(target_id.raw());
    (void)req.write_bool(retrigger_cue);
    const foundation::Status enc_st = updated_alert.encode(req);
    if (!enc_st.is_ok()) {
      co_return enc_st;
    }

    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(kMethodUpdate, req, rep, deadline, executor);
  }

  [[nodiscard]] foundation::Status dismiss(NotificationId target_id) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_dismiss(
      NotificationId target_id, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!target_id.is_valid()) {
      co_return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    ipc::InlineMessageWriter<32U> req{};
    (void)req.write_u64(target_id.raw());

    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(kMethodDismiss, req, rep, deadline, executor);
  }

  [[nodiscard]] foundation::Status dismiss_by_collapse_key(
      std::string_view collapse_key) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_dismiss_by_collapse_key(
      std::string_view collapse_key, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (collapse_key.empty() || collapse_key.size() > Notification::kMaxCollapseKeyBytes) {
      co_return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    ipc::InlineMessageWriter<64U> req{};
    (void)req.write_string(collapse_key);

    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(kMethodDismissByCollapseKey, req, rep, deadline, executor);
  }

  [[nodiscard]] foundation::Status dismiss_all_for_caller() const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_dismiss_all_for_caller(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ipc::InlineMessageWriter<16U> req{};
    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(kMethodDismissAllForCaller, req, rep, deadline, executor);
  }

  // Sets the calling application's unread counter displayed on Launcher, StatusBar, and Switcher.
  [[nodiscard]] foundation::Status set_unread_badge_count(
      std::uint16_t unread_count, bool has_priority_direct_message = false) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_set_unread_badge_count(
      std::uint16_t unread_count, bool has_priority_direct_message = false,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ipc::InlineMessageWriter<32U> req{};
    (void)req.write_u16(unread_count);
    (void)req.write_bool(has_priority_direct_message);

    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(kMethodSetUnreadBadge, req, rep, deadline, executor);
  }

  [[nodiscard]] foundation::Status clear_unread_badge() const noexcept {
    return set_unread_badge_count(0U, false);
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_clear_unread_badge(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    co_return co_await async_set_unread_badge_count(0U, false, executor, deadline);
  }

  [[nodiscard]] foundation::Expected<ApplicationBadgeState> query_unread_badge() const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<ApplicationBadgeState>>
  async_query_unread_badge(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ipc::InlineMessageWriter<16U> req{};
    ipc::InlineMessageReceiveBuffer<128U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status call_st =
        co_await rpc_.async_call(kMethodQueryUnreadBadge, req, rep, deadline, executor);
    if (!call_st.is_ok()) {
      co_return foundation::unexpected(call_st);
    }
    co_return ApplicationBadgeState::decode(rep);
  }

 private:
  ipc::RpcClient rpc_{};
};

}  // namespace gbx::api::application
