/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   Ipv6Address.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for ipv6 address.
 * Primary types: Ipv6Address.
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

#include "gbx/Api/Networking/Ipv4Address.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking {

// Deterministic `constexpr` 128-bit IPv6 address with full RFC 4291 / RFC 5952 parsing (including
// `::` zero compression and embedded IPv4-mapped tails) and canonical RFC 5952 formatting.
class Ipv6Address {
 public:
  static constexpr std::size_t kByteCount = 16U;
  static constexpr std::size_t kHextetCount = 8U;
  static constexpr std::size_t kMaxFormattedBytes = 45U;  // incl. "::ffff:255.255.255.255"

  constexpr Ipv6Address() noexcept = default;

  constexpr explicit Ipv6Address(std::array<std::uint8_t, kByteCount> network_bytes) noexcept
      : bytes_(network_bytes) {}

  [[nodiscard]] static constexpr Ipv6Address from_hextets(
      std::uint16_t h0, std::uint16_t h1, std::uint16_t h2, std::uint16_t h3,
      std::uint16_t h4, std::uint16_t h5, std::uint16_t h6, std::uint16_t h7) noexcept {
    return Ipv6Address{std::array<std::uint8_t, kByteCount>{
        static_cast<std::uint8_t>(h0 >> 8U), static_cast<std::uint8_t>(h0 & 0xFFU),
        static_cast<std::uint8_t>(h1 >> 8U), static_cast<std::uint8_t>(h1 & 0xFFU),
        static_cast<std::uint8_t>(h2 >> 8U), static_cast<std::uint8_t>(h2 & 0xFFU),
        static_cast<std::uint8_t>(h3 >> 8U), static_cast<std::uint8_t>(h3 & 0xFFU),
        static_cast<std::uint8_t>(h4 >> 8U), static_cast<std::uint8_t>(h4 & 0xFFU),
        static_cast<std::uint8_t>(h5 >> 8U), static_cast<std::uint8_t>(h5 & 0xFFU),
        static_cast<std::uint8_t>(h6 >> 8U), static_cast<std::uint8_t>(h6 & 0xFFU),
        static_cast<std::uint8_t>(h7 >> 8U), static_cast<std::uint8_t>(h7 & 0xFFU),
    }};
  }

  [[nodiscard]] static constexpr Ipv6Address from_ipv4_mapped(Ipv4Address v4_addr) noexcept {
    const auto v4_octets = v4_addr.octets();
    return Ipv6Address{std::array<std::uint8_t, kByteCount>{
        0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0xFFU, 0xFFU,
        v4_octets[0], v4_octets[1], v4_octets[2], v4_octets[3],
    }};
  }

  [[nodiscard]] static constexpr Ipv6Address any() noexcept { return Ipv6Address{}; }

  [[nodiscard]] static constexpr Ipv6Address loopback() noexcept {
    return from_hextets(0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U);
  }

  // ff02::fb (RFC 6762 mDNSv6 link-local multicast group)
  [[nodiscard]] static constexpr Ipv6Address mdns_multicast() noexcept {
    return from_hextets(0xFF02U, 0U, 0U, 0U, 0U, 0U, 0U, 0x00FBU);
  }

  [[nodiscard]] static constexpr foundation::Status try_parse(
      std::string_view text, Ipv6Address& out_address) noexcept {
    if (text.size() < 2U || text.size() > kMaxFormattedBytes) {
      return foundation::StatusCode::InvalidArgument;
    }

    std::array<std::uint16_t, kHextetCount> head_hextets{};
    std::array<std::uint16_t, kHextetCount> tail_hextets{};
    std::size_t head_count = 0U;
    std::size_t tail_count = 0U;
    bool seen_double_colon = false;

    std::size_t pos = 0U;
    if (text[0] == ':') {
      if (text[1] != ':') {
        return foundation::StatusCode::InvalidArgument;
      }
      seen_double_colon = true;
      pos = 2U;
      if (pos == text.size()) {
        out_address = any();
        return foundation::Status::ok();
      }
    }

    while (pos < text.size()) {
      std::size_t token_end = pos;
      bool contains_dot = false;
      while (token_end < text.size() && text[token_end] != ':') {
        if (text[token_end] == '.') {
          contains_dot = true;
        }
        ++token_end;
      }
      const std::string_view token = text.substr(pos, token_end - pos);
      if (token.empty()) {
        return foundation::StatusCode::InvalidArgument;
      }

      if (contains_dot) {
        if (token_end != text.size()) {
          return foundation::StatusCode::InvalidArgument;
        }
        Ipv4Address tail_v4{};
        const foundation::Status v4_st = Ipv4Address::try_parse(token, tail_v4);
        if (!v4_st.is_ok()) {
          return v4_st;
        }
        const auto v4_octs = tail_v4.octets();
        const auto hi_hextet = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(v4_octs[0]) << 8U) | v4_octs[1]);
        const auto lo_hextet = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(v4_octs[2]) << 8U) | v4_octs[3]);
        if (seen_double_colon) {
          if ((head_count + tail_count + 2U) > (kHextetCount - 1U)) {
            return foundation::StatusCode::InvalidArgument;
          }
          tail_hextets[tail_count++] = hi_hextet;
          tail_hextets[tail_count++] = lo_hextet;
        } else {
          if ((head_count + 2U) != kHextetCount) {
            return foundation::StatusCode::InvalidArgument;
          }
          head_hextets[head_count++] = hi_hextet;
          head_hextets[head_count++] = lo_hextet;
        }
        pos = token_end;
        break;
      }

      if (token.size() > 4U) {
        return foundation::StatusCode::InvalidArgument;
      }
      std::uint16_t hextet_val = 0U;
      for (const char ch : token) {
        int nibble = -1;
        if (ch >= '0' && ch <= '9') {
          nibble = ch - '0';
        } else if (ch >= 'a' && ch <= 'f') {
          nibble = 10 + (ch - 'a');
        } else if (ch >= 'A' && ch <= 'F') {
          nibble = 10 + (ch - 'A');
        } else {
          return foundation::StatusCode::InvalidArgument;
        }
        hextet_val = static_cast<std::uint16_t>((hextet_val << 4U) |
                                                static_cast<std::uint16_t>(nibble));
      }

      if (seen_double_colon) {
        if ((head_count + tail_count + 1U) > (kHextetCount - 1U)) {
          return foundation::StatusCode::InvalidArgument;
        }
        tail_hextets[tail_count++] = hextet_val;
      } else {
        if (head_count >= kHextetCount) {
          return foundation::StatusCode::InvalidArgument;
        }
        head_hextets[head_count++] = hextet_val;
      }

      pos = token_end;
      if (pos < text.size()) {
        ++pos;  // consume ':'
        if (pos == text.size()) {
          return foundation::StatusCode::InvalidArgument;
        }
        if (text[pos] == ':') {
          if (seen_double_colon) {
            return foundation::StatusCode::InvalidArgument;
          }
          seen_double_colon = true;
          ++pos;
          if (pos == text.size()) {
            break;
          }
        }
      }
    }

    if (!seen_double_colon && head_count != kHextetCount) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (seen_double_colon && (head_count + tail_count) >= kHextetCount) {
      return foundation::StatusCode::InvalidArgument;
    }

    std::array<std::uint16_t, kHextetCount> merged{};
    for (std::size_t idx = 0U; idx < head_count; ++idx) {
      merged[idx] = head_hextets[idx];
    }
    const std::size_t tail_start = kHextetCount - tail_count;
    for (std::size_t idx = 0U; idx < tail_count; ++idx) {
      merged[tail_start + idx] = tail_hextets[idx];
    }

    out_address = from_hextets(merged[0], merged[1], merged[2], merged[3], merged[4], merged[5],
                               merged[6], merged[7]);
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<Ipv6Address> parse(std::string_view text) noexcept {
    Ipv6Address parsed{};
    const foundation::Status st = try_parse(text, parsed);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return parsed;
  }

  [[nodiscard]] constexpr const std::array<std::uint8_t, kByteCount>& bytes() const noexcept {
    return bytes_;
  }

  [[nodiscard]] constexpr std::span<const std::uint8_t, kByteCount> span() const noexcept {
    return std::span<const std::uint8_t, kByteCount>{bytes_};
  }

  [[nodiscard]] constexpr std::array<std::uint16_t, kHextetCount> hextets() const noexcept {
    std::array<std::uint16_t, kHextetCount> result{};
    for (std::size_t idx = 0U; idx < kHextetCount; ++idx) {
      result[idx] = static_cast<std::uint16_t>(
          (static_cast<std::uint16_t>(bytes_[idx * 2U]) << 8U) | bytes_[(idx * 2U) + 1U]);
    }
    return result;
  }

  // Canonical RFC 5952 formatter: lowercase hex, leading zeros omitted per hextet, longest run of
  // >= 2 consecutive zero hextets collapsed to `::`, and `::ffff:a.b.c.d` for IPv4-mapped addresses.
  template <std::size_t Capacity>
  [[nodiscard]] bool format_into(foundation::StaticString<Capacity>& out_text) const noexcept {
    if (is_ipv4_mapped()) {
      if (!out_text.append("::ffff:")) {
        return false;
      }
      const Ipv4Address mapped{bytes_[12], bytes_[13], bytes_[14], bytes_[15]};
      return mapped.format_into(out_text);
    }

    const auto groups = hextets();
    std::size_t best_zero_start = kHextetCount;
    std::size_t best_zero_len = 0U;
    std::size_t current_start = 0U;
    std::size_t current_len = 0U;

    for (std::size_t idx = 0U; idx < kHextetCount; ++idx) {
      if (groups[idx] == 0U) {
        if (current_len == 0U) {
          current_start = idx;
        }
        ++current_len;
        if (current_len >= 2U && current_len > best_zero_len) {
          best_zero_start = current_start;
          best_zero_len = current_len;
        }
      } else {
        current_len = 0U;
      }
    }

    std::size_t idx = 0U;
    while (idx < kHextetCount) {
      if (best_zero_len >= 2U && idx == best_zero_start) {
        if (!out_text.append("::")) {
          return false;
        }
        idx += best_zero_len;
        continue;
      }
      if (idx > 0U && !(best_zero_len >= 2U && idx == (best_zero_start + best_zero_len))) {
        if (!out_text.append_char(':')) {
          return false;
        }
      }
      if (!append_lowercase_hextet(groups[idx], out_text)) {
        return false;
      }
      ++idx;
    }
    return true;
  }

  [[nodiscard]] foundation::StaticString<kMaxFormattedBytes> format() const noexcept {
    foundation::StaticString<kMaxFormattedBytes> formatted{};
    (void)format_into(formatted);
    return formatted;
  }

  // --- RFC 4291 Scope & Mapping Predicates ---

  [[nodiscard]] constexpr bool is_unspecified() const noexcept {
    for (const std::uint8_t b : bytes_) {
      if (b != 0U) {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] constexpr bool is_loopback() const noexcept {
    for (std::size_t idx = 0U; idx < 15U; ++idx) {
      if (bytes_[idx] != 0U) {
        return false;
      }
    }
    return bytes_[15] == 1U;
  }

  // fe80::/10
  [[nodiscard]] constexpr bool is_link_local() const noexcept {
    return bytes_[0] == 0xFEU && (bytes_[1] & 0xC0U) == 0x80U;
  }

  // fc00::/7 (Unique Local Unicast, IPv6 counterpart to RFC 1918 private LANs)
  [[nodiscard]] constexpr bool is_unique_local() const noexcept {
    return (bytes_[0] & 0xFEU) == 0xFCU;
  }

  // 2000::/3 (RFC 4291 Global Unicast)
  [[nodiscard]] constexpr bool is_global_unicast() const noexcept {
    return (bytes_[0] & 0xE0U) == 0x20U;
  }

  // Routable unicast address (Global Unicast `2000::/3`, Unique Local `fc00::/7`, or non-link-local
  // IPv4-mapped unicast), suitable for internet or private LAN/VPN routing without a link `%zone`.
  [[nodiscard]] constexpr bool is_routable_unicast() const noexcept {
    return !is_unspecified() && !is_loopback() && !is_link_local() && !is_multicast();
  }

  // ff00::/8
  [[nodiscard]] constexpr bool is_multicast() const noexcept { return bytes_[0] == 0xFFU; }

  // ::ffff:0:0/96
  [[nodiscard]] constexpr bool is_ipv4_mapped() const noexcept {
    for (std::size_t idx = 0U; idx < 10U; ++idx) {
      if (bytes_[idx] != 0U) {
        return false;
      }
    }
    return bytes_[10] == 0xFFU && bytes_[11] == 0xFFU;
  }

  [[nodiscard]] foundation::Optional<Ipv4Address> mapped_ipv4() const noexcept {
    if (!is_ipv4_mapped()) {
      return foundation::kNullOpt;
    }
    return Ipv4Address{bytes_[12], bytes_[13], bytes_[14], bytes_[15]};
  }

  [[nodiscard]] constexpr auto operator<=>(const Ipv6Address&) const noexcept = default;

 private:
  template <std::size_t Capacity>
  [[nodiscard]] static bool append_lowercase_hextet(
      std::uint16_t value, foundation::StaticString<Capacity>& out_text) noexcept {
    static constexpr char kHex[] = "0123456789abcdef";
    char scratch[4]{};
    std::size_t count = 0U;
    std::uint16_t rem = value;
    do {
      scratch[count++] = kHex[rem & 0x0FU];
      rem >>= 4U;
    } while (rem != 0U);
    while (count > 0U) {
      if (!out_text.append_char(scratch[--count])) {
        return false;
      }
    }
    return true;
  }

  std::array<std::uint8_t, kByteCount> bytes_{};
};

static_assert(Ipv6Address::loopback().is_loopback());
static_assert(Ipv6Address::any().is_unspecified());
static_assert([]() constexpr {
  Ipv6Address parsed{};
  return Ipv6Address::try_parse("fe80::1ff:fe23:4567:890a", parsed).is_ok() &&
         parsed.is_link_local();
}());
static_assert([]() constexpr {
  Ipv6Address mapped{};
  return Ipv6Address::try_parse("::ffff:192.168.1.10", mapped).is_ok() && mapped.is_ipv4_mapped();
}());

}  // namespace gbx::api::networking
