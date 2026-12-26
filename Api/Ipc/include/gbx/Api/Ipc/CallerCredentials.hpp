/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiIpc
 * File:   CallerCredentials.hpp
 *
 * Layer 2 inter-process messaging, RPC, pulse, and event-bus API header for caller credentials.
 * Primary types: CallerTrustTier, CallerCredentials.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstdint>
#include <type_traits>

#include "gbx/Api/System/Process.hpp"
#include "gbx/Api/System/Thread.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::ipc {

// Cryptographic trust tier of a loaded `.gbx` executable image stamped by the kernel loader.
enum class CallerTrustTier : std::uint8_t {
  UntrustedPackage = 0,
  DeveloperSigned = 1,
  VerifiedApplication = 2,
  SystemEnvironmentDaemon = 3,
  KernelInternal = 4,
};

// Unforgeable kernel-stamped caller identity delivered to servers on synchronous RPC requests
// and VirtualFileSystem ResourceServer transactions.
struct CallerCredentials {
  system::ProcessId sender_process_id{};
  system::ThreadId sender_thread_id{};
  system::SecurityDomainId security_domain_id{system::SecurityDomainId::default_user_domain()};
  std::uint32_t principal_id{0};
  CallerTrustTier trust_tier{CallerTrustTier::UntrustedPackage};
  std::uint8_t inherited_priority{static_cast<std::uint8_t>(system::ThreadPriority::Normal)};
  std::uint16_t flags{0};
  system::ProcessCapabilityMask effective_capability_mask{};
  std::uint64_t package_hash64{0ULL};

  [[nodiscard]] constexpr bool is_valid() const noexcept {
    return sender_process_id.is_valid();
  }

  [[nodiscard]] constexpr bool has_capability(system::ProcessCapability bit) const noexcept {
    return effective_capability_mask.has(bit);
  }

  [[nodiscard]] constexpr bool has_all_capabilities(
      system::ProcessCapabilityMask required_mask) const noexcept {
    return effective_capability_mask.has_all(required_mask);
  }

  [[nodiscard]] constexpr bool has_any_capability(
      system::ProcessCapabilityMask candidate_mask) const noexcept {
    return effective_capability_mask.has_any(candidate_mask);
  }

  // Checks user-space service capability token bits `[32..63]` (`service_bit_index` in `0..31`).
  [[nodiscard]] constexpr bool has_service_capability(
      std::uint8_t service_bit_index) const noexcept {
    if (service_bit_index >= 32U) {
      return false;
    }
    const system::ProcessCapabilityMask bit =
        system::ProcessCapabilityMask::user_service_bit(service_bit_index);
    return !bit.empty() && effective_capability_mask.has_all(bit);
  }

  [[nodiscard]] constexpr bool is_system_domain() const noexcept {
    return security_domain_id.is_system_domain();
  }

  [[nodiscard]] constexpr bool matches_security_domain(
      system::SecurityDomainId target_domain) const noexcept {
    return security_domain_id.is_system_domain() || (security_domain_id == target_domain);
  }

  [[nodiscard]] constexpr bool meets_trust_tier(CallerTrustTier minimum_tier) const noexcept {
    return static_cast<std::uint8_t>(trust_tier) >= static_cast<std::uint8_t>(minimum_tier);
  }

  // Unified authorization gate verifying required capabilities, security domain isolation,
  // and minimum package trust tier in a single deterministic check.
  [[nodiscard]] constexpr foundation::Status authorize(
      system::ProcessCapabilityMask required_capabilities,
      foundation::Optional<system::SecurityDomainId> enforced_domain = foundation::kNullOpt,
      CallerTrustTier minimum_trust = CallerTrustTier::UntrustedPackage) const noexcept {
    if (!is_valid()) {
      return foundation::StatusCode::AuthenticationFailed;
    }
    if (!meets_trust_tier(minimum_trust)) {
      return foundation::StatusCode::AccessDenied;
    }
    if (enforced_domain.has_value() && !matches_security_domain(enforced_domain.value())) {
      return foundation::StatusCode::CapabilityScopeViolation;
    }
    if (!required_capabilities.empty() && !has_all_capabilities(required_capabilities)) {
      return foundation::StatusCode::CapabilityMissing;
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] constexpr bool operator==(const CallerCredentials&) const noexcept = default;
};

static_assert(std::is_trivially_copyable_v<CallerCredentials>);

}  // namespace gbx::api::ipc
