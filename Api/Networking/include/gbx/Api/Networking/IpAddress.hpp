/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   IpAddress.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for ip address.
 * Primary types: IpFamily, IpAddress.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Networking/Ipv4Address.hpp"
#include "gbx/Api/Networking/Ipv6Address.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Variant.hpp"

namespace gbx::api::networking {

enum class IpFamily : std::uint8_t {
  V4 = 4,
  V6 = 6,
};

// Tagged `Ipv4Address` / `Ipv6Address` sum type supporting both `constexpr` value algebra and
// `foundation::Variant<Ipv4Address, Ipv6Address>` pattern visitation.
class IpAddress {
 public:
  static constexpr std::size_t kMaxFormattedBytes = Ipv6Address::kMaxFormattedBytes;

  constexpr IpAddress() noexcept : family_(IpFamily::V4), v4_(Ipv4Address::any()) {}
  constexpr IpAddress(Ipv4Address v4_address) noexcept : family_(IpFamily::V4), v4_(v4_address) {}
  constexpr IpAddress(Ipv6Address v6_address) noexcept : family_(IpFamily::V6), v6_(v6_address) {}

  [[nodiscard]] static constexpr IpAddress loopback(IpFamily family = IpFamily::V4) noexcept {
    return (family == IpFamily::V6) ? IpAddress{Ipv6Address::loopback()}
                                    : IpAddress{Ipv4Address::loopback()};
  }

  [[nodiscard]] static constexpr IpAddress any(IpFamily family = IpFamily::V4) noexcept {
    return (family == IpFamily::V6) ? IpAddress{Ipv6Address::any()}
                                    : IpAddress{Ipv4Address::any()};
  }

  [[nodiscard]] static constexpr foundation::Status try_parse(
      std::string_view text, IpAddress& out_address) noexcept {
    if (text.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (text.find(':') != std::string_view::npos) {
      Ipv6Address v6{};
      const foundation::Status st = Ipv6Address::try_parse(text, v6);
      if (!st.is_ok()) {
        return st;
      }
      out_address = IpAddress{v6};
      return foundation::Status::ok();
    }
    Ipv4Address v4{};
    const foundation::Status st = Ipv4Address::try_parse(text, v4);
    if (!st.is_ok()) {
      return st;
    }
    out_address = IpAddress{v4};
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<IpAddress> parse(std::string_view text) noexcept {
    IpAddress parsed{};
    const foundation::Status st = try_parse(text, parsed);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return parsed;
  }

  [[nodiscard]] constexpr IpFamily family() const noexcept { return family_; }
  [[nodiscard]] constexpr bool is_v4() const noexcept { return family_ == IpFamily::V4; }
  [[nodiscard]] constexpr bool is_v6() const noexcept { return family_ == IpFamily::V6; }

  [[nodiscard]] constexpr const Ipv4Address* get_v4_if() const noexcept {
    return is_v4() ? &v4_ : nullptr;
  }

  [[nodiscard]] constexpr const Ipv6Address* get_v6_if() const noexcept {
    return is_v6() ? &v6_ : nullptr;
  }

  [[nodiscard]] foundation::Optional<Ipv4Address> as_v4() const noexcept {
    if (is_v4()) {
      return v4_;
    }
    return foundation::kNullOpt;
  }

  [[nodiscard]] foundation::Optional<Ipv6Address> as_v6() const noexcept {
    if (is_v6()) {
      return v6_;
    }
    return foundation::kNullOpt;
  }

  [[nodiscard]] foundation::Variant<Ipv4Address, Ipv6Address> to_variant() const noexcept {
    if (is_v4()) {
      return foundation::Variant<Ipv4Address, Ipv6Address>{v4_};
    }
    return foundation::Variant<Ipv4Address, Ipv6Address>{v6_};
  }

  template <std::size_t Capacity>
  [[nodiscard]] bool format_into(foundation::StaticString<Capacity>& out_text) const noexcept {
    return is_v4() ? v4_.format_into(out_text) : v6_.format_into(out_text);
  }

  [[nodiscard]] foundation::StaticString<kMaxFormattedBytes> format() const noexcept {
    foundation::StaticString<kMaxFormattedBytes> out{};
    (void)format_into(out);
    return out;
  }

  [[nodiscard]] constexpr bool is_unspecified() const noexcept {
    return is_v4() ? v4_.is_unspecified() : v6_.is_unspecified();
  }

  [[nodiscard]] constexpr bool is_loopback() const noexcept {
    return is_v4() ? v4_.is_loopback() : v6_.is_loopback();
  }

  [[nodiscard]] constexpr bool is_link_local() const noexcept {
    return is_v4() ? v4_.is_link_local() : v6_.is_link_local();
  }

  [[nodiscard]] constexpr bool is_private_or_unique_local() const noexcept {
    return is_v4() ? (v4_.is_private() || v4_.is_shared_cgnat()) : v6_.is_unique_local();
  }

  [[nodiscard]] constexpr bool is_multicast() const noexcept {
    return is_v4() ? v4_.is_multicast() : v6_.is_multicast();
  }

  [[nodiscard]] constexpr std::strong_ordering operator<=>(const IpAddress& other) const noexcept {
    if (const auto fam_cmp = (family_ <=> other.family_); fam_cmp != 0) {
      return fam_cmp;
    }
    return is_v4() ? (v4_ <=> other.v4_) : (v6_ <=> other.v6_);
  }

  [[nodiscard]] constexpr bool operator==(const IpAddress& other) const noexcept {
    if (family_ != other.family_) {
      return false;
    }
    return is_v4() ? (v4_ == other.v4_) : (v6_ == other.v6_);
  }

 private:
  IpFamily family_{IpFamily::V4};
  Ipv4Address v4_{};
  Ipv6Address v6_{};
};

static_assert([]() constexpr {
  IpAddress a{};
  IpAddress b{};
  return IpAddress::try_parse("10.0.0.42", a).is_ok() && a.is_v4() &&
         a.is_private_or_unique_local() && IpAddress::try_parse("::1", b).is_ok() && b.is_v6() &&
         b.is_loopback();
}());

}  // namespace gbx::api::networking
