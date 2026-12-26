/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   TlsConfiguration.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for tls configuration.
 * Primary types: TlsProtocolVersion, MtlsClientIdentity, TlsConfiguration.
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

#include "gbx/Api/Networking/CertificatePin.hpp"
#include "gbx/Api/Security/KeyStoreClient.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::networking {

enum class TlsProtocolVersion : std::uint8_t {
  Tls1_2 = 0,
  Tls1_3 = 1,
};

// Mutual TLS (mTLS) client certificate identity binding a public X.509 certificate chain on VFS to
// a non-exportable hardware-salted `security::KeySlotId` (`KeyUsage::TlsClientAuth`).
// During the TLS 1.3 `CertificateVerify` step, the TLS engine delegates the transcript signature
// directly to `security::KeyStoreClient::sign_with_slot` so the client private key NEVER enters the
// networking/application address space!
struct MtlsClientIdentity {
  security::KeySlotId private_key_slot{};
  storage::Path certificate_chain_path{};

  [[nodiscard]] bool is_configured() const noexcept { return private_key_slot.is_valid(); }
};

// Fluent zero-heap TLS 1.3 / 1.2 session builder for HTTPS, IMAPS/SMTPS, WebSocket (`wss://`), and
// mTLS-authenticated `gearbox-bridge` connections.
class TlsConfiguration {
 public:
  static constexpr std::size_t kMaxSniHostnameBytes = 127U;
  static constexpr std::size_t kMaxAlpnTokenBytes = 23U;
  static constexpr std::size_t kMaxAlpnProtocols = 3U;

  using AlpnToken = foundation::StaticString<kMaxAlpnTokenBytes>;

  TlsConfiguration() noexcept = default;

  // Hardened preset for self-hosted `gearbox-bridge` (TLS 1.3 only, Strict SPKI Pin + mTLS slot).
  [[nodiscard]] static foundation::Expected<TlsConfiguration> for_companion_bridge(
      std::string_view sni_hostname,
      const SpkiSha256Pin& bridge_spki_pin,
      foundation::Optional<MtlsClientIdentity> client_identity = foundation::kNullOpt) noexcept {
    TlsConfiguration cfg{};
    cfg.minimum_version(TlsProtocolVersion::Tls1_3)
        .server_name_indication(sni_hostname)
        .pin_enforcement(PinEnforcement::StrictPin)
        .add_spki_pin(bridge_spki_pin)
        .add_alpn_protocol("http/1.1");
    if (client_identity.has_value()) {
      cfg.client_certificate_key_slot(client_identity.value().private_key_slot,
                                      client_identity.value().certificate_chain_path);
    }
    const foundation::Status st = cfg.validate();
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return cfg;
  }

  TlsConfiguration& server_name_indication(std::string_view hostname) noexcept {
    if (!sni_hostname_.assign(hostname) || sni_hostname_.size() != hostname.size()) {
      sticky_error_ = foundation::StatusCode::BufferTooSmall;
    }
    return *this;
  }

  TlsConfiguration& minimum_version(TlsProtocolVersion min_ver) noexcept {
    min_version_ = min_ver;
    return *this;
  }

  TlsConfiguration& maximum_version(TlsProtocolVersion max_ver) noexcept {
    max_version_ = max_ver;
    return *this;
  }

  TlsConfiguration& add_alpn_protocol(std::string_view protocol_token) noexcept {
    if (protocol_token.empty() || protocol_token.size() > kMaxAlpnTokenBytes) {
      sticky_error_ = foundation::StatusCode::InvalidArgument;
      return *this;
    }
    if (alpn_count_ >= kMaxAlpnProtocols) {
      sticky_error_ = foundation::StatusCode::OutOfRange;
      return *this;
    }
    (void)alpn_list_[alpn_count_++].assign(protocol_token);
    return *this;
  }

  TlsConfiguration& alpn_protocols(std::span<const std::string_view> tokens) noexcept {
    for (auto& slot : alpn_list_) {
      slot.clear();
    }
    alpn_count_ = 0U;
    for (const std::string_view token : tokens) {
      (void)add_alpn_protocol(token);
    }
    return *this;
  }

  TlsConfiguration& pin_enforcement(PinEnforcement mode) noexcept {
    pin_enforcement_ = mode;
    return *this;
  }

  TlsConfiguration& trust_anchor(const TrustAnchorReference& anchor) noexcept {
    trust_anchor_ = anchor;
    return *this;
  }

  TlsConfiguration& add_spki_pin(const SpkiSha256Pin& pin) noexcept {
    const foundation::Status st = spki_pins_.add_pin(pin);
    if (!st.is_ok()) {
      sticky_error_ = st;
    }
    return *this;
  }

  // Configures mTLS client authentication using a non-exportable `KeyUsage::TlsClientAuth` slot in
  // `Api/Security/KeyStoreClient`.
  TlsConfiguration& client_certificate_key_slot(
      security::KeySlotId key_slot,
      const storage::Path& client_certificate_chain_path = {}) noexcept {
    if (!key_slot.is_valid()) {
      sticky_error_ = foundation::StatusCode::InvalidHandle;
      return *this;
    }
    mtls_identity_ = MtlsClientIdentity{key_slot, client_certificate_chain_path};
    return *this;
  }

  TlsConfiguration& handshake_timeout(foundation::Duration timeout) noexcept {
    handshake_timeout_ = timeout;
    return *this;
  }

  // Enables 1-RTT TLS 1.3 session ticket caching (never 0-RTT early data, preventing replay risk)
  // to minimize Wi-Fi radio TX airtime across periodic background sync wakeups.
  TlsConfiguration& enable_session_tickets(bool enabled = true) noexcept {
    enable_session_tickets_ = enabled;
    return *this;
  }

  [[nodiscard]] std::string_view server_name_indication() const noexcept {
    return sni_hostname_.view();
  }
  [[nodiscard]] TlsProtocolVersion minimum_version() const noexcept { return min_version_; }
  [[nodiscard]] TlsProtocolVersion maximum_version() const noexcept { return max_version_; }
  [[nodiscard]] PinEnforcement pin_enforcement() const noexcept { return pin_enforcement_; }
  [[nodiscard]] const TrustAnchorReference& trust_anchor() const noexcept { return trust_anchor_; }
  [[nodiscard]] const CertificatePinSet& spki_pins() const noexcept { return spki_pins_; }
  [[nodiscard]] const foundation::Optional<MtlsClientIdentity>& client_identity() const noexcept {
    return mtls_identity_;
  }
  [[nodiscard]] foundation::Duration handshake_timeout() const noexcept {
    return handshake_timeout_;
  }
  [[nodiscard]] bool session_tickets_enabled() const noexcept { return enable_session_tickets_; }

  [[nodiscard]] std::span<const AlpnToken> configured_alpn_protocols() const noexcept {
    return std::span<const AlpnToken>{alpn_list_.data(), alpn_count_};
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (!sticky_error_.is_ok()) {
      return sticky_error_;
    }
    if (static_cast<std::uint8_t>(min_version_) > static_cast<std::uint8_t>(max_version_)) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (handshake_timeout_ <= foundation::Duration::zero()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (pin_enforcement_ == PinEnforcement::StrictPin && spki_pins_.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (pin_enforcement_ == PinEnforcement::SystemRootCa &&
        !trust_anchor_.use_system_flash_root_bundle &&
        trust_anchor_.custom_ca_bundle_path.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (mtls_identity_.has_value() && !mtls_identity_.value().private_key_slot.is_valid()) {
      return foundation::StatusCode::InvalidHandle;
    }
    return foundation::Status::ok();
  }

 private:
  foundation::StaticString<kMaxSniHostnameBytes> sni_hostname_{};
  TlsProtocolVersion min_version_{TlsProtocolVersion::Tls1_2};
  TlsProtocolVersion max_version_{TlsProtocolVersion::Tls1_3};
  PinEnforcement pin_enforcement_{PinEnforcement::SystemRootCa};
  TrustAnchorReference trust_anchor_{TrustAnchorReference::system_roots()};
  CertificatePinSet spki_pins_{};
  std::array<AlpnToken, kMaxAlpnProtocols> alpn_list_{};
  std::size_t alpn_count_{0U};
  foundation::Optional<MtlsClientIdentity> mtls_identity_{foundation::kNullOpt};
  foundation::Duration handshake_timeout_{foundation::Duration::from_seconds(12)};
  bool enable_session_tickets_{true};
  foundation::Status sticky_error_{foundation::Status::ok()};
};

}  // namespace gbx::api::networking
