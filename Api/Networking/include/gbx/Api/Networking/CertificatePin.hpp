/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   CertificatePin.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for certificate pin.
 * Primary types: PinEnforcement, SpkiSha256Pin, TrustAnchorReference, CertificatePinSet.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Security/HashDigest.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking {

// Peer X.509 certificate verification strategy for TLS 1.3 / 1.2 connections:
//   - `StrictPin`: Peer leaf or intermediate DER `SubjectPublicKeyInfo` SHA-256 digest MUST match
//     one of the configured `SpkiSha256Pin`s (ideal for self-hosted `gearbox-bridge`!).
//   - `TrustOnFirstUseSdStored`: First connection records the server's SPKI SHA-256 pin into an
//     authenticated SD/Flash host-pin store; subsequent mismatches abort with `AuthenticationFailed`.
//   - `SystemRootCa`: Validates full X.509 chain & hostname against the resident Flash Root CA
//     bundle (ISRG/Mozilla curated roots for public IMAP/SMTP, RSS, OpenAI/Anthropic/Gemini APIs),
//     plus optional extra SPKI pins if any were supplied.
enum class PinEnforcement : std::uint8_t {
  StrictPin = 0,
  TrustOnFirstUseSdStored = 1,
  SystemRootCa = 2,
};

// RFC 7469-style SHA-256 digest of a certificate's DER-encoded `SubjectPublicKeyInfo` (SPKI).
// Pinning SPKI rather than the outer X.509 certificate survives routine Let's Encrypt / ACME
// renewals whenever the server retains its keypair.
struct SpkiSha256Pin {
  static constexpr std::size_t kMaxLabelBytes = 47U;

  security::Sha256DigestValue spki_sha256{};
  foundation::StaticString<kMaxLabelBytes> label{};

  [[nodiscard]] static foundation::Expected<SpkiSha256Pin> from_hex(
      std::string_view sha256_hex_64, std::string_view pin_label = {}) noexcept {
    // Strip optional "sha256:" or "SHA256:" prefix for ergonomic config parsing.
    std::string_view cleaned = sha256_hex_64;
    if (cleaned.size() == 71U &&
        (cleaned.starts_with("sha256:") || cleaned.starts_with("SHA256:"))) {
      cleaned = cleaned.substr(7U);
    }
    const auto parsed_digest = security::Sha256DigestValue::parse_hex(cleaned);
    if (!parsed_digest.has_value()) {
      return foundation::unexpected(parsed_digest.error());
    }
    SpkiSha256Pin pin{};
    pin.spki_sha256 = parsed_digest.value();
    if (!pin_label.empty() && (!pin.label.assign(pin_label) ||
                               pin.label.size() != pin_label.size())) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    return pin;
  }

  [[nodiscard]] bool matches_constant_time(
      const security::Sha256DigestValue& peer_spki_digest) const noexcept {
    return !spki_sha256.is_zero() && spki_sha256.constant_time_equals(peer_spki_digest);
  }

  [[nodiscard]] constexpr bool is_configured() const noexcept { return !spki_sha256.is_zero(); }
};

// Reference to either the resident internal Flash Root CA bundle or an explicit PEM/DER X.509 trust
// anchor file (e.g. a private homelab Root CA for `gearbox-bridge` or corporate IMAP server).
struct TrustAnchorReference {
  bool use_system_flash_root_bundle{true};
  storage::Path custom_ca_bundle_path{};
  storage::Path tofu_pin_database_path{};  // Empty = `/sd/system/tls_known_hosts.gbxdb`

  [[nodiscard]] static constexpr TrustAnchorReference system_roots() noexcept {
    return TrustAnchorReference{};
  }

  [[nodiscard]] static foundation::Expected<TrustAnchorReference> custom_ca_only(
      std::string_view pem_or_der_path) noexcept {
    const auto parsed_path = storage::Path::parse_normalized(pem_or_der_path);
    if (!parsed_path.has_value()) {
      return foundation::unexpected(parsed_path.error());
    }
    TrustAnchorReference ref{};
    ref.use_system_flash_root_bundle = false;
    ref.custom_ca_bundle_path = parsed_path.value();
    return ref;
  }
};

// Fixed-capacity SPKI pin set supporting primary + backup rotation pins with constant-time check.
class CertificatePinSet {
 public:
  static constexpr std::size_t kMaxPins = 4U;

  constexpr CertificatePinSet() noexcept = default;

  [[nodiscard]] foundation::Status add_pin(const SpkiSha256Pin& pin) noexcept {
    if (!pin.is_configured()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (pin_count_ >= kMaxPins) {
      return foundation::StatusCode::OutOfRange;
    }
    pins_[pin_count_++] = pin;
    return foundation::Status::ok();
  }

  void clear() noexcept {
    for (auto& slot : pins_) {
      slot = SpkiSha256Pin{};
    }
    pin_count_ = 0U;
  }

  [[nodiscard]] constexpr std::size_t size() const noexcept { return pin_count_; }
  [[nodiscard]] constexpr bool empty() const noexcept { return pin_count_ == 0U; }

  [[nodiscard]] std::span<const SpkiSha256Pin> pins() const noexcept {
    return std::span<const SpkiSha256Pin>{pins_.data(), pin_count_};
  }

  // Evaluates every configured pin without short-circuiting so pin slot position is not leaked.
  [[nodiscard]] bool matches_any_pin(
      const security::Sha256DigestValue& peer_spki_digest) const noexcept {
    bool matched = false;
    for (std::size_t idx = 0U; idx < pin_count_; ++idx) {
      if (pins_[idx].matches_constant_time(peer_spki_digest)) {
        matched = true;
      }
    }
    return matched;
  }

 private:
  std::array<SpkiSha256Pin, kMaxPins> pins_{};
  std::size_t pin_count_{0U};
};

}  // namespace gbx::api::networking
