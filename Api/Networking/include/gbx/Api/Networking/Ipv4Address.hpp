/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   Ipv4Address.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for ipv4 address.
 * Primary types: Ipv4Address, Ipv4Subnet.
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

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking {

// Deterministic `constexpr` 32-bit IPv4 address value type with strict RFC-compliant dotted-quad
// parsing (rejecting octal leading-zero ambiguity), formatting, address-scope classification, and
// CIDR prefix matching.
class Ipv4Address {
 public:
  static constexpr std::size_t kOctetCount = 4U;
  static constexpr std::size_t kMaxFormattedBytes = 15U;  // "255.255.255.255"

  constexpr Ipv4Address() noexcept = default;

  constexpr explicit Ipv4Address(std::uint32_t host_order_u32) noexcept
      : host_word_(host_order_u32) {}

  constexpr Ipv4Address(std::uint8_t octet0, std::uint8_t octet1, std::uint8_t octet2,
                        std::uint8_t octet3) noexcept
      : host_word_((static_cast<std::uint32_t>(octet0) << 24U) |
                   (static_cast<std::uint32_t>(octet1) << 16U) |
                   (static_cast<std::uint32_t>(octet2) << 8U) |
                   static_cast<std::uint32_t>(octet3)) {}

  [[nodiscard]] static constexpr Ipv4Address from_octets(std::array<std::uint8_t, 4U> raw) noexcept {
    return Ipv4Address{raw[0], raw[1], raw[2], raw[3]};
  }

  [[nodiscard]] static constexpr Ipv4Address from_network_endian_u32(
      std::uint32_t network_be) noexcept {
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
    return Ipv4Address{network_be};
#else
    return Ipv4Address{foundation::byte_swap_u32(network_be)};
#endif
  }

  [[nodiscard]] constexpr std::uint32_t to_network_endian_u32() const noexcept {
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
    return host_word_;
#else
    return foundation::byte_swap_u32(host_word_);
#endif
  }

  [[nodiscard]] static constexpr Ipv4Address any() noexcept { return Ipv4Address{0U, 0U, 0U, 0U}; }

  [[nodiscard]] static constexpr Ipv4Address loopback() noexcept {
    return Ipv4Address{127U, 0U, 0U, 1U};
  }

  [[nodiscard]] static constexpr Ipv4Address broadcast() noexcept {
    return Ipv4Address{255U, 255U, 255U, 255U};
  }

  [[nodiscard]] static constexpr Ipv4Address mdns_multicast() noexcept {
    return Ipv4Address{224U, 0U, 0U, 251U};
  }

  // Strict `constexpr` dotted-decimal parser (`"192.168.1.10"`). Rejects leading zeros (`"01"`),
  // non-digits, >3 octets, <3 dots, and values >255.
  [[nodiscard]] static constexpr foundation::Status try_parse(
      std::string_view text, Ipv4Address& out_address) noexcept {
    if (text.size() < 7U || text.size() > kMaxFormattedBytes) {
      return foundation::StatusCode::InvalidArgument;
    }

    std::array<std::uint8_t, 4U> parsed_octets{};
    std::size_t pos = 0U;

    for (std::size_t octet_idx = 0U; octet_idx < 4U; ++octet_idx) {
      if (pos >= text.size()) {
        return foundation::StatusCode::InvalidArgument;
      }
      std::uint32_t acc = 0U;
      std::size_t digit_count = 0U;
      const char first_ch = text[pos];
      while (pos < text.size() && text[pos] != '.') {
        const char ch = text[pos];
        if (ch < '0' || ch > '9') {
          return foundation::StatusCode::InvalidArgument;
        }
        acc = (acc * 10U) + static_cast<std::uint32_t>(ch - '0');
        ++digit_count;
        if (digit_count > 3U || acc > 255U) {
          return foundation::StatusCode::InvalidArgument;
        }
        ++pos;
      }
      if (digit_count == 0U || (digit_count > 1U && first_ch == '0')) {
        return foundation::StatusCode::InvalidArgument;
      }
      parsed_octets[octet_idx] = static_cast<std::uint8_t>(acc);

      if (octet_idx < 3U) {
        if (pos >= text.size() || text[pos] != '.') {
          return foundation::StatusCode::InvalidArgument;
        }
        ++pos;
      } else if (pos != text.size()) {
        return foundation::StatusCode::InvalidArgument;
      }
    }

    out_address = from_octets(parsed_octets);
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<Ipv4Address> parse(std::string_view text) noexcept {
    Ipv4Address parsed{};
    const foundation::Status st = try_parse(text, parsed);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return parsed;
  }

  [[nodiscard]] constexpr std::uint32_t to_host_u32() const noexcept { return host_word_; }

  [[nodiscard]] constexpr std::array<std::uint8_t, 4U> octets() const noexcept {
    return std::array<std::uint8_t, 4U>{
        static_cast<std::uint8_t>((host_word_ >> 24U) & 0xFFU),
        static_cast<std::uint8_t>((host_word_ >> 16U) & 0xFFU),
        static_cast<std::uint8_t>((host_word_ >> 8U) & 0xFFU),
        static_cast<std::uint8_t>(host_word_ & 0xFFU),
    };
  }

  template <std::size_t Capacity>
  [[nodiscard]] bool format_into(foundation::StaticString<Capacity>& out_text) const noexcept {
    const auto bytes = octets();
    for (std::size_t idx = 0U; idx < 4U; ++idx) {
      if (idx > 0U && !out_text.append_char('.')) {
        return false;
      }
      if (!out_text.append_unsigned(bytes[idx])) {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] foundation::StaticString<kMaxFormattedBytes> format() const noexcept {
    foundation::StaticString<kMaxFormattedBytes> formatted{};
    (void)format_into(formatted);
    return formatted;
  }

  // --- RFC Address-Scope Predicates ---

  [[nodiscard]] constexpr bool is_unspecified() const noexcept { return host_word_ == 0U; }

  [[nodiscard]] constexpr bool is_broadcast() const noexcept {
    return host_word_ == 0xFFFF'FFFFU;
  }

  // 127.0.0.0/8 (RFC 1122)
  [[nodiscard]] constexpr bool is_loopback() const noexcept {
    return matches_subnet(Ipv4Address{127U, 0U, 0U, 0U}, 8U);
  }

  // 10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16 (RFC 1918)
  [[nodiscard]] constexpr bool is_private() const noexcept {
    return matches_subnet(Ipv4Address{10U, 0U, 0U, 0U}, 8U) ||
           matches_subnet(Ipv4Address{172U, 16U, 0U, 0U}, 12U) ||
           matches_subnet(Ipv4Address{192U, 168U, 0U, 0U}, 16U);
  }

  // 169.254.0.0/16 (RFC 3927 APIPA link-local)
  [[nodiscard]] constexpr bool is_link_local() const noexcept {
    return matches_subnet(Ipv4Address{169U, 254U, 0U, 0U}, 16U);
  }

  // 100.64.0.0/10 (RFC 6598 Carrier-Grade NAT / overlay VPNs such as Tailscale to gearbox-bridge)
  [[nodiscard]] constexpr bool is_shared_cgnat() const noexcept {
    return matches_subnet(Ipv4Address{100U, 64U, 0U, 0U}, 10U);
  }

  // 224.0.0.0/4 (RFC 5771 IPv4 multicast)
  [[nodiscard]] constexpr bool is_multicast() const noexcept {
    return matches_subnet(Ipv4Address{224U, 0U, 0U, 0U}, 4U);
  }

  [[nodiscard]] static constexpr std::uint32_t prefix_length_to_mask(
      std::uint8_t prefix_length) noexcept {
    if (prefix_length == 0U) {
      return 0U;
    }
    if (prefix_length >= 32U) {
      return 0xFFFF'FFFFU;
    }
    return 0xFFFF'FFFFU << (32U - prefix_length);
  }

  [[nodiscard]] constexpr bool matches_mask(Ipv4Address network_address,
                                            Ipv4Address netmask) const noexcept {
    return (host_word_ & netmask.host_word_) == (network_address.host_word_ & netmask.host_word_);
  }

  [[nodiscard]] constexpr bool matches_subnet(Ipv4Address network_address,
                                              std::uint8_t prefix_length) const noexcept {
    if (prefix_length > 32U) {
      return false;
    }
    const std::uint32_t mask = prefix_length_to_mask(prefix_length);
    return (host_word_ & mask) == (network_address.host_word_ & mask);
  }

  [[nodiscard]] constexpr auto operator<=>(const Ipv4Address&) const noexcept = default;

 private:
  std::uint32_t host_word_{0U};
};

// IPv4 CIDR network prefix (`192.168.1.0/24`).
struct Ipv4Subnet {
  Ipv4Address network_address{};
  std::uint8_t prefix_length{32U};

  [[nodiscard]] static constexpr foundation::Status try_parse(
      std::string_view cidr_text, Ipv4Subnet& out_subnet) noexcept {
    const std::size_t slash = cidr_text.find('/');
    if (slash == std::string_view::npos || (slash + 1U) >= cidr_text.size()) {
      return foundation::StatusCode::InvalidArgument;
    }
    Ipv4Address addr{};
    const foundation::Status addr_st = Ipv4Address::try_parse(cidr_text.substr(0U, slash), addr);
    if (!addr_st.is_ok()) {
      return addr_st;
    }
    const std::string_view prefix_str = cidr_text.substr(slash + 1U);
    if (prefix_str.size() > 2U || (prefix_str.size() == 2U && prefix_str[0] == '0')) {
      return foundation::StatusCode::InvalidArgument;
    }
    std::uint32_t prefix_acc = 0U;
    for (const char ch : prefix_str) {
      if (ch < '0' || ch > '9') {
        return foundation::StatusCode::InvalidArgument;
      }
      prefix_acc = (prefix_acc * 10U) + static_cast<std::uint32_t>(ch - '0');
    }
    if (prefix_acc > 32U) {
      return foundation::StatusCode::OutOfRange;
    }
    const auto plen = static_cast<std::uint8_t>(prefix_acc);
    const std::uint32_t mask = Ipv4Address::prefix_length_to_mask(plen);
    out_subnet = Ipv4Subnet{Ipv4Address{addr.to_host_u32() & mask}, plen};
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<Ipv4Subnet> parse(
      std::string_view cidr_text) noexcept {
    Ipv4Subnet parsed{};
    const foundation::Status st = try_parse(cidr_text, parsed);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return parsed;
  }

  [[nodiscard]] constexpr Ipv4Address netmask() const noexcept {
    return Ipv4Address{Ipv4Address::prefix_length_to_mask(prefix_length)};
  }

  [[nodiscard]] constexpr bool contains(Ipv4Address candidate) const noexcept {
    return candidate.matches_subnet(network_address, prefix_length);
  }

  [[nodiscard]] constexpr bool operator==(const Ipv4Subnet&) const noexcept = default;
};

static_assert([]() constexpr {
  Ipv4Address parsed{};
  return Ipv4Address::try_parse("192.168.1.10", parsed).is_ok() && parsed.is_private() &&
         !parsed.is_loopback() &&
         parsed.matches_subnet(Ipv4Address{192U, 168U, 1U, 0U}, 24U) &&
         !parsed.matches_subnet(Ipv4Address{192U, 168U, 2U, 0U}, 24U);
}());

static_assert([]() constexpr {
  Ipv4Address bad{};
  return !Ipv4Address::try_parse("192.168.01.10", bad).is_ok() &&
         !Ipv4Address::try_parse("256.0.0.1", bad).is_ok();
}());

static_assert(Ipv4Address::loopback().is_loopback());
static_assert(Ipv4Address{169U, 254U, 12U, 34U}.is_link_local());

}  // namespace gbx::api::networking
