/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   SshClientSession.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for ssh client session.
 * Primary types: SshKexAlgorithm, SshPacketCipher, SshHostKeyPolicy, SshIoReadinessInterest.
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
#include <utility>

#include "gbx/Api/Networking/NetworkingError.hpp"
#include "gbx/Api/Networking/TcpStream.hpp"
#include "gbx/Api/Security/DigitalSignature.hpp"
#include "gbx/Api/Security/HashDigest.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/Security/SshAgentClient.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::networking {

// RFC 8731 Curve25519 Elliptic-Curve Diffie-Hellman key exchange suites supported by Gearbox6 SSHv2.
enum class SshKexAlgorithm : std::uint8_t {
  Curve25519Sha256 = 0,        // "curve25519-sha256" (RFC 8731)
  Curve25519Sha256Libssh = 1,  // "curve25519-sha256@libssh.org"
};

[[nodiscard]] constexpr std::string_view ssh_kex_algorithm_name(SshKexAlgorithm kex) noexcept {
  switch (kex) {
    case SshKexAlgorithm::Curve25519Sha256:
      return "curve25519-sha256";
    case SshKexAlgorithm::Curve25519Sha256Libssh:
      return "curve25519-sha256@libssh.org";
  }
  return "curve25519-sha256";
}

// Modern AEAD-only SSHv2 binary packet ciphers (zero CBC, zero CTR-without-EtM, zero RC4).
enum class SshPacketCipher : std::uint8_t {
  ChaCha20Poly1305OpenSsh = 0,  // "chacha20-poly1305@openssh.com"
  Aes256GcmOpenSsh = 1,         // "aes256-gcm@openssh.com"
};

[[nodiscard]] constexpr std::string_view ssh_packet_cipher_name(SshPacketCipher cipher) noexcept {
  switch (cipher) {
    case SshPacketCipher::ChaCha20Poly1305OpenSsh:
      return "chacha20-poly1305@openssh.com";
    case SshPacketCipher::Aes256GcmOpenSsh:
      return "aes256-gcm@openssh.com";
  }
  return "chacha20-poly1305@openssh.com";
}

// Remote server host-key verification policy enforced during `SSH_MSG_KEX_ECDH_REPLY` BEFORE any
// `ssh-userauth` credentials or signatures are transmitted.
enum class SshHostKeyPolicy : std::uint8_t {
  StrictKnownHosts = 0,          // Must match existing host entry in `known_hosts_path`
  TrustOnFirstUseKnownHosts = 1, // Records new host key into `known_hosts_path`; aborts on mismatch
  StrictPinnedSha256 = 2,        // Must match `pinned_host_key_sha256` in constant time
};

// Transport readiness direction when `SshClientSession::try_read_channel` / `try_write_stdin`
// returns `StatusCode::WouldBlock` (e.g. during SSH key re-exchange or channel window adjustments).
enum class SshIoReadinessInterest : std::uint8_t {
  None = 0,
  WantRead = 1,
  WantWrite = 2,
};

[[nodiscard]] constexpr system::SignalMask ssh_interest_to_signal_mask(
    SshIoReadinessInterest interest) noexcept {
  if (interest == SshIoReadinessInterest::WantWrite) {
    return system::WaitSignal::Writable | system::WaitSignal::PeerClosed |
           system::WaitSignal::Error;
  }
  return system::SignalMask::channel_readable_or_closed();
}

// RFC 4254 §6.2 PTY terminal geometry defaulting to LilyGO T-Deck Plus 320x240 `Mono11` grid
// (`46 columns x 14 rows`, `320 x 196` usable viewport pixels).
struct SshPtyDimensions {
  static constexpr std::size_t kMaxTermNameBytes = 31U;

  std::uint16_t columns{46U};
  std::uint16_t rows{14U};
  std::uint16_t pixel_width{320U};
  std::uint16_t pixel_height{196U};
  foundation::StaticString<kMaxTermNameBytes> term_type{"xterm-256color"};

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (columns == 0U || rows == 0U || term_type.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }
};

struct SshHostKeyInfo {
  security::SshKeyType key_type{security::SshKeyType::SshEd25519};
  security::Sha256DigestValue public_key_sha256{};
  bool newly_recorded_via_tofu{false};
  foundation::StaticString<63U> formatted_fingerprint{};  // "SHA256:<base64>"
};

struct SshHandshakeMetadata {
  static constexpr std::size_t kMaxBannerBytes = 127U;

  SshKexAlgorithm negotiated_kex{SshKexAlgorithm::Curve25519Sha256};
  SshPacketCipher negotiated_cipher{SshPacketCipher::ChaCha20Poly1305OpenSsh};
  SshHostKeyInfo server_host_key{};
  security::KeySlotId authenticated_agent_key_slot{};
  security::Sha256DigestValue session_id_digest{};
  foundation::StaticString<kMaxBannerBytes> server_software_banner{};
};

// Demultiplexed RFC 4254 channel read event distinguishing stdout (`SSH_MSG_CHANNEL_DATA`),
// stderr (`SSH_MSG_CHANNEL_EXTENDED_DATA`, `SSH_EXTENDED_DATA_STDERR == 1`), remote EOF, and
// remote command `"exit-status"`.
enum class SshChannelStreamKind : std::uint8_t {
  StdoutData = 0,
  StderrExtendedData = 1,
  ChannelEof = 2,
  ChannelExitStatus = 3,
};

struct SshChannelReadResult {
  SshChannelStreamKind stream_kind{SshChannelStreamKind::StdoutData};
  std::size_t bytes_read{0U};
  std::uint32_t exit_status_code{0U};

  [[nodiscard]] constexpr bool is_eof_or_closed() const noexcept {
    return stream_kind == SshChannelStreamKind::ChannelEof ||
           stream_kind == SshChannelStreamKind::ChannelExitStatus;
  }
};

struct SshSessionConfiguration {
  static constexpr std::size_t kMaxUsernameBytes = 63U;
  static constexpr std::size_t kMaxHostnameBytes = 127U;

  foundation::StaticString<kMaxUsernameBytes> username{};
  foundation::StaticString<kMaxHostnameBytes> remote_hostname{};  // Used for `known_hosts` lookup
  std::uint16_t remote_port{22U};
  SshHostKeyPolicy host_key_policy{SshHostKeyPolicy::TrustOnFirstUseKnownHosts};
  storage::Path known_hosts_path{};  // Empty = active domain's `"/sd/system/ssh/known_hosts"`
  security::Sha256DigestValue pinned_host_key_sha256{};
  SshPacketCipher preferred_cipher{SshPacketCipher::ChaCha20Poly1305OpenSsh};
  foundation::Optional<security::KeySlotId> preferred_agent_key_slot{foundation::kNullOpt};
  foundation::Duration handshake_timeout{foundation::Duration::from_seconds(15)};
  foundation::Duration keepalive_interval{foundation::Duration::from_seconds(25)};

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (username.empty() || remote_hostname.empty() || remote_port == 0U) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (handshake_timeout <= foundation::Duration::zero() ||
        keepalive_interval < foundation::Duration::zero()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (host_key_policy == SshHostKeyPolicy::StrictPinnedSha256 &&
        pinned_host_key_sha256.is_zero()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (preferred_agent_key_slot.has_value() && !preferred_agent_key_slot.value().is_valid()) {
      return foundation::StatusCode::InvalidHandle;
    }
    return foundation::Status::ok();
  }
};

// Pure `constexpr` RFC 4253 §4.2 identification banner & §6 binary packet framing validator.
class SshWireCodec {
 public:
  static constexpr std::string_view kClientIdentificationBanner = "SSH-2.0-Gearbox6_1.0\r\n";
  static constexpr std::size_t kMaxBannerWireBytes = 255U;
  static constexpr std::size_t kMinPaddingBytes = 4U;
  // Bounded binary packet ceiling protecting ESP32-S3 SRAM/PSRAM against oversized packet DoS
  // while exceeding RFC 4253 §6.1's mandatory 32,768-byte payload support (`35,000` bytes).
  static constexpr std::uint32_t kMaxBinaryPacketLength = 35'000U;

  SshWireCodec() = delete;

  // Validates an RFC 4253 §4.2 server identification line (`"SSH-2.0-<software>[ comments]\r\n"`
  // or `"SSH-1.99-..."` backwards-compat SSHv2 banner), stripping trailing `\r\n` into
  // `out_clean_banner` and rejecting legacy `SSH-1.5` or malformed control characters.
  [[nodiscard]] static constexpr foundation::Status parse_server_banner_line(
      std::string_view raw_banner_line,
      std::string_view& out_clean_banner) noexcept {
    if (raw_banner_line.size() < 9U || raw_banner_line.size() > kMaxBannerWireBytes) {
      return make_networking_status(NetworkingError::SshInvalidProtocolBanner);
    }
    std::string_view trimmed = raw_banner_line;
    if (trimmed.back() != '\n') {
      return make_networking_status(NetworkingError::SshInvalidProtocolBanner);
    }
    trimmed.remove_suffix(1U);
    if (!trimmed.empty() && trimmed.back() == '\r') {
      trimmed.remove_suffix(1U);
    }
    if (!trimmed.starts_with("SSH-2.0-") && !trimmed.starts_with("SSH-1.99-")) {
      return make_networking_status(NetworkingError::SshInvalidProtocolBanner);
    }
    for (const char ch : trimmed) {
      const auto b = static_cast<std::uint8_t>(ch);
      if (b < 0x20U || b == 0x7FU || ch == '-') {
        if (ch == '-') {
          continue;
        }
        return make_networking_status(NetworkingError::SshInvalidProtocolBanner);
      }
    }
    out_clean_banner = trimmed;
    return foundation::Status::ok();
  }

  // Validates an RFC 4253 §6 binary packet outer header (`uint32 packet_length`, `byte padding_length`)
  // and computes the exact unpadded `out_payload_bytes` (`packet_length - padding_length - 1`).
  [[nodiscard]] static constexpr foundation::Status validate_binary_packet_lengths(
      std::uint32_t packet_length,
      std::uint8_t padding_length,
      std::uint8_t cipher_block_alignment,
      std::uint32_t& out_payload_bytes,
      bool aead_encrypts_length_separately = true) noexcept {
    const std::uint8_t align = (cipher_block_alignment < 8U) ? 8U : cipher_block_alignment;
    if (packet_length < (1U + kMinPaddingBytes + 1U) || packet_length > kMaxBinaryPacketLength) {
      return foundation::StatusCode::ProtocolError;
    }
    if (padding_length < kMinPaddingBytes ||
        static_cast<std::uint32_t>(padding_length) >= packet_length) {
      return foundation::StatusCode::ProtocolError;
    }
    const std::uint32_t aligned_total =
        aead_encrypts_length_separately ? packet_length : (4U + packet_length);
    if ((aligned_total % align) != 0U) {
      return foundation::StatusCode::ProtocolError;
    }
    out_payload_bytes = packet_length - static_cast<std::uint32_t>(padding_length) - 1U;
    return foundation::Status::ok();
  }
};

// Move-only RAII RFC 4253 / RFC 4252 / RFC 4254 SSHv2 encrypted client session.
// Designed specifically for Gearbox6's `TerminalApplication` OpenSSH console and SFTP subsystem:
//   1. Negotiates `curve25519-sha256` ephemeral X25519 key exchange and `chacha20-poly1305@openssh.com`
//      or `aes256-gcm@openssh.com` authenticated packet encryption over an established `TcpStream`.
//   2. Verifies the remote server's `ssh-ed25519` / `ecdsa-sha2-nistp256` host key against
//      `known_hosts` (TOFU or Strict) or a pinned SHA-256 digest before user authentication.
//   3. Performs `ssh-userauth` `"publickey"` authentication by delegating the session-bound
//      challenge signature out-of-process to `security::SshAgentClient` — private SSH keys remain
//      sealed in `KeyStore` and NEVER enter the caller's address space!
//   4. Multiplexes an encrypted RFC 4254 `"session"` channel supporting interactive PTY shells,
//      `window-change` resize signals, one-shot `exec` commands, and the `"sftp"` subsystem.
class SshClientSession {
 public:
  SshClientSession() noexcept = default;

  SshClientSession(system::DescriptorHandle ssh_session_handle,
                   const SshHandshakeMetadata& handshake_meta) noexcept
      : session_handle_(std::move(ssh_session_handle)), metadata_(handshake_meta) {}

  SshClientSession(const SshClientSession&) = delete;
  SshClientSession& operator=(const SshClientSession&) = delete;
  SshClientSession(SshClientSession&&) noexcept = default;
  SshClientSession& operator=(SshClientSession&&) noexcept = default;
  ~SshClientSession() noexcept = default;

  // --- Encrypted SSHv2 Handshake + Out-of-Process `SshAgentClient` Public-Key UserAuth ---

  [[nodiscard]] static foundation::Expected<SshClientSession> connect_with_agent(
      TcpStream transport,
      const SshSessionConfiguration& configuration,
      const security::SshAgentClient& ssh_agent,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Non-coroutine thin wrapper eagerly capturing `configuration` and `ssh_agent.handle()` before
  // suspension so temporary `SshSessionConfiguration` arguments never dangle across lazy `Task`
  // scheduling.
  [[nodiscard]] static coroutines::Task<foundation::Expected<SshClientSession>>
  async_connect_with_agent(
      TcpStream transport,
      const SshSessionConfiguration& configuration,
      const security::SshAgentClient& ssh_agent,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto pending = begin_async_connect_with_agent(
        std::move(transport), configuration, ssh_agent.handle(), deadline);
    return complete_async_connect(std::move(pending), executor, deadline);
  }

  // Fallback RFC 4252 `"password"` userauth (scrubbing internal password packets immediately via
  // `SecureBuffer` zeroization after `SSH_MSG_USERAUTH_SUCCESS` / `FAILURE`).
  [[nodiscard]] static foundation::Expected<SshClientSession> connect_with_password(
      TcpStream transport,
      const SshSessionConfiguration& configuration,
      std::span<const std::uint8_t> password_utf8,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  template <std::size_t SecretCap>
  [[nodiscard]] static foundation::Expected<SshClientSession> connect_with_password(
      TcpStream transport,
      const SshSessionConfiguration& configuration,
      const security::SecureBuffer<SecretCap>& password_buffer,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    return connect_with_password(std::move(transport), configuration, password_buffer.bytes(),
                                 deadline);
  }

  [[nodiscard]] static coroutines::Task<foundation::Expected<SshClientSession>>
  async_connect_with_password(
      TcpStream transport,
      const SshSessionConfiguration& configuration,
      std::span<const std::uint8_t> password_utf8,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto pending = begin_async_connect_with_password(
        std::move(transport), configuration, password_utf8, deadline);
    return complete_async_connect(std::move(pending), executor, deadline);
  }

  [[nodiscard]] bool is_open() const noexcept { return session_handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_open(); }
  [[nodiscard]] system::BorrowedHandle wait_handle() const noexcept {
    return session_handle_.borrow();
  }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return session_handle_.borrow(); }

  [[nodiscard]] const SshHandshakeMetadata& handshake_metadata() const noexcept {
    return metadata_;
  }
  [[nodiscard]] const SshHostKeyInfo& server_host_key() const noexcept {
    return metadata_.server_host_key;
  }

  // --- RFC 4254 `"session"` Channel Requests (`pty-req`, `shell`, `exec`, `subsystem`, `window-change`) ---

  // Opens an interactive `"session"` channel, requests a PTY (`dimensions`, default `46x14` for
  // T-Deck Plus 320x240), and launches the remote user's login `"shell"`.
  [[nodiscard]] foundation::Status open_interactive_pty_shell(
      const SshPtyDimensions& dimensions = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_open_interactive_pty_shell(
      SshPtyDimensions dimensions = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Opens a `"session"` channel and executes `command_utf8` via RFC 4254 §6.5 `"exec"`.
  [[nodiscard]] foundation::Status exec_command(
      std::string_view command_utf8,
      bool allocate_pty = false,
      const SshPtyDimensions& dimensions = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_exec_command(
      std::string_view command_utf8,
      bool allocate_pty = false,
      const SshPtyDimensions& dimensions = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto pending = begin_async_exec_command(command_utf8, allocate_pty, dimensions, deadline);
    return complete_async_channel_request(std::move(pending), executor, deadline);
  }

  // Opens an RFC 4254 §6.5 named subsystem on the session channel (e.g. `"sftp"`).
  [[nodiscard]] foundation::Status open_subsystem(
      std::string_view subsystem_name,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Sends an RFC 4254 §6.7 `"window-change"` notification when the terminal viewport resizes.
  [[nodiscard]] foundation::Status resize_pty(
      const SshPtyDimensions& updated_dimensions,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Sends an RFC 4254 §6.9 `"signal"` request (e.g. `"INT"`, `"TERM"`, `"KILL"` without `"SIG"`).
  [[nodiscard]] foundation::Status send_signal(
      std::string_view signal_name_without_sig,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // --- Encrypted Channel Data I/O (Automatic RFC 4254 Receive/Transmit Window Flow Control) ---

  [[nodiscard]] foundation::Expected<SshChannelReadResult> read_channel(
      std::span<std::uint8_t> destination,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-blocking decrypted channel read for `WaitSet` multiplexing (`wait_handle()`), returning
  // `StatusCode::WouldBlock` and populating `*out_interest` when underlying TCP readiness is needed.
  [[nodiscard]] foundation::Expected<SshChannelReadResult> try_read_channel(
      std::span<std::uint8_t> destination,
      SshIoReadinessInterest* out_interest = nullptr) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<SshChannelReadResult>> async_read_channel(
      std::span<std::uint8_t> destination,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_open()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    for (;;) {
      SshIoReadinessInterest interest = SshIoReadinessInterest::WantRead;
      const auto res = try_read_channel(destination, &interest);
      if (res.has_value() || res.error().code() != foundation::StatusCode::WouldBlock) {
        co_return res;
      }
      const auto ready = co_await system::async_wait_handle_once(
          session_handle_.borrow(), ssh_interest_to_signal_mask(interest), deadline, executor);
      if (!ready.has_value()) {
        co_return foundation::unexpected(ready.error());
      }
    }
  }

  [[nodiscard]] foundation::Expected<std::size_t> write_stdin(
      std::span<const std::uint8_t> plaintext,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> try_write_stdin(
      std::span<const std::uint8_t> plaintext,
      SshIoReadinessInterest* out_interest = nullptr) const noexcept;

  [[nodiscard]] foundation::Status write_stdin_all(
      std::span<const std::uint8_t> plaintext,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    std::size_t offset = 0U;
    while (offset < plaintext.size()) {
      const auto res = write_stdin(plaintext.subspan(offset), deadline);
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

  [[nodiscard]] coroutines::Task<foundation::Status> async_write_stdin_all(
      std::span<const std::uint8_t> plaintext,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_open()) {
      co_return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    std::size_t offset = 0U;
    while (offset < plaintext.size()) {
      SshIoReadinessInterest interest = SshIoReadinessInterest::WantWrite;
      const auto res = try_write_stdin(plaintext.subspan(offset), &interest);
      if (res.has_value()) {
        if (res.value() == 0U) {
          co_return foundation::Status{foundation::StatusCode::PeerClosed};
        }
        offset += res.value();
        continue;
      }
      if (res.error().code() == foundation::StatusCode::Interrupted) {
        continue;
      }
      if (res.error().code() != foundation::StatusCode::WouldBlock) {
        co_return res.error();
      }
      const auto ready = co_await system::async_wait_handle_once(
          session_handle_.borrow(), ssh_interest_to_signal_mask(interest), deadline, executor);
      if (!ready.has_value()) {
        co_return ready.error();
      }
    }
    co_return foundation::Status::ok();
  }

  // Transmits `SSH_MSG_CHANNEL_EOF` while keeping inbound remote output readable.
  [[nodiscard]] foundation::Status send_channel_eof(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Transmits `SSH_MSG_CHANNEL_CLOSE` + `SSH_MSG_DISCONNECT` (`SSH_DISCONNECT_BY_APPLICATION`)
  // and tears down the encrypted transport.
  [[nodiscard]] foundation::Status disconnect_gracefully(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_disconnect_gracefully(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

 private:
  [[nodiscard]] static foundation::Expected<system::DescriptorHandle>
  begin_async_connect_with_agent(TcpStream transport,
                                 const SshSessionConfiguration& configuration,
                                 system::BorrowedHandle ssh_agent_handle,
                                 foundation::Deadline deadline) noexcept;

  [[nodiscard]] static foundation::Expected<system::DescriptorHandle>
  begin_async_connect_with_password(TcpStream transport,
                                    const SshSessionConfiguration& configuration,
                                    std::span<const std::uint8_t> password_utf8,
                                    foundation::Deadline deadline) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<SshClientSession>>
  complete_async_connect(foundation::Expected<system::DescriptorHandle> pending_session,
                         coroutines::IAsyncExecutor* executor,
                         foundation::Deadline deadline) noexcept;

  [[nodiscard]] foundation::Expected<system::DescriptorHandle> begin_async_exec_command(
      std::string_view command_utf8,
      bool allocate_pty,
      const SshPtyDimensions& dimensions,
      foundation::Deadline deadline) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Status> complete_async_channel_request(
      foundation::Expected<system::DescriptorHandle> pending_request,
      coroutines::IAsyncExecutor* executor,
      foundation::Deadline deadline) noexcept;

  system::DescriptorHandle session_handle_{};
  SshHandshakeMetadata metadata_{};
};

static_assert([]() constexpr {
  std::string_view banner{};
  if (!SshWireCodec::parse_server_banner_line("SSH-2.0-OpenSSH_9.6p1 Debian-4\r\n", banner)
           .is_ok() ||
      banner != "SSH-2.0-OpenSSH_9.6p1 Debian-4") {
    return false;
  }
  // Legacy SSH-1.5 MUST be rejected!
  if (SshWireCodec::parse_server_banner_line("SSH-1.5-LegacyServer\r\n", banner).is_ok()) {
    return false;
  }
  std::uint32_t payload_bytes = 0U;
  // Valid chacha20-poly1305 packet (8-byte block alignment on `packet_length == 32`, `padding == 7` -> payload 24):
  if (!SshWireCodec::validate_binary_packet_lengths(32U, 7U, 8U, payload_bytes, true).is_ok() ||
      payload_bytes != 24U) {
    return false;
  }
  // Padding < 4 bytes MUST be rejected per RFC 4253 §6!
  return !SshWireCodec::validate_binary_packet_lengths(32U, 3U, 8U, payload_bytes, true).is_ok();
}());

}  // namespace gbx::api::networking
