/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   EmergencyWipeClient.hpp
 *
 * Layer 2 cryptographic primitives, vault, TOTP, and keystore API header for emergency wipe client.
 * Primary types: EmergencyAction, PanicChordConfiguration, EmergencyPolicyConfiguration, ArmedEmergencyConfirmation.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::security {

// Configurable emergency ("Panic Button" / coercion PIN) countermeasure actions from
// PRODUCT_VISION.md §7.
enum class EmergencyAction : std::uint8_t {
  Disabled = 0,
  SwitchToDecoySessionSilently = 1,
  ZeroizeMasterKeysIntoDecoyReboot = 2,
  CryptographicVaultKeyErase = 3,
};

// Physical QWERTY + modifier hold chord triggering an emergency action even when the display is off
// or an app is frozen. Requires at least one command modifier (`Sym`, `Alt`, or `Fn`), a physical
// non-modifier trigger key, and a hold duration >= 750 ms to eliminate accidental pocket triggers.
struct PanicChordConfiguration {
  static constexpr foundation::Duration kMinHoldDuration =
      foundation::Duration::from_milliseconds(750);
  static constexpr foundation::Duration kMaxHoldDuration =
      foundation::Duration::from_milliseconds(10'000);

  bool enabled{false};
  input::KeyModifiers required_modifiers{input::KeyModifierFlag::Sym |
                                         input::KeyModifierFlag::Alt};
  input::PhysicalKeyCode trigger_key{input::PhysicalKeyCode::Backspace};
  foundation::Duration hold_duration{foundation::Duration::from_milliseconds(2'000)};
  EmergencyAction action{EmergencyAction::SwitchToDecoySessionSilently};

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (!enabled) {
      return foundation::Status::ok();
    }
    if (action == EmergencyAction::Disabled) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (!required_modifiers.has_command_modifier()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (trigger_key == input::PhysicalKeyCode::None || input::is_modifier_key(trigger_key)) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (hold_duration < kMinHoldDuration || hold_duration > kMaxHoldDuration) {
      return foundation::StatusCode::OutOfRange;
    }
    return foundation::Status::ok();
  }
};

struct EmergencyPolicyConfiguration {
  static constexpr std::uint8_t kMinFailedUnlockThreshold = 5U;
  static constexpr std::uint8_t kMaxFailedUnlockThreshold = 30U;

  bool panic_pin_enrolled{false};
  EmergencyAction panic_pin_action{EmergencyAction::SwitchToDecoySessionSilently};
  PanicChordConfiguration physical_chord{};
  std::uint8_t failed_unlock_wipe_threshold{0U};  // 0 = disabled; otherwise in [5..30]
  EmergencyAction brute_force_exhaustion_action{EmergencyAction::CryptographicVaultKeyErase};
  bool purge_sd_mail_telegram_ai_caches{true};

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    const foundation::Status chord_st = physical_chord.validate();
    if (!chord_st.is_ok()) {
      return chord_st;
    }
    if (failed_unlock_wipe_threshold != 0U &&
        (failed_unlock_wipe_threshold < kMinFailedUnlockThreshold ||
         failed_unlock_wipe_threshold > kMaxFailedUnlockThreshold)) {
      return foundation::StatusCode::OutOfRange;
    }
    return foundation::Status::ok();
  }
};

// Short-lived single-use cryptographic confirmation token issued by `arm_manual_action` that must
// be echoed back within its TTL window (`<= 10 seconds`) to execute a manual programmatic wipe.
struct ArmedEmergencyConfirmation {
  std::uint64_t confirmation_nonce{0ULL};
  EmergencyAction armed_action{EmergencyAction::Disabled};
  foundation::Deadline expires_at{foundation::Deadline::immediate()};

  [[nodiscard]] constexpr bool is_valid() const noexcept {
    return confirmation_nonce != 0ULL && armed_action != EmergencyAction::Disabled;
  }
};

// Client configuring and arming Gearbox6 Panic Mode countermeasures (coercion PIN, physical QWERTY
// hold chord, brute-force exhaustion wipe, and two-step armed emergency zeroization).
class EmergencyWipeClient {
 public:
  static constexpr std::string_view kServiceName = "gbx.env.security_vault";

  EmergencyWipeClient() noexcept = default;
  explicit EmergencyWipeClient(system::DescriptorHandle emergency_endpoint) noexcept
      : endpoint_(std::move(emergency_endpoint)) {}

  EmergencyWipeClient(const EmergencyWipeClient&) = delete;
  EmergencyWipeClient& operator=(const EmergencyWipeClient&) = delete;
  EmergencyWipeClient(EmergencyWipeClient&&) noexcept = default;
  EmergencyWipeClient& operator=(EmergencyWipeClient&&) noexcept = default;
  ~EmergencyWipeClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<EmergencyWipeClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static EmergencyWipeClient adopt(
      system::DescriptorHandle emergency_endpoint) noexcept {
    return EmergencyWipeClient{std::move(emergency_endpoint)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return endpoint_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return endpoint_.borrow(); }

  [[nodiscard]] foundation::Expected<EmergencyPolicyConfiguration> query_policy(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Updates Panic Mode policy (requires active `PrimaryOwnerSession` and re-authentication with
  // `owner_unlock_secret` so an unattended unlocked communicator cannot be reconfigured).
  [[nodiscard]] foundation::Status update_policy(
      const EmergencyPolicyConfiguration& new_policy,
      std::span<const std::uint8_t> owner_unlock_secret,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Enrolls a dedicated coercion / panic PIN distinct from both Primary and Decoy unlock secrets.
  [[nodiscard]] foundation::Status set_panic_pin(
      std::span<const std::uint8_t> owner_unlock_secret,
      std::span<const std::uint8_t> panic_pin_secret,
      EmergencyAction triggered_action,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status clear_panic_pin(
      std::span<const std::uint8_t> owner_unlock_secret,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Step 1 of two-phase manual execution: issues a 10-second `ArmedEmergencyConfirmation` token.
  [[nodiscard]] foundation::Expected<ArmedEmergencyConfirmation> arm_manual_action(
      EmergencyAction requested_action,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Step 2 of two-phase manual execution: executes `armed_token` immediately (zeroizing wrapping
  // keys in NVS/SRAM, scrubbing offline SD messaging caches if configured, and switching/rebooting).
  [[nodiscard]] foundation::Status execute_armed_action(
      const ArmedEmergencyConfirmation& armed_token,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_execute_armed_action(
      ArmedEmergencyConfirmation armed_token,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

 private:
  system::DescriptorHandle endpoint_{};
};

[[nodiscard]] constexpr std::string_view emergency_action_name(EmergencyAction action) noexcept {
  switch (action) {
    case EmergencyAction::Disabled:
      return "Disabled";
    case EmergencyAction::SwitchToDecoySessionSilently:
      return "SwitchToDecoySessionSilently";
    case EmergencyAction::ZeroizeMasterKeysIntoDecoyReboot:
      return "ZeroizeMasterKeysIntoDecoyReboot";
    case EmergencyAction::CryptographicVaultKeyErase:
      return "CryptographicVaultKeyErase";
  }
  return "Unknown";
}

static_assert(PanicChordConfiguration{true,
                                      input::KeyModifierFlag::Sym | input::KeyModifierFlag::Alt,
                                      input::PhysicalKeyCode::Backspace,
                                      foundation::Duration::from_milliseconds(2'000),
                                      EmergencyAction::SwitchToDecoySessionSilently}
                  .validate()
                  .is_ok());

static_assert(!PanicChordConfiguration{true,
                                       input::KeyModifiers{},
                                       input::PhysicalKeyCode::Backspace,
                                       foundation::Duration::from_milliseconds(2'000),
                                       EmergencyAction::SwitchToDecoySessionSilently}
                   .validate()
                   .is_ok());

}  // namespace gbx::api::security
