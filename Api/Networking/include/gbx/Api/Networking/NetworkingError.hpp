/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   NetworkingError.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for networking error.
 * Primary types: NetworkingError.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <string_view>

#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking {

// Canonical Environment IPC service identifier for `NetworkManagerService` (shared across
// `WifiManagerClient`, `DnsResolver`, `FileTransferServerClient`, `NtpClient`, and
// `IcmpPingClient` so `.gbx` applications declare `PackageManifestBuilder::add_service_scope`
// without referencing Layer 3 `Environment/` headers).
inline constexpr std::string_view kNetworkManagerServiceName = "gbx.env.network_manager";

// Dedicated UserDefined error domain for `Api/Networking` (`>= ErrorDomain::UserDefinedBase`),
// strictly disjoint from Companion (`0x1060`), Media (`0x1070`), HardwareIo (`0x1080`),
// MeshRadio (`0x1170`), and Navigation (`0x1180`).
inline constexpr std::uint16_t kNetworkingErrorDomain = 0x1090U;
inline constexpr std::uint16_t kNetworkingErrorDomainId = kNetworkingErrorDomain;

// Fine-grained typed failure codes across DNS, Wi-Fi burst radio, TLS 1.3/1.2, HTTP/1.1,
// RFC 6455 WebSocket, RFC 5905 NTP, ICMP Echo, and RFC 4253 SSHv2 transport.
enum class NetworkingError : std::uint16_t {
  // DNS / mDNS resolution (1..9)
  DnsNxDomain = 1,
  DnsServerFailure = 2,
  DnsQueryTimedOut = 3,
  DnsMalformedResponse = 4,
  DnsNoRecordsForFamily = 5,

  // On-Demand Burst Wi-Fi & WPA2/WPA3 (10..19)
  WifiAirplaneModeActive = 10,
  WifiEcoBackgroundSuppressed = 11,
  WifiNoSavedProfileInRange = 12,
  WifiAssociationRejected = 13,
  WifiWpaHandshakeFailed = 14,
  WifiDhcpTimedOut = 15,
  WifiLeaseExpired = 16,

  // TLS 1.3 / 1.2 & X.509 / SPKI Pinning (20..29)
  TlsHandshakeFailed = 20,
  TlsCertificateValidityExpired = 21,
  TlsClockUnsynchronized = 22,
  TlsHostnameMismatch = 23,
  TlsUntrustedRootCa = 24,
  TlsSpkiPinMismatch = 25,
  TlsAlpnNegotiationFailed = 26,
  TlsAlertReceived = 27,
  TlsUncleanTruncation = 28,

  // HTTP/1.1 & WebDAV (30..39)
  HttpMalformedStatusLine = 30,
  HttpHeaderTooLarge = 31,
  HttpHeaderCrlfInjection = 32,
  HttpRedirectLimitExceeded = 33,
  HttpUnsafeHttpsDowngradeRedirect = 34,
  HttpChunkedEncodingCorrupt = 35,
  HttpBodyQuotaExceeded = 36,

  // RFC 6455 WebSocket (40..49)
  WebSocketUpgradeRejected = 40,
  WebSocketAcceptHashMismatch = 41,
  WebSocketServerFrameMasked = 42,
  WebSocketReservedBitsNonZero = 43,
  WebSocketControlFrameInvalid = 44,
  WebSocketInvalidCloseCode = 45,
  WebSocketFramePayloadTooLarge = 46,
  WebSocketInvalidContinuation = 47,

  // RFC 5905 SNTP / NTP Clock Sync (50..59)
  NtpKissOfDeath = 50,
  NtpUnsynchronizedStratum = 51,
  NtpOriginTimestampMismatch = 52,
  NtpDispersionTooHigh = 53,

  // ICMPv4 / ICMPv6 Echo Diagnostics (60..69)
  IcmpDestinationUnreachable = 60,
  IcmpTimeExceeded = 61,
  IcmpEchoTimedOut = 62,

  // RFC 4253 / 4252 / 4254 SSHv2 Transport (70..79)
  SshInvalidProtocolBanner = 70,
  SshKexFailed = 71,
  SshHostKeyMismatch = 72,
  SshUserAuthRejected = 73,
  SshPacketMacVerificationFailed = 74,
  SshChannelOpenRejected = 75,
};

[[nodiscard]] constexpr foundation::Status make_networking_status(NetworkingError code) noexcept {
  return foundation::Status{foundation::make_custom_status_code(
      kNetworkingErrorDomain, static_cast<std::uint16_t>(code))};
}

[[nodiscard]] constexpr bool is_networking_domain_status(foundation::Status status) noexcept {
  return !status.is_ok() &&
         static_cast<std::uint16_t>(status.domain()) == kNetworkingErrorDomain;
}

[[nodiscard]] constexpr bool try_extract_networking_error(
    foundation::Status status, NetworkingError& out_error) noexcept {
  if (!is_networking_domain_status(status)) {
    return false;
  }
  out_error = static_cast<NetworkingError>(status.specific_code());
  return true;
}

[[nodiscard]] inline foundation::Optional<NetworkingError> try_extract_networking_error(
    foundation::Status status) noexcept {
  NetworkingError extracted{};
  if (!try_extract_networking_error(status, extracted)) {
    return foundation::kNullOpt;
  }
  return extracted;
}

[[nodiscard]] constexpr std::string_view networking_error_name(NetworkingError code) noexcept {
  switch (code) {
    case NetworkingError::DnsNxDomain: return "DnsNxDomain";
    case NetworkingError::DnsServerFailure: return "DnsServerFailure";
    case NetworkingError::DnsQueryTimedOut: return "DnsQueryTimedOut";
    case NetworkingError::DnsMalformedResponse: return "DnsMalformedResponse";
    case NetworkingError::DnsNoRecordsForFamily: return "DnsNoRecordsForFamily";
    case NetworkingError::WifiAirplaneModeActive: return "WifiAirplaneModeActive";
    case NetworkingError::WifiEcoBackgroundSuppressed: return "WifiEcoBackgroundSuppressed";
    case NetworkingError::WifiNoSavedProfileInRange: return "WifiNoSavedProfileInRange";
    case NetworkingError::WifiAssociationRejected: return "WifiAssociationRejected";
    case NetworkingError::WifiWpaHandshakeFailed: return "WifiWpaHandshakeFailed";
    case NetworkingError::WifiDhcpTimedOut: return "WifiDhcpTimedOut";
    case NetworkingError::WifiLeaseExpired: return "WifiLeaseExpired";
    case NetworkingError::TlsHandshakeFailed: return "TlsHandshakeFailed";
    case NetworkingError::TlsCertificateValidityExpired: return "TlsCertificateValidityExpired";
    case NetworkingError::TlsClockUnsynchronized: return "TlsClockUnsynchronized";
    case NetworkingError::TlsHostnameMismatch: return "TlsHostnameMismatch";
    case NetworkingError::TlsUntrustedRootCa: return "TlsUntrustedRootCa";
    case NetworkingError::TlsSpkiPinMismatch: return "TlsSpkiPinMismatch";
    case NetworkingError::TlsAlpnNegotiationFailed: return "TlsAlpnNegotiationFailed";
    case NetworkingError::TlsAlertReceived: return "TlsAlertReceived";
    case NetworkingError::TlsUncleanTruncation: return "TlsUncleanTruncation";
    case NetworkingError::HttpMalformedStatusLine: return "HttpMalformedStatusLine";
    case NetworkingError::HttpHeaderTooLarge: return "HttpHeaderTooLarge";
    case NetworkingError::HttpHeaderCrlfInjection: return "HttpHeaderCrlfInjection";
    case NetworkingError::HttpRedirectLimitExceeded: return "HttpRedirectLimitExceeded";
    case NetworkingError::HttpUnsafeHttpsDowngradeRedirect:
      return "HttpUnsafeHttpsDowngradeRedirect";
    case NetworkingError::HttpChunkedEncodingCorrupt: return "HttpChunkedEncodingCorrupt";
    case NetworkingError::HttpBodyQuotaExceeded: return "HttpBodyQuotaExceeded";
    case NetworkingError::WebSocketUpgradeRejected: return "WebSocketUpgradeRejected";
    case NetworkingError::WebSocketAcceptHashMismatch: return "WebSocketAcceptHashMismatch";
    case NetworkingError::WebSocketServerFrameMasked: return "WebSocketServerFrameMasked";
    case NetworkingError::WebSocketReservedBitsNonZero: return "WebSocketReservedBitsNonZero";
    case NetworkingError::WebSocketControlFrameInvalid: return "WebSocketControlFrameInvalid";
    case NetworkingError::WebSocketInvalidCloseCode: return "WebSocketInvalidCloseCode";
    case NetworkingError::WebSocketFramePayloadTooLarge: return "WebSocketFramePayloadTooLarge";
    case NetworkingError::WebSocketInvalidContinuation: return "WebSocketInvalidContinuation";
    case NetworkingError::NtpKissOfDeath: return "NtpKissOfDeath";
    case NetworkingError::NtpUnsynchronizedStratum: return "NtpUnsynchronizedStratum";
    case NetworkingError::NtpOriginTimestampMismatch: return "NtpOriginTimestampMismatch";
    case NetworkingError::NtpDispersionTooHigh: return "NtpDispersionTooHigh";
    case NetworkingError::IcmpDestinationUnreachable: return "IcmpDestinationUnreachable";
    case NetworkingError::IcmpTimeExceeded: return "IcmpTimeExceeded";
    case NetworkingError::IcmpEchoTimedOut: return "IcmpEchoTimedOut";
    case NetworkingError::SshInvalidProtocolBanner: return "SshInvalidProtocolBanner";
    case NetworkingError::SshKexFailed: return "SshKexFailed";
    case NetworkingError::SshHostKeyMismatch: return "SshHostKeyMismatch";
    case NetworkingError::SshUserAuthRejected: return "SshUserAuthRejected";
    case NetworkingError::SshPacketMacVerificationFailed: return "SshPacketMacVerificationFailed";
    case NetworkingError::SshChannelOpenRejected: return "SshChannelOpenRejected";
  }
  return "UnknownNetworkingError";
}

static_assert(kNetworkingErrorDomain >=
              static_cast<std::uint16_t>(foundation::ErrorDomain::UserDefinedBase));
static_assert(kNetworkingErrorDomain == 0x1090U && kNetworkingErrorDomain != 0x1060U &&
                  kNetworkingErrorDomain != 0x1070U && kNetworkingErrorDomain != 0x1080U &&
                  kNetworkingErrorDomain != 0x1170U && kNetworkingErrorDomain != 0x1180U,
              "kNetworkingErrorDomain must remain disjoint from Companion, Media, HardwareIo, "
              "MeshRadio, and Navigation error domains");
static_assert([]() constexpr {
  NetworkingError err{};
  return try_extract_networking_error(make_networking_status(NetworkingError::DnsNxDomain), err) &&
         err == NetworkingError::DnsNxDomain;
}());

}  // namespace gbx::api::networking
