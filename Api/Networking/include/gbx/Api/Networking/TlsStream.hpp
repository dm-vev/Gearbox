/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   TlsStream.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for tls stream.
 * Primary types: TlsCipherSuite, TlsIoReadinessInterest, TlsHandshakeMetadata, TlsStream.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Networking/NetworkingError.hpp"
#include "gbx/Api/Networking/TcpStream.hpp"
#include "gbx/Api/Networking/TlsConfiguration.hpp"
#include "gbx/Api/Security/HashDigest.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::networking {

// Modern AEAD-only TLS 1.3 and ECDHE-AEAD TLS 1.2 cipher suites permitted by Gearbox6 (zero CBC,
// zero static RSA key exchange, zero RC4/3DES).
enum class TlsCipherSuite : std::uint16_t {
  Unknown = 0x0000U,
  Tls13Aes128GcmSha256 = 0x1301U,
  Tls13Aes256GcmSha384 = 0x1302U,
  Tls13ChaCha20Poly1305Sha256 = 0x1303U,
  Tls12EcdheEcdsaWithAes128GcmSha256 = 0xC02BU,
  Tls12EcdheEcdsaWithAes256GcmSha384 = 0xC02CU,
  Tls12EcdheRsaWithAes128GcmSha256 = 0xC02FU,
  Tls12EcdheRsaWithAes256GcmSha384 = 0xC030U,
  Tls12EcdheRsaWithChaCha20Poly1305Sha256 = 0xCCA8U,
  Tls12EcdheEcdsaWithChaCha20Poly1305Sha256 = 0xCCA9U,
};

// Underlying transport readiness direction required by the TLS record engine when `try_read` or
// `try_write` returns `StatusCode::WouldBlock` (e.g. flushing a TLS 1.3 `KeyUpdate` response
// during a read, or awaiting post-handshake session tickets/alerts during a write).
enum class TlsIoReadinessInterest : std::uint8_t {
  None = 0,
  WantRead = 1,
  WantWrite = 2,
};

[[nodiscard]] constexpr system::SignalMask tls_interest_to_signal_mask(
    TlsIoReadinessInterest interest) noexcept {
  if (interest == TlsIoReadinessInterest::WantWrite) {
    return system::WaitSignal::Writable | system::WaitSignal::PeerClosed |
           system::WaitSignal::Error;
  }
  return system::SignalMask::channel_readable_or_closed();
}

struct TlsHandshakeMetadata {
  TlsProtocolVersion protocol_version{TlsProtocolVersion::Tls1_3};
  TlsCipherSuite cipher_suite{TlsCipherSuite::Tls13ChaCha20Poly1305Sha256};
  bool session_resumed{false};
  bool mtls_client_authenticated{false};
  security::Sha256DigestValue peer_spki_sha256{};
  foundation::StaticString<TlsConfiguration::kMaxAlpnTokenBytes> negotiated_alpn{};
};

// Move-only RAII TLS 1.3 / 1.2 encrypted byte stream upgrading a connected `TcpStream` (including
// STARTTLS upgrades on IMAP/SMTP sockets as well as direct port-443 HTTPS/WSS handshakes).
class TlsStream {
 public:
  TlsStream() noexcept = default;

  TlsStream(system::DescriptorHandle tls_session_handle,
            const TlsHandshakeMetadata& handshake_meta) noexcept
      : session_handle_(std::move(tls_session_handle)), metadata_(handshake_meta) {}

  TlsStream(const TlsStream&) = delete;
  TlsStream& operator=(const TlsStream&) = delete;
  TlsStream(TlsStream&&) noexcept = default;
  TlsStream& operator=(TlsStream&&) noexcept = default;
  ~TlsStream() noexcept = default;

  // Consumes `transport` and performs a synchronous TLS 1.3 / 1.2 client handshake enforcing all
  // SNI, ALPN, Root CA / SPKI pinning, RTC validity checks, and KeyStore mTLS client authentication.
  [[nodiscard]] static foundation::Expected<TlsStream> handshake(
      TcpStream transport,
      const TlsConfiguration& configuration,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Non-coroutine thin wrapper eagerly capturing `configuration` and initiating the TLS session
  // before suspension so temporary `TlsConfiguration` objects never dangle across lazy `Task`
  // scheduling or bloat `CoroutineFramePool` slots.
  [[nodiscard]] static coroutines::Task<foundation::Expected<TlsStream>> async_handshake(
      TcpStream transport,
      const TlsConfiguration& configuration,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto pending = begin_async_handshake(std::move(transport), configuration, deadline);
    return complete_async_handshake(std::move(pending), executor, deadline);
  }

  [[nodiscard]] bool is_open() const noexcept { return session_handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_open(); }

  [[nodiscard]] system::BorrowedHandle wait_handle() const noexcept {
    return session_handle_.borrow();
  }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return session_handle_.borrow(); }

  // --- Negotiated Cryptographic Session Inspection ---

  [[nodiscard]] std::string_view negotiated_alpn() const noexcept {
    return metadata_.negotiated_alpn.view();
  }

  [[nodiscard]] const security::Sha256DigestValue& peer_spki_sha256() const noexcept {
    return metadata_.peer_spki_sha256;
  }

  [[nodiscard]] TlsProtocolVersion negotiated_version() const noexcept {
    return metadata_.protocol_version;
  }

  [[nodiscard]] TlsCipherSuite negotiated_cipher_suite() const noexcept {
    return metadata_.cipher_suite;
  }

  [[nodiscard]] bool session_resumed() const noexcept { return metadata_.session_resumed; }

  [[nodiscard]] const TlsHandshakeMetadata& handshake_metadata() const noexcept {
    return metadata_;
  }

  [[nodiscard]] foundation::Expected<SocketEndpoint> peer_endpoint() const noexcept;

  // --- Encrypted Record I/O (`read` distinguishes authenticated `close_notify` EOF == 0 from
  //     unauthenticated TCP RST/FIN truncation -> `StatusCode::ProtocolError`) ---

  [[nodiscard]] foundation::Expected<std::size_t> read(
      std::span<std::uint8_t> destination,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-blocking TLS decrypted read for `WaitSet` multiplexing (`wait_handle()`).
  // Returns `StatusCode::WouldBlock` when underlying socket I/O is required, populating
  // `*out_interest` (`WantRead` or `WantWrite`) with the exact signal direction to arm on `WaitSet`.
  [[nodiscard]] foundation::Expected<std::size_t> try_read(
      std::span<std::uint8_t> destination,
      TlsIoReadinessInterest* out_interest = nullptr) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> write(
      std::span<const std::uint8_t> plaintext,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-blocking TLS encrypted write for `WaitSet` multiplexing (`wait_handle()`).
  // Returns `StatusCode::WouldBlock` when the TX window is full or TLS record control traffic
  // requires RX progress, populating `*out_interest` (`WantWrite` or `WantRead`).
  [[nodiscard]] foundation::Expected<std::size_t> try_write(
      std::span<const std::uint8_t> plaintext,
      TlsIoReadinessInterest* out_interest = nullptr) const noexcept;

  [[nodiscard]] foundation::Status write_all(
      std::span<const std::uint8_t> plaintext,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    std::size_t offset = 0U;
    while (offset < plaintext.size()) {
      const auto res = write(plaintext.subspan(offset), deadline);
      if (!res.has_value()) {
        if (res.error().code() == foundation::StatusCode::Interrupted) {
          continue;
        }
        return res.error();
      }
      if (res.value() == 0U) {
        return foundation::StatusCode::PeerClosed;
      }
      offset += res.value();
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_read(
      std::span<std::uint8_t> destination,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_open()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    for (;;) {
      TlsIoReadinessInterest interest = TlsIoReadinessInterest::WantRead;
      const auto res = try_read(destination, &interest);
      if (res.has_value() || res.error().code() != foundation::StatusCode::WouldBlock) {
        co_return res;
      }
      const auto ready = co_await system::async_wait_handle_once(
          session_handle_.borrow(), tls_interest_to_signal_mask(interest), deadline, executor);
      if (!ready.has_value()) {
        co_return foundation::unexpected(ready.error());
      }
    }
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_write(
      std::span<const std::uint8_t> plaintext,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_open()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    for (;;) {
      TlsIoReadinessInterest interest = TlsIoReadinessInterest::WantWrite;
      const auto res = try_write(plaintext, &interest);
      if (res.has_value() || res.error().code() != foundation::StatusCode::WouldBlock) {
        co_return res;
      }
      const auto ready = co_await system::async_wait_handle_once(
          session_handle_.borrow(), tls_interest_to_signal_mask(interest), deadline, executor);
      if (!ready.has_value()) {
        co_return foundation::unexpected(ready.error());
      }
    }
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_write_all(
      std::span<const std::uint8_t> plaintext,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    std::size_t offset = 0U;
    while (offset < plaintext.size()) {
      const auto res = co_await async_write(plaintext.subspan(offset), executor, deadline);
      if (!res.has_value()) {
        if (res.error().code() == foundation::StatusCode::Interrupted) {
          continue;
        }
        co_return res.error();
      }
      if (res.value() == 0U) {
        co_return foundation::Status{foundation::StatusCode::PeerClosed};
      }
      offset += res.value();
    }
    co_return foundation::Status::ok();
  }

  // Transmits an authenticated TLS `close_notify` alert and cleanly tears down the session.
  [[nodiscard]] foundation::Status close_notify(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_close_notify(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

 private:
  [[nodiscard]] static foundation::Expected<system::DescriptorHandle> begin_async_handshake(
      TcpStream transport,
      const TlsConfiguration& configuration,
      foundation::Deadline deadline) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<TlsStream>> complete_async_handshake(
      foundation::Expected<system::DescriptorHandle> pending_session,
      coroutines::IAsyncExecutor* executor,
      foundation::Deadline deadline) noexcept;

  system::DescriptorHandle session_handle_{};
  TlsHandshakeMetadata metadata_{};
};

}  // namespace gbx::api::networking
