/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiPower
 * File:   ProfileClient.hpp
 *
 * Layer 2 battery, charger, communication profile, and wake-lock API header for profile client.
 * Primary types: ActiveProfileSnapshot, ProfileTransitionSubscription, ProfileClient.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/EventTopic.hpp"
#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Power/CommunicationProfile.hpp"
#include "gbx/Api/Power/ProfileRuleSet.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::power {

inline constexpr std::string_view kProfileServiceName = "gbx.power.profile";
inline constexpr ipc::ProtocolId kProfileServiceProtocol =
    ipc::protocol_id_from_name(kProfileServiceName);

inline constexpr auto kProfileTransitionTopic =
    ipc::TypedEventTopic<ProfileTransitionEvent, 1U, ipc::DeliveryQos::DropOldest,
                         ipc::RetainedStatePolicy::RetainLatestPerTopic>::
        from_name("gbx.power.profile_transition");

// Complete live snapshot of the active Nokia Communicator profile and its effective rule set.
struct ActiveProfileSnapshot {
  CommunicationProfile active_profile{CommunicationProfile::Normal};
  ProfileRuleSet effective_rules{
      ProfileRuleSet::factory_default_for(CommunicationProfile::Normal)};
  ProfileTransitionReason last_reason{ProfileTransitionReason::BootRestored};
  std::uint64_t transition_sequence{0ULL};
  foundation::MonotonicTime activated_at{};
  bool is_timed_temporary_override{false};
  foundation::Optional<foundation::MonotonicTime> override_expires_at{};
  CommunicationProfile revert_target_profile{CommunicationProfile::Normal};

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_u8(static_cast<std::uint8_t>(active_profile));
    const foundation::Status rule_st = effective_rules.encode(writer);
    if (!rule_st.is_ok()) {
      return rule_st;
    }
    (void)writer.write_u8(static_cast<std::uint8_t>(last_reason));
    (void)writer.write_u64(transition_sequence);
    (void)writer.write_monotonic_time(activated_at);
    (void)writer.write_bool(is_timed_temporary_override);
    (void)writer.write_bool(override_expires_at.has_value());
    if (override_expires_at.has_value()) {
      (void)writer.write_monotonic_time(override_expires_at.value());
    }
    return writer.write_u8(static_cast<std::uint8_t>(revert_target_profile));
  }

  [[nodiscard]] static foundation::Expected<ActiveProfileSnapshot> decode(
      ipc::MessageReader& reader) noexcept {
    const auto raw_prof = reader.read_u8();
    if (!raw_prof.has_value() || !is_valid_communication_profile(raw_prof.value())) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const auto rules_res = ProfileRuleSet::decode(reader);
    if (!rules_res.has_value()) {
      return foundation::unexpected(rules_res.error());
    }
    const auto raw_reason = reader.read_u8();
    const auto seq = reader.read_u64();
    const auto act_ts = reader.read_monotonic_time();
    const auto timed_flag = reader.read_bool();
    const auto has_exp = reader.read_bool();
    if (!raw_reason.has_value() || !seq.has_value() || !act_ts.has_value() ||
        !timed_flag.has_value() || !has_exp.has_value() ||
        raw_reason.value() > static_cast<std::uint8_t>(ProfileTransitionReason::AdministrativePolicy)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    foundation::Optional<foundation::MonotonicTime> exp_ts{foundation::kNullOpt};
    if (has_exp.value()) {
      const auto read_exp = reader.read_monotonic_time();
      if (!read_exp.has_value()) {
        return foundation::unexpected(read_exp.error());
      }
      exp_ts.emplace(read_exp.value());
    }

    const auto raw_rev = reader.read_u8();
    if (!raw_rev.has_value() || !is_valid_communication_profile(raw_rev.value())) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    ActiveProfileSnapshot out{};
    out.active_profile = static_cast<CommunicationProfile>(raw_prof.value());
    out.effective_rules = rules_res.value();
    out.last_reason = static_cast<ProfileTransitionReason>(raw_reason.value());
    out.transition_sequence = seq.value();
    out.activated_at = act_ts.value();
    out.is_timed_temporary_override = timed_flag.value();
    out.override_expires_at = exp_ts;
    out.revert_target_profile = static_cast<CommunicationProfile>(raw_rev.value());
    return out;
  }
};

// Move-only RAII subscription receiving `<50ms` system-wide `ProfileTransitionEvent` broadcasts.
class ProfileTransitionSubscription {
 public:
  ProfileTransitionSubscription() noexcept = default;
  explicit ProfileTransitionSubscription(ipc::TopicSubscription topic_stream) noexcept
      : subscription_(std::move(topic_stream)) {}

  ProfileTransitionSubscription(const ProfileTransitionSubscription&) = delete;
  ProfileTransitionSubscription& operator=(const ProfileTransitionSubscription&) = delete;
  ProfileTransitionSubscription(ProfileTransitionSubscription&&) noexcept = default;
  ProfileTransitionSubscription& operator=(ProfileTransitionSubscription&&) noexcept = default;
  ~ProfileTransitionSubscription() noexcept = default;

  [[nodiscard]] bool is_active() const noexcept { return subscription_.is_active(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return subscription_.handle(); }

  void unsubscribe() noexcept { subscription_.unsubscribe(); }

  [[nodiscard]] foundation::Expected<foundation::Optional<ProfileTransitionEvent>>
  poll_transition() noexcept {
    const auto raw_ev = subscription_.try_next_event();
    if (!raw_ev.has_value()) {
      if (raw_ev.error().code() == foundation::StatusCode::QueueEmpty) {
        return foundation::Optional<ProfileTransitionEvent>{foundation::kNullOpt};
      }
      return foundation::unexpected(raw_ev.error());
    }
    const auto decoded = raw_ev.value().decode_struct<ProfileTransitionEvent>();
    if (!decoded.has_value()) {
      return foundation::unexpected(decoded.error());
    }
    return foundation::Optional<ProfileTransitionEvent>{decoded.value()};
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<ProfileTransitionEvent>>
  async_next_transition(coroutines::IAsyncExecutor* executor = nullptr,
                        foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    const auto raw_ev = co_await subscription_.async_next_event(executor, deadline);
    if (!raw_ev.has_value()) {
      co_return foundation::unexpected(raw_ev.error());
    }
    co_return raw_ev.value().decode_struct<ProfileTransitionEvent>();
  }

 private:
  ipc::TopicSubscription subscription_{};
};

// Client to the OS CommunicationProfile Manager supporting profile queries, `<50ms` system-wide
// profile switching, Nokia-style timed temporary profile overrides, and `ProfileRuleSet` tuning.
// All `async_*` methods suspend non-blockingly on `WaitSet` / `EventLoop` via `ipc::RpcClient`.
class ProfileClient {
 public:
  static constexpr ipc::MethodOrdinal kMethodQueryActiveProfile = 1U;
  static constexpr ipc::MethodOrdinal kMethodSwitchProfile = 2U;
  static constexpr ipc::MethodOrdinal kMethodSwitchProfileTimed = 3U;
  static constexpr ipc::MethodOrdinal kMethodQueryRuleSet = 4U;
  static constexpr ipc::MethodOrdinal kMethodCustomizeRuleSet = 5U;
  static constexpr ipc::MethodOrdinal kMethodResetRuleSetToFactory = 6U;

  ProfileClient() noexcept = default;
  explicit ProfileClient(system::DescriptorHandle endpoint_handle) noexcept
      : rpc_(std::move(endpoint_handle), kProfileServiceProtocol) {}
  explicit ProfileClient(ipc::RpcClient rpc_client) noexcept : rpc_(std::move(rpc_client)) {}

  ProfileClient(const ProfileClient&) = delete;
  ProfileClient& operator=(const ProfileClient&) = delete;
  ProfileClient(ProfileClient&&) noexcept = default;
  ProfileClient& operator=(ProfileClient&&) noexcept = default;
  ~ProfileClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<ProfileClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<ProfileClient>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto dir = ipc::ServiceDirectory::connect(foundation::Deadline::immediate());
    if (!dir.has_value()) {
      co_return foundation::unexpected(dir.error());
    }
    auto handle_res = co_await dir.value().async_connect_service(
        kProfileServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!handle_res.has_value()) {
      co_return foundation::unexpected(handle_res.error());
    }
    co_return ProfileClient{std::move(handle_res).value()};
  }

  [[nodiscard]] static ProfileClient adopt(system::DescriptorHandle endpoint_handle) noexcept {
    return ProfileClient{std::move(endpoint_handle)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  // Reads the currently active CommunicationProfile and its effective policy rules.
  [[nodiscard]] foundation::Expected<ActiveProfileSnapshot> query_active_profile(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<CommunicationProfile> query_active_profile_id(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    const auto snap = query_active_profile(deadline);
    if (!snap.has_value()) {
      return foundation::unexpected(snap.error());
    }
    return snap.value().active_profile;
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<ActiveProfileSnapshot>>
  async_query_active_profile(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ipc::InlineMessageWriter<16U> req{};
    ipc::InlineMessageReceiveBuffer<256U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status st =
        co_await rpc_.async_call(kMethodQueryActiveProfile, req, rep, deadline, executor);
    if (!st.is_ok()) {
      co_return foundation::unexpected(st);
    }
    co_return ActiveProfileSnapshot::decode(rep);
  }

  // Switches the system-wide CommunicationProfile and broadcasts `ProfileTransitionEvent` (<50 ms)
  // to all subscribed radio daemons, display compositor, audio server, and open applications.
  // Requires `ServiceCapability::ProfileControl`.
  [[nodiscard]] foundation::Status switch_profile(
      CommunicationProfile target_profile,
      ProfileTransitionReason reason = ProfileTransitionReason::UserSelected,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_switch_profile(
      CommunicationProfile target_profile,
      ProfileTransitionReason reason = ProfileTransitionReason::UserSelected,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_valid_communication_profile(static_cast<std::uint8_t>(target_profile))) {
      co_return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    ipc::InlineMessageWriter<32U> req{};
    (void)req.write_u8(static_cast<std::uint8_t>(target_profile));
    (void)req.write_u8(static_cast<std::uint8_t>(reason));

    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(kMethodSwitchProfile, req, rep, deadline, executor);
  }

  // Activates `target_profile` for `override_duration` (e.g. "Silent for 1 hour"), automatically
  // reverting to the prior profile when the deadline elapses.
  [[nodiscard]] foundation::Status switch_profile_timed(
      CommunicationProfile target_profile, foundation::Duration override_duration,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_switch_profile_timed(
      CommunicationProfile target_profile, foundation::Duration override_duration,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_valid_communication_profile(static_cast<std::uint8_t>(target_profile)) ||
        override_duration.nanoseconds() <= 0 || override_duration.is_infinite()) {
      co_return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    ipc::InlineMessageWriter<32U> req{};
    (void)req.write_u8(static_cast<std::uint8_t>(target_profile));
    (void)req.write_duration(override_duration);

    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(kMethodSwitchProfileTimed, req, rep, deadline, executor);
  }

  // Reads or customizes the persisted `ProfileRuleSet` for `target_profile`.
  [[nodiscard]] foundation::Expected<ProfileRuleSet> query_rule_set(
      CommunicationProfile target_profile,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<ProfileRuleSet>> async_query_rule_set(
      CommunicationProfile target_profile,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_valid_communication_profile(static_cast<std::uint8_t>(target_profile))) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    ipc::InlineMessageWriter<16U> req{};
    (void)req.write_u8(static_cast<std::uint8_t>(target_profile));

    ipc::InlineMessageReceiveBuffer<128U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status st =
        co_await rpc_.async_call(kMethodQueryRuleSet, req, rep, deadline, executor);
    if (!st.is_ok()) {
      co_return foundation::unexpected(st);
    }
    co_return ProfileRuleSet::decode(rep);
  }

  [[nodiscard]] foundation::Status customize_rule_set(
      CommunicationProfile target_profile, const ProfileRuleSet& updated_rules,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_customize_rule_set(
      CommunicationProfile target_profile, ProfileRuleSet updated_rules,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_valid_communication_profile(static_cast<std::uint8_t>(target_profile))) {
      co_return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    const foundation::Status valid_st = updated_rules.validate_for_profile(target_profile);
    if (!valid_st.is_ok()) {
      co_return valid_st;
    }

    ipc::InlineMessageWriter<128U> req{};
    (void)req.write_u8(static_cast<std::uint8_t>(target_profile));
    const foundation::Status enc_st = updated_rules.encode(req);
    if (!enc_st.is_ok()) {
      co_return enc_st;
    }

    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(kMethodCustomizeRuleSet, req, rep, deadline, executor);
  }

  [[nodiscard]] foundation::Status reset_rule_set_to_factory(
      CommunicationProfile target_profile,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_reset_rule_set_to_factory(
      CommunicationProfile target_profile,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_valid_communication_profile(static_cast<std::uint8_t>(target_profile))) {
      co_return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    ipc::InlineMessageWriter<16U> req{};
    (void)req.write_u8(static_cast<std::uint8_t>(target_profile));

    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(kMethodResetRuleSetToFactory, req, rep, deadline, executor);
  }

  // Subscribes to live `<50ms` profile transition broadcasts (delivers retained current state first
  // when `receive_initial_snapshot` is true).
  [[nodiscard]] foundation::Expected<ProfileTransitionSubscription> subscribe_transitions(
      bool receive_initial_snapshot = true) const noexcept;

 private:
  ipc::RpcClient rpc_{};
};

}  // namespace gbx::api::power
