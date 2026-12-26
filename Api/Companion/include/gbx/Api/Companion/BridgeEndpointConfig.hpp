/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   BridgeEndpointConfig.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for bridge endpoint config.
 * Primary types: CompanionError, BridgeTransportKind, BridgeEndpointConfig.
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
#include <type_traits>

#include "gbx/Api/Networking/CertificatePin.hpp"
#include "gbx/Api/Networking/TlsConfiguration.hpp"
#include "gbx/Api/Security/HashDigest.hpp"
#include "gbx/Api/Security/KeyStoreClient.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Uuid.hpp"

namespace gbx::api::companion {

inline constexpr std::uint16_t kCompanionErrorDomainId = 0x1060U;

enum class CompanionError : std::uint16_t {
  SpkiPinVerificationFailed = 1,
  BridgeHandshakeRejected = 2,
  FrameHeaderCorrupt = 3,
  FramePayloadCrcMismatch = 4,
  CursorRegressionRejected = 5,
  OutboxFull = 6,
  OutboxItemPermanentlyRejected = 7,
  OpmlMalformedXml = 8,
  AiGenerationAborted = 9,
  BackupIntegrityMismatch = 10,
  WifiBurstSuppressedByProfile = 11,
  RecoveryPassphraseInvalid = 12,
};

[[nodiscard]] constexpr foundation::Status make_companion_error(CompanionError code) noexcept {
  return foundation::Status{foundation::make_custom_status_code(
      kCompanionErrorDomainId, static_cast<std::uint16_t>(code))};
}

// Unified OS KeyStore slot identifier shared directly with `gbx::api::security::KeyStoreClient`
// and `gbx::api::networking::TlsConfiguration` (never exposing raw private keys or bearer tokens
// in user-space configuration files on `/sd`).
using KeyStoreSlotId = security::KeySlotId;
static_assert(std::is_same_v<KeyStoreSlotId, security::KeySlotId>,
              "companion::KeyStoreSlotId must be identical to security::KeySlotId");

enum class BridgeTransportKind : std::uint8_t {
  MutualTlsRawStream = 0,
  MutualTlsWebSocket = 1,
};

// Fluent connection configuration for the user's self-hosted `gearbox-bridge` server:
// hostname/IP, port, `networking::SpkiSha256Pin` certificate pin, mTLS `security::KeySlotId`,
// Zstandard compression level, and Wi-Fi burst batch bounds.
class BridgeEndpointConfig {
 public:
  static constexpr std::size_t kMaxHostnameBytes = 127U;
  static constexpr std::size_t kMaxWebSocketPathBytes = 63U;
  static constexpr std::uint8_t kMaxZstdLevel = 9U;
  static constexpr std::uint16_t kMinSyncBatchLimit = 1U;
  static constexpr std::uint16_t kMaxSyncBatchLimit = 512U;

  BridgeEndpointConfig() noexcept {
    (void)ws_path_.assign("/gbx/v1/mux");
  }

  BridgeEndpointConfig& set_endpoint(std::string_view host_or_ip,
                                     std::uint16_t tcp_port = 8443U) noexcept {
    host_valid_ = hostname_.assign(host_or_ip) &&
                  (hostname_.size() == host_or_ip.size()) && !host_or_ip.empty();
    port_ = tcp_port;
    return *this;
  }

  constexpr BridgeEndpointConfig& set_transport(BridgeTransportKind transport) noexcept {
    transport_ = transport;
    return *this;
  }

  BridgeEndpointConfig& set_websocket_path(std::string_view uri_path) noexcept {
    ws_path_valid_ = ws_path_.assign(uri_path) && (ws_path_.size() == uri_path.size()) &&
                     !uri_path.empty() && uri_path.front() == '/';
    return *this;
  }

  BridgeEndpointConfig& set_spki_pin(const networking::SpkiSha256Pin& pin,
                                     bool enforce_pin = true) noexcept {
    spki_pin_ = pin;
    enforce_spki_pin_ = enforce_pin;
    pin_valid_ = !enforce_pin || spki_pin_.is_configured();
    return *this;
  }

  BridgeEndpointConfig& set_spki_sha256_pin(
      const security::Sha256DigestValue& spki_digest, bool enforce_pin = true,
      std::string_view pin_label = "gearbox-bridge") noexcept {
    spki_pin_.spki_sha256 = spki_digest;
    spki_pin_.label.clear();
    const bool label_ok = pin_label.empty() ||
                          (spki_pin_.label.assign(pin_label) &&
                           spki_pin_.label.size() == pin_label.size());
    enforce_spki_pin_ = enforce_pin;
    pin_valid_ = label_ok && (!enforce_pin || !spki_digest.is_zero());
    return *this;
  }

  BridgeEndpointConfig& set_spki_sha256_pin(
      const foundation::Sha256Digest& spki_digest, bool enforce_pin = true,
      std::string_view pin_label = "gearbox-bridge") noexcept {
    return set_spki_sha256_pin(
        security::Sha256DigestValue::from_foundation(spki_digest), enforce_pin, pin_label);
  }

  BridgeEndpointConfig& set_spki_sha256_pin_hex(
      std::string_view sha256_hex_64, bool enforce_pin = true,
      std::string_view pin_label = "gearbox-bridge") noexcept {
    const auto parsed = networking::SpkiSha256Pin::from_hex(sha256_hex_64, pin_label);
    if (!parsed.has_value()) {
      spki_pin_ = networking::SpkiSha256Pin{};
      enforce_spki_pin_ = enforce_pin;
      pin_valid_ = false;
      return *this;
    }
    return set_spki_pin(parsed.value(), enforce_pin);
  }

  BridgeEndpointConfig& set_mtls_key_slot(
      security::KeySlotId client_cert_slot,
      const storage::Path& client_certificate_chain_path = {}) noexcept {
    mtls_key_slot_ = client_cert_slot;
    mtls_certificate_chain_path_ = client_certificate_chain_path;
    return *this;
  }

  constexpr BridgeEndpointConfig& set_auth_token_slot(security::KeySlotId token_slot) noexcept {
    auth_token_slot_ = token_slot;
    return *this;
  }

  constexpr BridgeEndpointConfig& set_zstd_compression_level(std::uint8_t level_0_to_9) noexcept {
    zstd_level_ = level_0_to_9;
    return *this;
  }

  constexpr BridgeEndpointConfig& set_sync_batch_limit(std::uint16_t max_items_per_domain) noexcept {
    sync_batch_limit_ = max_items_per_domain;
    return *this;
  }

  constexpr BridgeEndpointConfig& set_wifi_burst_budget(foundation::Duration max_burst) noexcept {
    wifi_burst_budget_ = max_burst;
    return *this;
  }

  [[nodiscard]] std::string_view hostname() const noexcept { return hostname_.view(); }
  [[nodiscard]] constexpr std::uint16_t port() const noexcept { return port_; }
  [[nodiscard]] constexpr BridgeTransportKind transport() const noexcept { return transport_; }
  [[nodiscard]] std::string_view websocket_path() const noexcept { return ws_path_.view(); }
  [[nodiscard]] const networking::SpkiSha256Pin& spki_pin() const noexcept { return spki_pin_; }
  [[nodiscard]] const security::Sha256DigestValue& spki_sha256_pin() const noexcept {
    return spki_pin_.spki_sha256;
  }
  [[nodiscard]] constexpr bool enforce_spki_pin() const noexcept { return enforce_spki_pin_; }
  [[nodiscard]] constexpr security::KeySlotId mtls_key_slot() const noexcept {
    return mtls_key_slot_;
  }
  [[nodiscard]] const storage::Path& mtls_certificate_chain_path() const noexcept {
    return mtls_certificate_chain_path_;
  }
  [[nodiscard]] foundation::Optional<networking::MtlsClientIdentity> mtls_client_identity()
      const noexcept {
    if (!mtls_key_slot_.is_valid()) {
      return foundation::kNullOpt;
    }
    return networking::MtlsClientIdentity{mtls_key_slot_, mtls_certificate_chain_path_};
  }
  [[nodiscard]] constexpr security::KeySlotId auth_token_slot() const noexcept {
    return auth_token_slot_;
  }
  [[nodiscard]] constexpr std::uint8_t zstd_compression_level() const noexcept {
    return zstd_level_;
  }
  [[nodiscard]] constexpr std::uint16_t sync_batch_limit() const noexcept {
    return sync_batch_limit_;
  }
  [[nodiscard]] constexpr foundation::Duration wifi_burst_budget() const noexcept {
    return wifi_burst_budget_;
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (!host_valid_ || hostname_.empty() || port_ == 0U) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (!pin_valid_) {
      return make_companion_error(CompanionError::SpkiPinVerificationFailed);
    }
    if (transport_ == BridgeTransportKind::MutualTlsWebSocket && !ws_path_valid_) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (zstd_level_ > kMaxZstdLevel) {
      return foundation::StatusCode::OutOfRange;
    }
    if (sync_batch_limit_ < kMinSyncBatchLimit || sync_batch_limit_ > kMaxSyncBatchLimit) {
      return foundation::StatusCode::OutOfRange;
    }
    if (enforce_spki_pin_ && !spki_pin_.is_configured()) {
      return make_companion_error(CompanionError::SpkiPinVerificationFailed);
    }
    if (!mtls_key_slot_.is_valid() && !auth_token_slot_.is_valid()) {
      return foundation::StatusCode::KeyNotFound;
    }
    if (wifi_burst_budget_.milliseconds() <= 0) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }

  // Builds a validated `networking::TlsConfiguration` directly via
  // `networking::TlsConfiguration::for_companion_bridge` when SPKI pinning is enforced, or a
  // TLS 1.3 `SystemRootCa` configuration with optional mTLS `security::KeySlotId` identity.
  [[nodiscard]] foundation::Expected<networking::TlsConfiguration> to_tls_configuration()
      const noexcept {
    const foundation::Status valid_st = validate();
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    if (enforce_spki_pin_) {
      auto tls = networking::TlsConfiguration::for_companion_bridge(
          hostname_.view(), spki_pin_, mtls_client_identity());
      if (!tls.has_value()) {
        return tls;
      }
      tls.value().handshake_timeout(wifi_burst_budget_);
      const foundation::Status post_st = tls.value().validate();
      if (!post_st.is_ok()) {
        return foundation::unexpected(post_st);
      }
      return tls;
    }

    networking::TlsConfiguration cfg{};
    cfg.minimum_version(networking::TlsProtocolVersion::Tls1_3)
        .server_name_indication(hostname_.view())
        .pin_enforcement(networking::PinEnforcement::SystemRootCa)
        .add_alpn_protocol("http/1.1")
        .handshake_timeout(wifi_burst_budget_);
    if (spki_pin_.is_configured()) {
      cfg.add_spki_pin(spki_pin_);
    }
    if (mtls_key_slot_.is_valid()) {
      cfg.client_certificate_key_slot(mtls_key_slot_, mtls_certificate_chain_path_);
    }
    const foundation::Status cfg_st = cfg.validate();
    if (!cfg_st.is_ok()) {
      return foundation::unexpected(cfg_st);
    }
    return cfg;
  }

 private:
  foundation::StaticString<kMaxHostnameBytes> hostname_{};
  foundation::StaticString<kMaxWebSocketPathBytes> ws_path_{};
  networking::SpkiSha256Pin spki_pin_{};
  security::KeySlotId mtls_key_slot_{};
  storage::Path mtls_certificate_chain_path_{};
  security::KeySlotId auth_token_slot_{};
  foundation::Duration wifi_burst_budget_{foundation::Duration::from_seconds(10)};
  std::uint16_t port_{8443U};
  std::uint16_t sync_batch_limit_{64U};
  BridgeTransportKind transport_{BridgeTransportKind::MutualTlsWebSocket};
  std::uint8_t zstd_level_{3U};
  bool enforce_spki_pin_{true};
  bool pin_valid_{true};
  bool host_valid_{false};
  bool ws_path_valid_{true};
};

}  // namespace gbx::api::companion
