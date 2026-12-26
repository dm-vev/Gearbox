/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   UserSessionKind.hpp
 *
 * Layer 2 cryptographic primitives, vault, TOTP, and keystore API header for user session kind.
 * Primary types: UserSessionKind, SessionIsolationPolicy, SessionDomainMapper.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <string_view>

#include "gbx/Api/System/Process.hpp"
#include "gbx/Foundation/Optional.hpp"

namespace gbx::api::security {

// High-level Gearbox6 user-space session posture enforced by the Environment Session Manager.
// The kernel itself only enforces numeric `system::SecurityDomainId` tags on Processes, VFS mount
// namespaces, and IPC credentials; this header provides the canonical bijective mapping between
// user-facing session kinds and kernel SecurityDomainIds.
enum class UserSessionKind : std::uint8_t {
  Locked = 0,
  PrimaryOwnerSession = 1,
  DecoyPlausibleDeniabilitySession = 2,
  GuestReadOnlySession = 3,
};

struct SessionIsolationPolicy {
  UserSessionKind session_kind{UserSessionKind::Locked};
  system::SecurityDomainId security_domain{system::SecurityDomainId{0xFFFF'FFFEU}};
  bool allows_user_applications{false};
  bool allows_sd_personal_data_write{false};
  bool allows_vault_unlock{false};
  bool allows_ssh_and_tls_client_keys{false};
  bool allows_wifi_background_sync{false};
  bool allows_usb_mass_storage_export{false};
  std::string_view profile_mount_root{};
};

class SessionDomainMapper {
 public:
  static constexpr std::uint32_t kSystemDaemonDomainRaw = 0U;
  static constexpr std::uint32_t kPrimaryOwnerDomainRaw = 1U;
  static constexpr std::uint32_t kDecoySessionDomainRaw = 2U;
  static constexpr std::uint32_t kGuestReadOnlyDomainRaw = 3U;
  static constexpr std::uint32_t kQuarantinedLockScreenDomainRaw = 0xFFFF'FFFEU;

  SessionDomainMapper() = delete;

  [[nodiscard]] static constexpr system::SecurityDomainId to_security_domain(
      UserSessionKind kind) noexcept {
    switch (kind) {
      case UserSessionKind::Locked:
        return system::SecurityDomainId{kQuarantinedLockScreenDomainRaw};
      case UserSessionKind::PrimaryOwnerSession:
        return system::SecurityDomainId{kPrimaryOwnerDomainRaw};
      case UserSessionKind::DecoyPlausibleDeniabilitySession:
        return system::SecurityDomainId{kDecoySessionDomainRaw};
      case UserSessionKind::GuestReadOnlySession:
        return system::SecurityDomainId{kGuestReadOnlyDomainRaw};
    }
    return system::SecurityDomainId{kQuarantinedLockScreenDomainRaw};
  }

  [[nodiscard]] static constexpr foundation::Optional<UserSessionKind> from_security_domain(
      system::SecurityDomainId domain_id) noexcept {
    switch (domain_id.raw()) {
      case kQuarantinedLockScreenDomainRaw:
        return UserSessionKind::Locked;
      case kPrimaryOwnerDomainRaw:
        return UserSessionKind::PrimaryOwnerSession;
      case kDecoySessionDomainRaw:
        return UserSessionKind::DecoyPlausibleDeniabilitySession;
      case kGuestReadOnlyDomainRaw:
        return UserSessionKind::GuestReadOnlySession;
      default:
        return foundation::kNullOpt;
    }
  }

  [[nodiscard]] static constexpr SessionIsolationPolicy policy_for(
      UserSessionKind kind) noexcept {
    switch (kind) {
      case UserSessionKind::Locked:
        return SessionIsolationPolicy{
            UserSessionKind::Locked,
            to_security_domain(UserSessionKind::Locked),
            false,
            false,
            false,
            false,
            false,
            false,
            "/run/lockscreen",
        };
      case UserSessionKind::PrimaryOwnerSession:
        return SessionIsolationPolicy{
            UserSessionKind::PrimaryOwnerSession,
            to_security_domain(UserSessionKind::PrimaryOwnerSession),
            true,
            true,
            true,
            true,
            true,
            true,
            "/sd",
        };
      case UserSessionKind::DecoyPlausibleDeniabilitySession:
        return SessionIsolationPolicy{
            UserSessionKind::DecoyPlausibleDeniabilitySession,
            to_security_domain(UserSessionKind::DecoyPlausibleDeniabilitySession),
            true,
            true,
            true,
            false,
            false,
            true,
            "/sd/profiles/clean",
        };
      case UserSessionKind::GuestReadOnlySession:
        return SessionIsolationPolicy{
            UserSessionKind::GuestReadOnlySession,
            to_security_domain(UserSessionKind::GuestReadOnlySession),
            true,
            false,
            false,
            false,
            false,
            false,
            "/sd/public",
        };
    }
    return policy_for(UserSessionKind::Locked);
  }

  [[nodiscard]] static constexpr std::string_view session_kind_name(
      UserSessionKind kind) noexcept {
    switch (kind) {
      case UserSessionKind::Locked:
        return "Locked";
      case UserSessionKind::PrimaryOwnerSession:
        return "PrimaryOwnerSession";
      case UserSessionKind::DecoyPlausibleDeniabilitySession:
        return "DecoyPlausibleDeniabilitySession";
      case UserSessionKind::GuestReadOnlySession:
        return "GuestReadOnlySession";
    }
    return "Unknown";
  }
};

static_assert(SessionDomainMapper::to_security_domain(UserSessionKind::PrimaryOwnerSession) ==
              system::SecurityDomainId::default_user_domain());
static_assert(SessionDomainMapper::to_security_domain(
                  UserSessionKind::DecoyPlausibleDeniabilitySession) ==
              system::SecurityDomainId{2U});
static_assert(!SessionDomainMapper::policy_for(UserSessionKind::GuestReadOnlySession)
                   .allows_vault_unlock);

}  // namespace gbx::api::security
