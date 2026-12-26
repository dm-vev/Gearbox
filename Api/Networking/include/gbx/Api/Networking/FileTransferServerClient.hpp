/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   FileTransferServerClient.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for file transfer server client.
 * Primary types: TransferProtocol, FileTransferWindowConfiguration, FileTransferPairingTicket, ActiveTransferClientStats.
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
#include <type_traits>
#include <utility>

#include "gbx/Api/Networking/NetworkingError.hpp"
#include "gbx/Api/Networking/SocketEndpoint.hpp"
#include "gbx/Api/Security/DigitalSignature.hpp"
#include "gbx/Api/Security/KeyStoreClient.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::networking {

// Wireless PC <-> T-Deck Plus microSD file-exchange protocols (`PRODUCT_VISION.md` §7):
//   - `WebDav`: Mounts directly in Linux/macOS/Windows file managers without extra software.
//   - `HttpBrowser`: Zero-install HTML5 upload/download file manager reachable from any browser.
//   - `Sftp`: SSH File Transfer Protocol authenticated with one-time credentials or SSH public key.
enum class TransferProtocol : std::uint8_t {
  WebDav = 0,
  HttpBrowser = 1,
  Sftp = 2,
};

[[nodiscard]] constexpr std::string_view transfer_protocol_name(TransferProtocol protocol) noexcept {
  switch (protocol) {
    case TransferProtocol::WebDav: return "WebDAV";
    case TransferProtocol::HttpBrowser: return "HTTP Browser";
    case TransferProtocol::Sftp: return "SFTP";
  }
  return "Unknown";
}

[[nodiscard]] constexpr std::uint16_t default_transfer_port(TransferProtocol protocol) noexcept {
  switch (protocol) {
    case TransferProtocol::WebDav: return 8080U;
    case TransferProtocol::HttpBrowser: return 8080U;
    case TransferProtocol::Sftp: return 2222U;
  }
  return 8080U;
}

struct FileTransferWindowConfiguration {
  static constexpr foundation::Duration kMinIdleWindowTimeout =
      foundation::Duration::from_seconds(60);
  static constexpr foundation::Duration kDefaultIdleWindowTimeout =
      foundation::Duration::from_seconds(900);  // 15 minutes auto-stop safety shutoff
  static constexpr foundation::Duration kMaxIdleWindowTimeout =
      foundation::Duration::from_seconds(7'200);
  static constexpr std::size_t kMaxAuthorizedKeyStoreSlots = 4U;
  static constexpr std::size_t kMaxPinnedSftpClientKeys = 4U;

  TransferProtocol protocol{TransferProtocol::WebDav};
  std::uint16_t listen_port{0U};  // 0 = `default_transfer_port(protocol)`
  storage::Path exported_root_directory{};  // Empty = `"/sd"` (scoped to active UserSessionKind)
  bool read_only{false};
  bool generate_one_time_pairing_password{true};
  std::uint8_t max_concurrent_clients{3U};
  foundation::Duration idle_auto_stop_timeout{kDefaultIdleWindowTimeout};

  // --- SSH Public-Key & Host-Key Configuration for `TransferProtocol::Sftp` ---
  // Enables OpenSSH `publickey` authentication against `sftp_authorized_keys_path` (defaulting to
  // `"/sd/system/ssh/authorized_keys"` when empty and `enable_sftp_public_key_auth == true`),
  // `sftp_authorized_keystore_slots`, or inline `sftp_authorized_ed25519_keys`.
  bool enable_sftp_public_key_auth{false};
  storage::Path sftp_authorized_keys_path{};
  security::KeySlotId sftp_host_key_slot{};  // Optional persistent `KeyUsage::SshHostKey` slot
  std::array<security::KeySlotId, kMaxAuthorizedKeyStoreSlots> sftp_authorized_keystore_slots{};
  std::uint8_t sftp_authorized_keystore_slot_count{0U};
  std::array<security::Ed25519PublicKey, kMaxPinnedSftpClientKeys> sftp_authorized_ed25519_keys{};
  std::uint8_t sftp_authorized_ed25519_key_count{0U};

  FileTransferWindowConfiguration& with_sftp_authorized_keys_path(
      const storage::Path& authorized_keys_file) noexcept {
    protocol = TransferProtocol::Sftp;
    sftp_authorized_keys_path = authorized_keys_file;
    enable_sftp_public_key_auth = !authorized_keys_file.empty();
    return *this;
  }

  [[nodiscard]] foundation::Status add_sftp_authorized_keystore_slot(
      security::KeySlotId public_key_slot) noexcept {
    if (!public_key_slot.is_valid()) {
      return foundation::StatusCode::InvalidHandle;
    }
    if (sftp_authorized_keystore_slot_count >= kMaxAuthorizedKeyStoreSlots) {
      return foundation::StatusCode::OutOfRange;
    }
    sftp_authorized_keystore_slots[sftp_authorized_keystore_slot_count++] = public_key_slot;
    enable_sftp_public_key_auth = true;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status add_sftp_authorized_ed25519_key(
      const security::Ed25519PublicKey& client_public_key) noexcept {
    if (client_public_key.is_zero()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (sftp_authorized_ed25519_key_count >= kMaxPinnedSftpClientKeys) {
      return foundation::StatusCode::OutOfRange;
    }
    sftp_authorized_ed25519_keys[sftp_authorized_ed25519_key_count++] = client_public_key;
    enable_sftp_public_key_auth = true;
    return foundation::Status::ok();
  }

  [[nodiscard]] constexpr std::uint16_t effective_port() const noexcept {
    return (listen_port == 0U) ? default_transfer_port(protocol) : listen_port;
  }

  [[nodiscard]] constexpr bool has_sftp_public_key_auth() const noexcept {
    if (protocol != TransferProtocol::Sftp) {
      return false;
    }
    if (enable_sftp_public_key_auth || sftp_authorized_keystore_slot_count > 0U ||
        sftp_authorized_ed25519_key_count > 0U) {
      return true;
    }
    if (!std::is_constant_evaluated()) {
      return !sftp_authorized_keys_path.empty();
    }
    return false;
  }

  [[nodiscard]] constexpr bool has_client_authentication() const noexcept {
    return generate_one_time_pairing_password || has_sftp_public_key_auth();
  }

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (listen_port != 0U && listen_port < 1024U) {
      return foundation::StatusCode::AccessDenied;
    }
    if (max_concurrent_clients == 0U || max_concurrent_clients > 8U) {
      return foundation::StatusCode::OutOfRange;
    }
    if (idle_auto_stop_timeout < kMinIdleWindowTimeout ||
        idle_auto_stop_timeout > kMaxIdleWindowTimeout) {
      return foundation::StatusCode::OutOfRange;
    }
    if (sftp_authorized_keystore_slot_count > kMaxAuthorizedKeyStoreSlots ||
        sftp_authorized_ed25519_key_count > kMaxPinnedSftpClientKeys) {
      return foundation::StatusCode::OutOfRange;
    }
    if (protocol != TransferProtocol::Sftp) {
      const bool non_empty_auth_path =
          !std::is_constant_evaluated() && !sftp_authorized_keys_path.empty();
      if (enable_sftp_public_key_auth || non_empty_auth_path ||
          sftp_host_key_slot.is_valid() || sftp_authorized_keystore_slot_count > 0U ||
          sftp_authorized_ed25519_key_count > 0U) {
        return foundation::StatusCode::InvalidArgument;
      }
    }
    for (std::uint8_t idx = 0U; idx < sftp_authorized_keystore_slot_count; ++idx) {
      if (!sftp_authorized_keystore_slots[idx].is_valid()) {
        return foundation::StatusCode::InvalidHandle;
      }
    }
    for (std::uint8_t idx = 0U; idx < sftp_authorized_ed25519_key_count; ++idx) {
      if (sftp_authorized_ed25519_keys[idx].is_zero()) {
        return foundation::StatusCode::InvalidArgument;
      }
    }
    // SECURITY INVARIANT: Writable microSD transfer windows (and all RFC 4252 SFTP windows) MUST
    // NEVER be exposed unauthenticated on LAN Wi-Fi when `generate_one_time_pairing_password` is
    // disabled unless SSH public-key authentication is configured!
    if ((!read_only || protocol == TransferProtocol::Sftp) && !has_client_authentication()) {
      return foundation::StatusCode::AuthenticationFailed;
    }
    return foundation::Status::ok();
  }
};

// Move-only ephemeral pairing credentials generated fresh for each temporary transfer window
// (holding the one-time password inside `security::SecureBuffer<48>` so it is zeroized when the
// pairing modal closes).
struct FileTransferPairingTicket {
  TransferProtocol protocol{TransferProtocol::WebDav};
  SocketEndpoint bound_endpoint{};
  foundation::StaticString<23U> one_time_username{};
  security::SecureBuffer<48U> one_time_password{};
  bool public_key_auth_enabled{false};
  foundation::StaticString<95U> connection_uri{};         // e.g. "http://192.168.1.42:8080/"
  foundation::StaticString<63U> sftp_host_fingerprint{};  // "SHA256:..." when protocol == Sftp
  foundation::MonotonicTime window_expires_at{};
};

struct ActiveTransferClientStats {
  std::uint32_t session_id{0U};
  SocketEndpoint client_endpoint{};
  TransferProtocol protocol{TransferProtocol::WebDav};
  std::uint64_t bytes_uploaded_to_sd{0ULL};
  std::uint64_t bytes_downloaded_from_sd{0ULL};
  std::uint32_t files_modified{0U};
  foundation::MonotonicTime connected_since{};
  storage::Path current_transfer_path{};
};

struct FileTransferServerSnapshot {
  bool window_active{false};
  TransferProtocol protocol{TransferProtocol::WebDav};
  SocketEndpoint bound_endpoint{};
  storage::Path exported_root{};
  bool read_only{false};
  bool sftp_public_key_auth_active{false};
  std::uint16_t active_client_sessions{0U};
  std::uint64_t cumulative_bytes_uploaded{0ULL};
  std::uint64_t cumulative_bytes_downloaded{0ULL};
  foundation::Duration remaining_idle_window{foundation::Duration::zero()};
};

// Client controlling Gearbox6's on-demand local Wi-Fi PC file-transfer server (`WebDav`,
// `HttpBrowser`, and `Sftp`). Starting a transfer window automatically acquires a
// `BurstPurpose::LocalFileTransferServer` Wi-Fi lease inside `NetworkManagerService`, and stopping
// (or idle auto-stop expiration) tears down the server and drops Wi-Fi back to 0 mA.
class FileTransferServerClient {
 public:
  static constexpr std::string_view kServiceName = kNetworkManagerServiceName;

  FileTransferServerClient() noexcept = default;
  explicit FileTransferServerClient(system::DescriptorHandle server_ctl_endpoint) noexcept
      : endpoint_(std::move(server_ctl_endpoint)) {}

  FileTransferServerClient(const FileTransferServerClient&) = delete;
  FileTransferServerClient& operator=(const FileTransferServerClient&) = delete;
  FileTransferServerClient(FileTransferServerClient&&) noexcept = default;
  FileTransferServerClient& operator=(FileTransferServerClient&&) noexcept = default;
  ~FileTransferServerClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<FileTransferServerClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static FileTransferServerClient adopt(
      system::DescriptorHandle server_ctl_endpoint) noexcept {
    return FileTransferServerClient{std::move(server_ctl_endpoint)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return endpoint_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return endpoint_.borrow(); }

  // Wakes Wi-Fi via `BurstPurpose::LocalFileTransferServer`, generates fresh CSPRNG one-time
  // pairing credentials (when enabled), configures SFTP `authorized_keys` / KeyStore public keys,
  // binds the selected LAN listener, and returns the `FileTransferPairingTicket`.
  [[nodiscard]] foundation::Expected<FileTransferPairingTicket> start_window(
      const FileTransferWindowConfiguration& configuration = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-coroutine thin wrapper eagerly capturing `configuration` before suspension so default `= {}`
  // temporaries never dangle across lazy `Task` scheduling.
  [[nodiscard]] coroutines::Task<foundation::Expected<FileTransferPairingTicket>>
  async_start_window(
      const FileTransferWindowConfiguration& configuration = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    auto pending = begin_async_start_window(configuration, deadline);
    return complete_async_start_window(std::move(pending), executor, deadline);
  }

  // Invalidates any existing active client sessions and issues a fresh one-time pairing password.
  [[nodiscard]] foundation::Expected<FileTransferPairingTicket> regenerate_one_time_credentials(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Cleanly flushes open VFS writes, disconnects active clients, closes the listening socket, and
  // releases the daemon's `WifiBurstLease`.
  [[nodiscard]] foundation::Status stop_window(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_stop_window(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<FileTransferServerSnapshot> query_status(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> list_active_client_sessions(
      std::span<ActiveTransferClientStats> out_sessions,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

 private:
  [[nodiscard]] foundation::Expected<system::DescriptorHandle> begin_async_start_window(
      const FileTransferWindowConfiguration& configuration,
      foundation::Deadline deadline) const noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<FileTransferPairingTicket>>
  complete_async_start_window(foundation::Expected<system::DescriptorHandle> pending_operation,
                              coroutines::IAsyncExecutor* executor,
                              foundation::Deadline deadline) noexcept;

  system::DescriptorHandle endpoint_{};
};

static_assert(FileTransferWindowConfiguration{}.validate().is_ok());
static_assert(FileTransferWindowConfiguration{}.effective_port() == 8080U);
// Privileged port < 1024 is rejected:
static_assert(!FileTransferWindowConfiguration{TransferProtocol::Sftp, 22U, {}, false, true, 2U,
                                               foundation::Duration::from_seconds(600)}
                   .validate()
                   .is_ok());
// Unauthenticated read-write WebDAV (`read_only == false`, `generate_one_time_pairing_password == false`)
// MUST be rejected!
static_assert(FileTransferWindowConfiguration{TransferProtocol::WebDav, 8080U, {}, false, false, 2U,
                                              foundation::Duration::from_seconds(600)}
                  .validate()
                  .code() == foundation::StatusCode::AuthenticationFailed);
// Read-write SFTP with `generate_one_time_pairing_password == false` AND `enable_sftp_public_key_auth == true`
// is accepted!
static_assert(FileTransferWindowConfiguration{TransferProtocol::Sftp, 2222U, {}, false, false, 2U,
                                              foundation::Duration::from_seconds(600), true}
                  .validate()
                  .is_ok());

}  // namespace gbx::api::networking
