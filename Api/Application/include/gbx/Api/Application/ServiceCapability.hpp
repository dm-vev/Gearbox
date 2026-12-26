/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiApplication
 * File:   ServiceCapability.hpp
 *
 * Layer 2 application lifecycle, manifest, settings, and runtime API header for service capability.
 * Primary types: ServiceCapability, ServiceCapabilityInfo, ServiceCapabilityMask.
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
#include <string_view>

#include "gbx/Api/System/Process.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Optional.hpp"

namespace gbx::api::application {

// Typed user-space OS service capability bits mapped strictly onto bits [32..63] of the 64-bit
// kernel ProcessCapabilityMask (`bits [0..31]` are reserved for pure World0 kernel mechanisms).
enum class ServiceCapability : std::uint64_t {
  None = 0ULL,

  // Display, Input, Clipboard (`bits 32..35`)
  DisplayAccess = (1ULL << 32),
  InputConsume = (1ULL << 33),
  GlobalHotkeys = (1ULL << 34),
  ClipboardAccess = (1ULL << 35),

  // Networking & Dual-Protocol LoRa Mesh (`bits 36..40`)
  NetworkClient = (1ULL << 36),
  NetworkServer = (1ULL << 37),
  WifiControl = (1ULL << 38),
  MeshMessaging = (1ULL << 39),
  MeshRadioAdmin = (1ULL << 40),

  // Power, Audio, GNSS, Hardware Ports & Expansion Bus (`bits 41..47` + `bit 56`)
  PowerWakeLock = (1ULL << 41),
  ProfileControl = (1ULL << 42),
  AudioPlayback = (1ULL << 43),
  AudioCapture = (1ULL << 44),
  GnssLocation = (1ULL << 45),
  SerialHardware = (1ULL << 46),
  UsbModeControl = (1ULL << 47),

  // Security Vault, Cryptography, Panic Wipe (`bits 48..51`)
  VaultAccess = (1ULL << 48),
  TotpGenerate = (1ULL << 49),
  SshSign = (1ULL << 50),
  EmergencyWipe = (1ULL << 51),

  // OS Package, Configuration, Alerts, Invocation (`bits 52..55`)
  PackageAdmin = (1ULL << 52),
  SettingsWrite = (1ULL << 53),
  NotificationPost = (1ULL << 54),
  IntentDispatch = (1ULL << 55),

  // Dedicated high-privilege capability gating Grove / expansion GPIO (`ExpansionGpioClient`) and
  // external I2C peripheral probing (`I2cProbeClient`), distinct from UART `SerialHardware`.
  ExpansionBusHardware = (1ULL << 56),
};

inline constexpr std::uint64_t kUserServiceCapabilityBitWindow = 0xFFFF'FFFF'0000'0000ULL;
inline constexpr std::size_t kDefinedServiceCapabilityCount = 25U;

struct ServiceCapabilityInfo {
  ServiceCapability flag{ServiceCapability::None};
  std::string_view slug{};
  bool high_privilege{false};
};

[[nodiscard]] constexpr std::array<ServiceCapabilityInfo, kDefinedServiceCapabilityCount>
all_service_capabilities() noexcept {
  return {{
      {ServiceCapability::DisplayAccess, "display.access", false},
      {ServiceCapability::InputConsume, "input.consume", false},
      {ServiceCapability::GlobalHotkeys, "input.global_hotkeys", true},
      {ServiceCapability::ClipboardAccess, "clipboard.access", false},
      {ServiceCapability::NetworkClient, "net.client", false},
      {ServiceCapability::NetworkServer, "net.server", false},
      {ServiceCapability::WifiControl, "wifi.control", true},
      {ServiceCapability::MeshMessaging, "mesh.messaging", false},
      {ServiceCapability::MeshRadioAdmin, "mesh.radio_admin", true},
      {ServiceCapability::PowerWakeLock, "power.wake_lock", false},
      {ServiceCapability::ProfileControl, "power.profile_control", true},
      {ServiceCapability::AudioPlayback, "audio.playback", false},
      {ServiceCapability::AudioCapture, "audio.capture", true},
      {ServiceCapability::GnssLocation, "gnss.location", false},
      {ServiceCapability::SerialHardware, "serial.hardware", true},
      {ServiceCapability::UsbModeControl, "usb.mode_control", true},
      {ServiceCapability::VaultAccess, "security.vault_access", true},
      {ServiceCapability::TotpGenerate, "security.totp_generate", true},
      {ServiceCapability::SshSign, "security.ssh_sign", true},
      {ServiceCapability::EmergencyWipe, "security.emergency_wipe", true},
      {ServiceCapability::PackageAdmin, "system.package_admin", true},
      {ServiceCapability::SettingsWrite, "system.settings_write", true},
      {ServiceCapability::NotificationPost, "ui.notification_post", false},
      {ServiceCapability::IntentDispatch, "app.intent_dispatch", false},
      {ServiceCapability::ExpansionBusHardware, "hardware.expansion_bus", true},
  }};
}

[[nodiscard]] constexpr std::string_view service_capability_slug(
    ServiceCapability capability) noexcept {
  for (const auto& entry : all_service_capabilities()) {
    if (entry.flag == capability) {
      return entry.slug;
    }
  }
  return {};
}

[[nodiscard]] constexpr foundation::Optional<ServiceCapability> parse_service_capability(
    std::string_view slug) noexcept {
  if (slug.empty()) {
    return foundation::kNullOpt;
  }
  for (const auto& entry : all_service_capabilities()) {
    if (entry.slug == slug) {
      return entry.flag;
    }
  }
  return foundation::kNullOpt;
}

// Type-safe bitmask over `ServiceCapability` (`bits 32..63`) bridging cleanly into
// `system::ProcessCapabilityMask`.
class ServiceCapabilityMask : public foundation::Flags<ServiceCapability> {
 public:
  using Base = foundation::Flags<ServiceCapability>;
  using Base::Base;

  constexpr ServiceCapabilityMask() noexcept = default;
  constexpr ServiceCapabilityMask(Base base_flags) noexcept : Base(base_flags) {}

  [[nodiscard]] static constexpr ServiceCapabilityMask standard_interactive_app() noexcept {
    return ServiceCapabilityMask{ServiceCapability::DisplayAccess} |
           ServiceCapabilityMask{ServiceCapability::InputConsume} |
           ServiceCapabilityMask{ServiceCapability::ClipboardAccess} |
           ServiceCapabilityMask{ServiceCapability::NotificationPost} |
           ServiceCapabilityMask{ServiceCapability::IntentDispatch};
  }

  [[nodiscard]] static constexpr ServiceCapabilityMask from_process_capability_mask(
      system::ProcessCapabilityMask combined_mask) noexcept {
    return ServiceCapabilityMask{combined_mask.bits() & kUserServiceCapabilityBitWindow};
  }

  // Merges user-space service capabilities (`bits 32..63`) with low-level kernel capability bits
  // (`bits 0..31`) without ever allowing user-space flags to pollute kernel bits `[0..31]`.
  [[nodiscard]] constexpr system::ProcessCapabilityMask to_process_capability_mask(
      system::ProcessCapabilityMask kernel_capabilities = {}) const noexcept {
    const std::uint64_t clean_kernel =
        kernel_capabilities.bits() & (~kUserServiceCapabilityBitWindow);
    const std::uint64_t clean_service = bits() & kUserServiceCapabilityBitWindow;
    return system::ProcessCapabilityMask{clean_kernel | clean_service};
  }

  [[nodiscard]] constexpr bool contains_only_valid_user_bits() const noexcept {
    std::uint64_t known_union = 0ULL;
    for (const auto& entry : all_service_capabilities()) {
      known_union |= static_cast<std::uint64_t>(entry.flag);
    }
    return (bits() & (~known_union)) == 0ULL;
  }

  [[nodiscard]] constexpr bool requests_high_privilege() const noexcept {
    for (const auto& entry : all_service_capabilities()) {
      if (entry.high_privilege && has(entry.flag)) {
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] constexpr ServiceCapabilityMask operator|(
      ServiceCapabilityMask rhs) const noexcept {
    return ServiceCapabilityMask{static_cast<Base>(*this) | static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr ServiceCapabilityMask operator&(
      ServiceCapabilityMask rhs) const noexcept {
    return ServiceCapabilityMask{static_cast<Base>(*this) & static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr ServiceCapabilityMask operator~() const noexcept {
    return ServiceCapabilityMask{
        static_cast<std::uint64_t>((~static_cast<Base>(*this)).bits() &
                                   kUserServiceCapabilityBitWindow)};
  }

  constexpr ServiceCapabilityMask& operator|=(ServiceCapabilityMask rhs) noexcept {
    static_cast<Base&>(*this) |= static_cast<Base>(rhs);
    return *this;
  }

  constexpr ServiceCapabilityMask& operator&=(ServiceCapabilityMask rhs) noexcept {
    static_cast<Base&>(*this) &= static_cast<Base>(rhs);
    return *this;
  }

  [[nodiscard]] constexpr bool operator==(const ServiceCapabilityMask&) const noexcept = default;
};

[[nodiscard]] constexpr ServiceCapabilityMask operator|(ServiceCapability lhs,
                                                        ServiceCapability rhs) noexcept {
  return ServiceCapabilityMask{lhs} | ServiceCapabilityMask{rhs};
}

[[nodiscard]] constexpr ServiceCapabilityMask operator|(ServiceCapabilityMask lhs,
                                                        ServiceCapability rhs) noexcept {
  return lhs | ServiceCapabilityMask{rhs};
}

[[nodiscard]] constexpr ServiceCapabilityMask operator|(ServiceCapability lhs,
                                                        ServiceCapabilityMask rhs) noexcept {
  return ServiceCapabilityMask{lhs} | rhs;
}

static_assert((static_cast<std::uint64_t>(ServiceCapability::DisplayAccess) &
               kUserServiceCapabilityBitWindow) != 0ULL);
static_assert((static_cast<std::uint64_t>(ServiceCapability::IntentDispatch) &
               kUserServiceCapabilityBitWindow) != 0ULL);
static_assert((static_cast<std::uint64_t>(ServiceCapability::ExpansionBusHardware) &
               kUserServiceCapabilityBitWindow) != 0ULL);
static_assert(ServiceCapabilityMask::standard_interactive_app().contains_only_valid_user_bits());
static_assert(service_capability_slug(ServiceCapability::MeshRadioAdmin) == "mesh.radio_admin");
static_assert(service_capability_slug(ServiceCapability::ExpansionBusHardware) ==
              "hardware.expansion_bus");
static_assert(
    ServiceCapabilityMask{ServiceCapability::ExpansionBusHardware}.requests_high_privilege());

}  // namespace gbx::api::application
