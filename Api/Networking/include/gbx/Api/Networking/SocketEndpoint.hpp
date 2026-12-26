/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   SocketEndpoint.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for socket endpoint.
 * Primary types: SocketEndpoint.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Networking/IpAddress.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking {

// Transport-layer endpoint pairing an `IpAddress` (IPv4 or IPv6) with a 16-bit TCP/UDP port and
// optional IPv6 link-local interface zone `scope_id`.
// Parses and formats canonical RFC 3986 / RFC 6874 notation (`"192.168.1.10:8443"`,
// `"[2001:db8::1]:8443"`, `"[fe80::1%2]:8443"`, and URI-escaped `"[fe80::1%252]:8443"`).
class SocketEndpoint {
 public:
  // "[<45-char-ipv6>%4294967295]:65535" -> max 64 chars; 67U provides aligned margin.
  static constexpr std::size_t kMaxFormattedBytes = 67U;

  constexpr SocketEndpoint() noexcept = default;

  constexpr SocketEndpoint(IpAddress endpoint_address, std::uint16_t endpoint_port,
                           std::uint32_t ipv6_scope_id = 0U) noexcept
      : address_(endpoint_address),
        port_(endpoint_port),
        scope_id_(endpoint_address.is_v6() ? ipv6_scope_id : 0U) {}

  [[nodiscard]] static constexpr SocketEndpoint loopback_v4(std::uint16_t endpoint_port) noexcept {
    return SocketEndpoint{Ipv4Address::loopback(), endpoint_port};
  }

  [[nodiscard]] static constexpr SocketEndpoint any_v4(std::uint16_t endpoint_port) noexcept {
    return SocketEndpoint{Ipv4Address::any(), endpoint_port};
  }

  [[nodiscard]] static constexpr SocketEndpoint loopback_v6(std::uint16_t endpoint_port) noexcept {
    return SocketEndpoint{Ipv6Address::loopback(), endpoint_port};
  }

  [[nodiscard]] static constexpr SocketEndpoint any_v6(std::uint16_t endpoint_port) noexcept {
    return SocketEndpoint{Ipv6Address::any(), endpoint_port};
  }

  [[nodiscard]] static constexpr foundation::Status try_parse(
      std::string_view text, SocketEndpoint& out_endpoint) noexcept {
    if (text.size() < 3U || text.size() > kMaxFormattedBytes) {
      return foundation::StatusCode::InvalidArgument;
    }

    IpAddress parsed_ip{};
    std::string_view port_part{};
    std::uint32_t parsed_scope_id = 0U;

    if (text.front() == '[') {
      const std::size_t close_bracket = text.find(']');
      if (close_bracket == std::string_view::npos || (close_bracket + 2U) > text.size() ||
          text[close_bracket + 1U] != ':') {
        return foundation::StatusCode::InvalidArgument;
      }
      const std::string_view inside_brackets = text.substr(1U, close_bracket - 1U);
      if (inside_brackets.empty()) {
        return foundation::StatusCode::InvalidArgument;
      }

      std::string_view v6_part = inside_brackets;
      const std::size_t percent_pos = inside_brackets.find('%');
      if (percent_pos != std::string_view::npos) {
        v6_part = inside_brackets.substr(0U, percent_pos);
        std::string_view zone_part = inside_brackets.substr(percent_pos + 1U);
        // Support RFC 6874 `%25<zone_id>` URI percent-encoding in addition to `%<zone_id>`.
        if (zone_part.size() > 2U && zone_part[0] == '2' && zone_part[1] == '5') {
          zone_part = zone_part.substr(2U);
        }
        if (zone_part.empty() || zone_part.size() > 10U ||
            (zone_part.size() > 1U && zone_part.front() == '0')) {
          return foundation::StatusCode::InvalidArgument;
        }
        std::uint64_t scope_acc = 0ULL;
        for (const char ch : zone_part) {
          if (ch < '0' || ch > '9') {
            return foundation::StatusCode::InvalidArgument;
          }
          scope_acc = (scope_acc * 10ULL) + static_cast<std::uint64_t>(ch - '0');
          if (scope_acc > 0xFFFF'FFFFULL) {
            return foundation::StatusCode::OutOfRange;
          }
        }
        parsed_scope_id = static_cast<std::uint32_t>(scope_acc);
      }

      Ipv6Address v6{};
      const foundation::Status ip_st = Ipv6Address::try_parse(v6_part, v6);
      if (!ip_st.is_ok()) {
        return ip_st;
      }
      parsed_ip = IpAddress{v6};
      port_part = text.substr(close_bracket + 2U);
    } else {
      const std::size_t colon = text.rfind(':');
      if (colon == std::string_view::npos || colon == 0U || (colon + 1U) >= text.size()) {
        return foundation::StatusCode::InvalidArgument;
      }
      // Unbracketed endpoints must be IPv4 (`a.b.c.d:port`), never ambiguous bare IPv6.
      if (text.substr(0U, colon).find(':') != std::string_view::npos) {
        return foundation::StatusCode::InvalidArgument;
      }
      Ipv4Address v4{};
      const foundation::Status ip_st = Ipv4Address::try_parse(text.substr(0U, colon), v4);
      if (!ip_st.is_ok()) {
        return ip_st;
      }
      parsed_ip = IpAddress{v4};
      port_part = text.substr(colon + 1U);
    }

    if (port_part.empty() || port_part.size() > 5U ||
        (port_part.size() > 1U && port_part.front() == '0')) {
      return foundation::StatusCode::InvalidArgument;
    }
    std::uint32_t port_acc = 0U;
    for (const char ch : port_part) {
      if (ch < '0' || ch > '9') {
        return foundation::StatusCode::InvalidArgument;
      }
      port_acc = (port_acc * 10U) + static_cast<std::uint32_t>(ch - '0');
    }
    if (port_acc > 65'535U) {
      return foundation::StatusCode::OutOfRange;
    }

    out_endpoint = SocketEndpoint{parsed_ip, static_cast<std::uint16_t>(port_acc), parsed_scope_id};
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<SocketEndpoint> parse(std::string_view text) noexcept {
    SocketEndpoint parsed{};
    const foundation::Status st = try_parse(text, parsed);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return parsed;
  }

  [[nodiscard]] constexpr const IpAddress& address() const noexcept { return address_; }
  [[nodiscard]] constexpr IpFamily family() const noexcept { return address_.family(); }
  [[nodiscard]] constexpr std::uint16_t port() const noexcept { return port_; }
  [[nodiscard]] constexpr std::uint32_t scope_id() const noexcept { return scope_id_; }

  [[nodiscard]] constexpr SocketEndpoint with_scope_id(std::uint32_t ipv6_scope_id) const noexcept {
    return SocketEndpoint{address_, port_, ipv6_scope_id};
  }

  template <std::size_t Capacity>
  [[nodiscard]] bool format_into(foundation::StaticString<Capacity>& out_text) const noexcept {
    if (address_.is_v6()) {
      if (!out_text.append_char('[')) {
        return false;
      }
      if (!address_.format_into(out_text)) {
        return false;
      }
      if (scope_id_ != 0U) {
        if (!out_text.append_char('%') || !out_text.append_unsigned(scope_id_)) {
          return false;
        }
      }
      if (!out_text.append("]:")) {
        return false;
      }
    } else {
      if (!address_.format_into(out_text)) {
        return false;
      }
      if (!out_text.append_char(':')) {
        return false;
      }
    }
    return out_text.append_unsigned(port_);
  }

  [[nodiscard]] foundation::StaticString<kMaxFormattedBytes> format() const noexcept {
    foundation::StaticString<kMaxFormattedBytes> formatted{};
    (void)format_into(formatted);
    return formatted;
  }

  [[nodiscard]] constexpr auto operator<=>(const SocketEndpoint&) const noexcept = default;

 private:
  IpAddress address_{};
  std::uint16_t port_{0U};
  std::uint32_t scope_id_{0U};
};

static_assert([]() constexpr {
  SocketEndpoint ep4{};
  SocketEndpoint ep6{};
  SocketEndpoint ep6_scoped{};
  SocketEndpoint ep6_rfc6874{};
  return SocketEndpoint::try_parse("192.168.1.10:8443", ep4).is_ok() && ep4.port() == 8443U &&
         ep4.address().is_v4() && SocketEndpoint::try_parse("[fe80::1]:2222", ep6).is_ok() &&
         ep6.port() == 2222U && ep6.address().is_v6() && ep6.scope_id() == 0U &&
         SocketEndpoint::try_parse("[fe80::1%3]:8443", ep6_scoped).is_ok() &&
         ep6_scoped.scope_id() == 3U && ep6_scoped.port() == 8443U &&
         SocketEndpoint::try_parse("[fe80::1%253]:8443", ep6_rfc6874).is_ok() &&
         ep6_rfc6874 == ep6_scoped;
}());

static_assert([]() constexpr {
  SocketEndpoint bad{};
  return !SocketEndpoint::try_parse("fe80::1:8443", bad).is_ok() &&
         !SocketEndpoint::try_parse("[fe80::1%]:8443", bad).is_ok() &&
         !SocketEndpoint::try_parse("[fe80::1%01]:8443", bad).is_ok() &&
         !SocketEndpoint::try_parse("127.0.0.1:70000", bad).is_ok();
}());

}  // namespace gbx::api::networking
