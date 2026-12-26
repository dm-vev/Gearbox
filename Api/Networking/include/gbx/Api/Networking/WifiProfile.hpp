/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   WifiProfile.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for wifi profile.
 * Primary types: WifiProfileIdTag, WifiSecurityMode, WifiScanEntry, WifiStaticIpv4Configuration.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Networking/Ipv4Address.hpp"
#include "gbx/Api/Networking/NetworkInterface.hpp"
#include "gbx/Api/Security/KeyStoreClient.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::networking {

struct WifiProfileIdTag {};
using WifiProfileId = foundation::StrongId<WifiProfileIdTag, std::uint32_t>;

// IEEE 802.11i / WPA3 authentication modes supported by the ESP32-S3 2.4 GHz station radio.
enum class WifiSecurityMode : std::uint8_t {
  Open = 0,
  Wpa2Psk = 1,
  Wpa3Sae = 2,
  Wpa2Enterprise = 3,
};

[[nodiscard]] constexpr std::string_view wifi_security_mode_name(WifiSecurityMode mode) noexcept {
  switch (mode) {
    case WifiSecurityMode::Open: return "Open";
    case WifiSecurityMode::Wpa2Psk: return "WPA2-PSK";
    case WifiSecurityMode::Wpa3Sae: return "WPA3-SAE";
    case WifiSecurityMode::Wpa2Enterprise: return "WPA2-Enterprise";
  }
  return "Unknown";
}

// Single 2.4 GHz access point entry discovered during an on-demand Wi-Fi scan.
struct WifiScanEntry {
  static constexpr std::size_t kMaxSsidBytes = 32U;

  foundation::StaticString<kMaxSsidBytes> ssid{};
  MacAddress bssid{};
  std::int8_t rssi_dbm{-100};
  std::uint8_t channel{1U};  // 2.4 GHz channels 1..14
  WifiSecurityMode security_mode{WifiSecurityMode::Wpa2Psk};
  bool hidden_ssid{false};
  bool known_saved_profile{false};

  // Maps raw dBm RSSI onto a deterministic `[0 .. 4]` signal-strength bar level for the 320x240
  // top status bar and network picker UI.
  [[nodiscard]] constexpr std::uint8_t signal_bars() const noexcept {
    if (rssi_dbm >= -55) {
      return 4U;
    }
    if (rssi_dbm >= -66) {
      return 3U;
    }
    if (rssi_dbm >= -77) {
      return 2U;
    }
    if (rssi_dbm >= -88) {
      return 1U;
    }
    return 0U;
  }
};

struct WifiStaticIpv4Configuration {
  Ipv4Address local_address{};
  std::uint8_t prefix_length{24U};
  Ipv4Address gateway{};
  Ipv4Address primary_dns{};
  Ipv4Address secondary_dns{};

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (local_address.is_unspecified() || prefix_length == 0U || prefix_length > 32U) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }
};

// Saved Wi-Fi network profile persisted by `WifiManager`.
// SECURITY INVARIANT: Plaintext WPA2/WPA3 passphrases and EAP secrets are NEVER stored inside
// `WifiProfile`! Instead, `credential_key_slot` references a non-exportable hardware-salted
// `security::KeySlotId` (`KeyUsage::WifiCredential`) in `Api/Security/KeyStoreClient`.
struct WifiProfile {
  static constexpr std::size_t kMaxSsidBytes = 32U;
  static constexpr std::size_t kMaxEnterpriseIdentityBytes = 63U;

  WifiProfileId profile_id{};
  foundation::StaticString<kMaxSsidBytes> ssid{};
  WifiSecurityMode security_mode{WifiSecurityMode::Wpa2Psk};
  security::KeySlotId credential_key_slot{};
  foundation::StaticString<kMaxEnterpriseIdentityBytes> enterprise_identity{};
  foundation::Optional<MacAddress> pinned_bssid{foundation::kNullOpt};
  foundation::Optional<WifiStaticIpv4Configuration> static_ipv4{foundation::kNullOpt};
  std::uint8_t auto_connect_priority{100U};  // Higher connects first when multiple APs are in range
  bool auto_connect_on_burst{true};
  bool hidden_ssid{false};

  [[nodiscard]] constexpr bool requires_credential_slot() const noexcept {
    return security_mode != WifiSecurityMode::Open;
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (ssid.empty() || ssid.size() > kMaxSsidBytes) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (requires_credential_slot() && !credential_key_slot.is_valid()) {
      return foundation::StatusCode::KeyNotFound;
    }
    if (security_mode == WifiSecurityMode::Wpa2Enterprise && enterprise_identity.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (static_ipv4.has_value()) {
      return static_ipv4.value().validate();
    }
    return foundation::Status::ok();
  }
};

static_assert(WifiScanEntry{{}, {}, -52, 6U, WifiSecurityMode::Wpa3Sae, false, true}.signal_bars() ==
              4U);
static_assert(WifiScanEntry{{}, {}, -92, 1U, WifiSecurityMode::Wpa2Psk, false, false}.signal_bars() ==
              0U);

}  // namespace gbx::api::networking
