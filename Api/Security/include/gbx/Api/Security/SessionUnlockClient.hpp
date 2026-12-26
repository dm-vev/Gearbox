/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   SessionUnlockClient.hpp
 *
 * Layer 2 cryptographic primitives, vault, TOTP, and keystore API header for session unlock client.
 * Primary types: LockReason, UnlockBackoffTelemetry, SessionStateSnapshot, SessionUnlockClient.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <span>
#include <utility>

#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/Security/UserSessionKind.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::security {

enum class LockReason : std::uint8_t {
  ColdBoot = 0,
  ManualUserLock = 1,
  IdleTimeoutExpired = 2,
  WakeFromDeepSleep = 3,
  UsbDataCableAttachedWhileUntrusted = 4,
  EmergencyActionTriggered = 5,
};

// Exponential brute-force rate-limiting and wipe countdown telemetry returned to the Lock Screen.
struct UnlockBackoffTelemetry {
  std::uint16_t consecutive_failed_attempts{0U};
  std::uint16_t remaining_attempts_before_emergency_action{0U};  // 0 when threshold policy disabled
  bool emergency_threshold_armed{false};
  foundation::Duration active_cooldown_remaining{foundation::Duration::zero()};
  foundation::MonotonicTime next_attempt_permitted_at{};

  [[nodiscard]] constexpr bool is_in_cooldown() const noexcept {
    return active_cooldown_remaining.nanoseconds() > 0;
  }
};

struct SessionStateSnapshot {
  UserSessionKind session_kind{UserSessionKind::Locked};
  system::SecurityDomainId active_security_domain{
      SessionDomainMapper::to_security_domain(UserSessionKind::Locked)};
  LockReason last_lock_reason{LockReason::ColdBoot};
  bool credential_configured{false};
  bool guest_mode_permitted{false};
  foundation::Duration auto_lock_idle_timeout{foundation::Duration::from_seconds(180)};
  foundation::MonotonicTime unlocked_since{};
  foundation::MonotonicTime last_input_activity{};
  UnlockBackoffTelemetry backoff{};

  [[nodiscard]] constexpr bool is_locked() const noexcept {
    return session_kind == UserSessionKind::Locked;
  }

  [[nodiscard]] constexpr bool is_unlocked() const noexcept { return !is_locked(); }
};

// Client to the Gearbox6 Session & Lock-Screen Authority daemon.
// Evaluates PINs / QWERTY passphrases in constant-time order across Primary, Decoy, and Panic
// verifiers so neither timing nor status codes reveal whether a Decoy or Panic PIN is configured.
class SessionUnlockClient {
 public:
  static constexpr std::string_view kServiceName = "gbx.env.security_vault";
  static constexpr foundation::Duration kMinAutoLockTimeout =
      foundation::Duration::from_seconds(15);
  static constexpr foundation::Duration kMaxAutoLockTimeout =
      foundation::Duration::from_seconds(3600);

  SessionUnlockClient() noexcept = default;
  explicit SessionUnlockClient(system::DescriptorHandle service_endpoint) noexcept
      : endpoint_(std::move(service_endpoint)) {}

  SessionUnlockClient(const SessionUnlockClient&) = delete;
  SessionUnlockClient& operator=(const SessionUnlockClient&) = delete;
  SessionUnlockClient(SessionUnlockClient&&) noexcept = default;
  SessionUnlockClient& operator=(SessionUnlockClient&&) noexcept = default;
  ~SessionUnlockClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<SessionUnlockClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static SessionUnlockClient adopt(
      system::DescriptorHandle service_endpoint) noexcept {
    return SessionUnlockClient{std::move(service_endpoint)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return endpoint_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return endpoint_.borrow(); }

  [[nodiscard]] foundation::Expected<SessionStateSnapshot> query_session_state(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<SessionStateSnapshot>>
  async_query_session_state(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Attempts to unlock the device using `pin_or_passphrase` (4..64 UTF-8 bytes).
  // Returns `StatusCode::RateLimitExceeded` if backoff cooldown is active,
  // `StatusCode::AuthenticationFailed` on invalid PIN/passphrase, or the newly entered
  // `SessionStateSnapshot` (PrimaryOwnerSession or DecoyPlausibleDeniabilitySession).
  [[nodiscard]] foundation::Expected<SessionStateSnapshot> unlock_with_pin_or_passphrase(
      std::span<const std::uint8_t> pin_or_passphrase,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  template <std::size_t SecretCapacity>
  [[nodiscard]] foundation::Expected<SessionStateSnapshot> unlock_with_pin_or_passphrase(
      const SecureBuffer<SecretCapacity>& secret_buffer,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    return unlock_with_pin_or_passphrase(secret_buffer.bytes(), deadline);
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<SessionStateSnapshot>>
  async_unlock_with_pin_or_passphrase(
      std::span<const std::uint8_t> pin_or_passphrase,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Enters `GuestReadOnlySession` when permitted by owner policy without exposing user credentials.
  [[nodiscard]] foundation::Expected<SessionStateSnapshot> enter_guest_session(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Immediately seals active user Vaults, suspends user foreground UI, and transitions to `Locked`.
  [[nodiscard]] foundation::Status lock_now(
      LockReason reason = LockReason::ManualUserLock,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Configures the inactivity timeout after which QWERTY/trackball/touch idle triggers `lock_now`.
  [[nodiscard]] foundation::Status set_auto_lock_idle_timeout(
      foundation::Duration idle_timeout,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Enrolls or rotates the unlock PIN / passphrase for `target_session` (requires active
  // `PrimaryOwnerSession` authorization and verification of `current_secret`).
  [[nodiscard]] foundation::Status enroll_or_change_credential(
      UserSessionKind target_session,
      std::span<const std::uint8_t> current_owner_secret,
      std::span<const std::uint8_t> new_session_secret,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Subscribes to retained & live `SessionStateSnapshot` transitions over the Environment EventBus.
  [[nodiscard]] foundation::Expected<ipc::TopicSubscription> subscribe_session_state(
      const ipc::EventBusClient& event_bus, std::uint16_t queue_depth = 8U) const noexcept;

 private:
  system::DescriptorHandle endpoint_{};
};

}  // namespace gbx::api::security
