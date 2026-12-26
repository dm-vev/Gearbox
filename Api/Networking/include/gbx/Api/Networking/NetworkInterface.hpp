/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   NetworkInterface.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for network interface.
 * Primary types: InterfaceKind, InterfaceLinkState, MacAddress, InterfaceTrafficCounters.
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
#include <span>
#include <string_view>

#include "gbx/Api/Networking/IpAddress.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking {

// Logical network interface media types supported on LilyGO T-Deck Plus & Linux Host Simulator.
enum class InterfaceKind : std::uint8_t {
  Loopback = 0,
  WifiStation = 1,
  UsbRNDIS = 2,
};

enum class InterfaceLinkState : std::uint8_t {
  Down = 0,
  Connecting = 1,
  AcquiringAddress = 2,
  Up = 3,
  Error = 4,
};

// IEEE 802 48-bit MAC address (`"AA:BB:CC:DD:EE:FF"`).
struct MacAddress {
  static constexpr std::size_t kByteCount = 6U;
  static constexpr std::size_t kFormattedBytes = 17U;

  std::array<std::uint8_t, kByteCount> octets{};

  [[nodiscard]] static constexpr foundation::Status try_parse(
      std::string_view text, MacAddress& out_mac) noexcept {
    if (text.size() != kFormattedBytes) {
      return foundation::StatusCode::InvalidArgument;
    }
    std::array<std::uint8_t, kByteCount> parsed{};
    for (std::size_t idx = 0U; idx < kByteCount; ++idx) {
      if (idx > 0U) {
        const char sep = text[(idx * 3U) - 1U];
        if (sep != ':' && sep != '-') {
          return foundation::StatusCode::InvalidArgument;
        }
      }
      const int hi = hex_nibble(text[idx * 3U]);
      const int lo = hex_nibble(text[(idx * 3U) + 1U]);
      if (hi < 0 || lo < 0) {
        return foundation::StatusCode::InvalidArgument;
      }
      parsed[idx] = static_cast<std::uint8_t>((static_cast<unsigned>(hi) << 4U) |
                                              static_cast<unsigned>(lo));
    }
    out_mac = MacAddress{parsed};
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<MacAddress> parse(std::string_view text) noexcept {
    MacAddress parsed{};
    const foundation::Status st = try_parse(text, parsed);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return parsed;
  }

  [[nodiscard]] foundation::StaticString<kFormattedBytes> format() const noexcept {
    static constexpr char kHex[] = "0123456789ABCDEF";
    foundation::StaticString<kFormattedBytes> out{};
    for (std::size_t idx = 0U; idx < kByteCount; ++idx) {
      if (idx > 0U) {
        (void)out.append_char(':');
      }
      (void)out.append_char(kHex[(octets[idx] >> 4U) & 0x0FU]);
      (void)out.append_char(kHex[octets[idx] & 0x0FU]);
    }
    return out;
  }

  [[nodiscard]] constexpr bool is_zero() const noexcept {
    for (const std::uint8_t b : octets) {
      if (b != 0U) {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] constexpr bool is_multicast() const noexcept { return (octets[0] & 0x01U) != 0U; }

  [[nodiscard]] constexpr bool is_locally_administered() const noexcept {
    return (octets[0] & 0x02U) != 0U;
  }

  [[nodiscard]] constexpr auto operator<=>(const MacAddress&) const noexcept = default;

 private:
  [[nodiscard]] static constexpr int hex_nibble(char ch) noexcept {
    if (ch >= '0' && ch <= '9') {
      return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
      return 10 + (ch - 'a');
    }
    if (ch >= 'A' && ch <= 'F') {
      return 10 + (ch - 'A');
    }
    return -1;
  }
};

struct InterfaceTrafficCounters {
  std::uint64_t rx_bytes{0ULL};
  std::uint64_t tx_bytes{0ULL};
  std::uint64_t rx_packets{0ULL};
  std::uint64_t tx_packets{0ULL};
  std::uint32_t rx_errors{0U};
  std::uint32_t tx_errors{0U};
};

// Zero-heap point-in-time snapshot of a network interface's addressing, link state, and counters.
struct NetworkInterfaceSnapshot {
  static constexpr std::size_t kMaxInterfaceNameBytes = 15U;
  static constexpr std::size_t kMaxDnsServers = 2U;

  std::uint32_t interface_index{0U};
  InterfaceKind kind{InterfaceKind::WifiStation};
  InterfaceLinkState link_state{InterfaceLinkState::Down};
  std::uint16_t mtu_bytes{1500U};
  std::uint8_t ipv4_prefix_length{0U};
  std::uint8_t dns_server_count{0U};
  foundation::StaticString<kMaxInterfaceNameBytes> interface_name{};
  MacAddress mac_address{};
  Ipv4Address ipv4_address{};
  Ipv4Address ipv4_gateway{};
  Ipv6Address ipv6_link_local{};
  std::array<IpAddress, kMaxDnsServers> dns_servers{};
  InterfaceTrafficCounters counters{};
  Ipv6Address ipv6_global{};
  std::uint8_t ipv6_global_prefix_length{0U};
  Ipv6Address ipv6_gateway{};

  [[nodiscard]] constexpr bool is_link_up() const noexcept {
    return link_state == InterfaceLinkState::Up;
  }

  [[nodiscard]] constexpr bool has_routable_ipv4() const noexcept {
    return is_link_up() && !ipv4_address.is_unspecified() && !ipv4_address.is_link_local();
  }

  [[nodiscard]] constexpr bool has_routable_ipv6() const noexcept {
    return is_link_up() && ipv6_global.is_routable_unicast();
  }

  [[nodiscard]] constexpr bool is_routable() const noexcept {
    return has_routable_ipv4() || has_routable_ipv6();
  }

  [[nodiscard]] std::span<const IpAddress> configured_dns_servers() const noexcept {
    const std::size_t clamped =
        (dns_server_count <= kMaxDnsServers) ? static_cast<std::size_t>(dns_server_count)
                                             : kMaxDnsServers;
    return std::span<const IpAddress>{dns_servers.data(), clamped};
  }
};

// Static inspector querying active user-space TCP/IP stack interfaces (used by Shell `ifconfig`,
// Settings diagnostics, and local WebDAV/SFTP server URL banner builders).
class NetworkInterfaces {
 public:
  NetworkInterfaces() = delete;

  [[nodiscard]] static foundation::Expected<std::size_t> enumerate(
      std::span<NetworkInterfaceSnapshot> out_snapshots) noexcept;

  [[nodiscard]] static foundation::Expected<NetworkInterfaceSnapshot> query_by_kind(
      InterfaceKind kind) noexcept;

  [[nodiscard]] static foundation::Expected<NetworkInterfaceSnapshot> default_egress() noexcept;
};

static_assert([]() constexpr {
  MacAddress mac{};
  return MacAddress::try_parse("24:0A:C4:12:34:56", mac).is_ok() && mac.octets[0] == 0x24U &&
         mac.octets[5] == 0x56U && !mac.is_multicast();
}());

static_assert([]() constexpr {
  NetworkInterfaceSnapshot snap{};
  snap.link_state = InterfaceLinkState::Up;
  snap.ipv6_global = Ipv6Address::from_hextets(0x2001U, 0x0DB8U, 0U, 0U, 0U, 0U, 0U, 1U);
  snap.ipv6_global_prefix_length = 64U;
  return !snap.has_routable_ipv4() && snap.has_routable_ipv6() && snap.is_routable();
}());

}  // namespace gbx::api::networking
