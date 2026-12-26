/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   SshAgentClient.hpp
 *
 * Layer 2 cryptographic primitives, vault, TOTP, and keystore API header for ssh agent client.
 * Primary types: SshKeyType, SshPrivateKeyImportFormat, SshAgentSignFlag, SshAgentIdentity.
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

#include "gbx/Api/Security/KeyStoreClient.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::security {

enum class SshKeyType : std::uint8_t {
  SshEd25519 = 0,
  EcdsaSha2Nistp256 = 1,
};

// Supported private-key import encodings accepted by `SshAgentClient::import_identity` for sealing
// user-supplied Ed25519 / NIST P-256 SSH identities into hardware-salted `KeyStore` storage.
enum class SshPrivateKeyImportFormat : std::uint8_t {
  RawPrivateSeedOrScalar = 0,  // 32-byte Ed25519 seed or 32-byte NIST P-256 private scalar
  OpenSshPem = 1,              // `-----BEGIN OPENSSH PRIVATE KEY-----` (`openssh-key-v1`, plain or encrypted)
  Pkcs8Der = 2,                // RFC 5958 PKCS#8 `OneAsymmetricKey` DER
};

// OpenSSH agent protocol signature flags (`draft-miller-ssh-agent` §4.5.1).
enum class SshAgentSignFlag : std::uint32_t {
  None = 0U,
  RsaSha2_256 = (1U << 1),
  RsaSha2_512 = (1U << 2),
};

using SshAgentSignFlags = foundation::Flags<SshAgentSignFlag>;

[[nodiscard]] constexpr SshAgentSignFlags operator|(SshAgentSignFlag lhs,
                                                    SshAgentSignFlag rhs) noexcept {
  return SshAgentSignFlags{lhs} | SshAgentSignFlags{rhs};
}

// Public-only identity record returned by `SshAgentClient::list_identities`.
// The private signing key remains strictly sealed inside the KeyStore daemon (`KeyUsage::SshIdentity`).
struct SshAgentIdentity {
  static constexpr std::size_t kMaxWireKeyBlobBytes = 128U;
  static constexpr std::size_t kMaxCommentBytes = 63U;
  static constexpr std::size_t kMaxFingerprintBytes = 55U;  // e.g. "SHA256:<43-char-base64>"

  KeySlotId slot_id{};
  SshKeyType key_type{SshKeyType::SshEd25519};
  bool confirm_each_use_prompt{false};
  std::uint16_t wire_public_key_length{0U};
  std::array<std::uint8_t, kMaxWireKeyBlobBytes> wire_public_key_blob{};
  foundation::StaticString<kMaxCommentBytes> comment{};
  foundation::StaticString<kMaxFingerprintBytes> sha256_fingerprint{};

  [[nodiscard]] std::span<const std::uint8_t> wire_public_key() const noexcept {
    const std::size_t clamped = (wire_public_key_length <= kMaxWireKeyBlobBytes)
                                    ? static_cast<std::size_t>(wire_public_key_length)
                                    : kMaxWireKeyBlobBytes;
    return std::span<const std::uint8_t>{wire_public_key_blob.data(), clamped};
  }

  [[nodiscard]] constexpr std::string_view algorithm_identifier() const noexcept {
    switch (key_type) {
      case SshKeyType::SshEd25519:
        return "ssh-ed25519";
      case SshKeyType::EcdsaSha2Nistp256:
        return "ecdsa-sha2-nistp256";
    }
    return "ssh-ed25519";
  }
};

// RFC 4253 / RFC 8709 wire-encoded SSH signature blob (`string algorithm || string raw_sig`) ready
// for direct transmission in `SSH_MSG_USERAUTH_REQUEST`.
struct SshSignaturePacket {
  static constexpr std::size_t kMaxWireBytes = 160U;

  std::uint16_t wire_length{0U};
  std::array<std::uint8_t, kMaxWireBytes> wire_storage{};

  [[nodiscard]] std::span<const std::uint8_t> wire_bytes() const noexcept {
    const std::size_t clamped = (wire_length <= kMaxWireBytes)
                                    ? static_cast<std::size_t>(wire_length)
                                    : kMaxWireBytes;
    return std::span<const std::uint8_t>{wire_storage.data(), clamped};
  }
};

// Isolated SSH Agent IPC client used by Gearbox6's built-in Terminal SSH client
// (`networking::SshClientSession`) and Wi-Fi SFTP client. Private SSH keys NEVER enter the
// Terminal/SSH/SFTP process address space — even if a malicious remote SSH server exploits
// terminal escape parsing, it cannot exfiltrate SSH keys.
class SshAgentClient {
 public:
  static constexpr std::string_view kServiceName = kSecurityVaultServiceName;
  static constexpr std::size_t kMaxImportedKeyBytes = 4'096U;

  SshAgentClient() noexcept = default;
  explicit SshAgentClient(system::DescriptorHandle agent_endpoint) noexcept
      : endpoint_(std::move(agent_endpoint)) {}

  SshAgentClient(const SshAgentClient&) = delete;
  SshAgentClient& operator=(const SshAgentClient&) = delete;
  SshAgentClient(SshAgentClient&&) noexcept = default;
  SshAgentClient& operator=(SshAgentClient&&) noexcept = default;
  ~SshAgentClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<SshAgentClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static SshAgentClient adopt(system::DescriptorHandle agent_endpoint) noexcept {
    return SshAgentClient{std::move(agent_endpoint)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return endpoint_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return endpoint_.borrow(); }

  // Enumerates SSH public identities available in the caller's active `UserSessionKind`
  // (returns 0 identities when in `Locked`, `DecoyPlausibleDeniabilitySession`, or `GuestReadOnlySession`).
  [[nodiscard]] foundation::Expected<std::size_t> list_identities(
      std::span<SshAgentIdentity> out_identities,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_list_identities(
      std::span<SshAgentIdentity> out_identities,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Signs an `SSH_MSG_USERAUTH_REQUEST` session-bound challenge inside the isolated SSH Agent /
  // KeyStore process using `slot_id`. If `confirm_each_use_prompt` is enabled on the identity,
  // awaits out-of-band user confirmation before signing.
  [[nodiscard]] foundation::Expected<SshSignaturePacket> sign_ssh_challenge(
      KeySlotId slot_id,
      std::span<const std::uint8_t> challenge_data,
      SshAgentSignFlags sign_flags = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<SshSignaturePacket>>
  async_sign_ssh_challenge(
      KeySlotId slot_id,
      std::span<const std::uint8_t> challenge_data,
      SshAgentSignFlags sign_flags = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Generates a new hardware-protected SSH identity inside `KeyStore` (`KeyUsage::SshIdentity`)
  // and returns its public `SshAgentIdentity` descriptor.
  [[nodiscard]] foundation::Expected<SshAgentIdentity> generate_identity(
      SshKeyType key_type,
      std::string_view key_comment,
      bool confirm_each_use_prompt = false,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Imports an existing user Ed25519 or NIST P-256 SSH private key (raw 32-byte seed/scalar,
  // OpenSSH `openssh-key-v1` PEM optionally encrypted with `optional_passphrase`, or PKCS#8 DER)
  // directly into a non-exportable hardware-salted `KeyStore` (`KeyUsage::SshIdentity`) slot.
  [[nodiscard]] foundation::Expected<SshAgentIdentity> import_identity(
      SshKeyType key_type,
      SshPrivateKeyImportFormat import_format,
      std::span<const std::uint8_t> private_key_material,
      std::string_view key_comment = {},
      std::span<const std::uint8_t> optional_passphrase = {},
      bool confirm_each_use_prompt = false,
      bool allow_wrapped_backup_export = false,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Auto-detects key type (`ssh-ed25519` or `ecdsa-sha2-nistp256`) and embedded comment from an
  // `-----BEGIN OPENSSH PRIVATE KEY-----` PEM buffer and seals it into `KeyStore`.
  [[nodiscard]] foundation::Expected<SshAgentIdentity> import_openssh_pem_identity(
      std::span<const std::uint8_t> openssh_pem_bytes,
      std::string_view override_comment = {},
      std::span<const std::uint8_t> optional_passphrase = {},
      bool confirm_each_use_prompt = false,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    return import_identity(SshKeyType::SshEd25519, SshPrivateKeyImportFormat::OpenSshPem,
                           openssh_pem_bytes, override_comment, optional_passphrase,
                           confirm_each_use_prompt, false, deadline);
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<SshAgentIdentity>> async_import_identity(
      SshKeyType key_type,
      SshPrivateKeyImportFormat import_format,
      std::span<const std::uint8_t> private_key_material,
      std::string_view key_comment = {},
      std::span<const std::uint8_t> optional_passphrase = {},
      bool confirm_each_use_prompt = false,
      bool allow_wrapped_backup_export = false,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    auto pending = begin_async_import_identity(
        key_type, import_format, private_key_material, key_comment, optional_passphrase,
        confirm_each_use_prompt, allow_wrapped_backup_export, deadline);
    return complete_async_import_identity(std::move(pending), executor, deadline);
  }

  // Cryptographically scrubs and permanently deletes the SSH identity sealed in `slot_id`.
  [[nodiscard]] foundation::Status delete_identity(
      KeySlotId slot_id,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_delete_identity(
      KeySlotId slot_id,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Formats a ready-to-paste OpenSSH `authorized_keys` line (`"ssh-ed25519 AAAAC3NzaC... comment"`)
  // for copying to SD or displaying via QR/bridge.
  [[nodiscard]] static foundation::Status format_authorized_keys_line(
      const SshAgentIdentity& identity,
      foundation::StaticString<255U>& out_authorized_keys_line) noexcept;

 private:
  [[nodiscard]] foundation::Expected<system::DescriptorHandle> begin_async_import_identity(
      SshKeyType key_type,
      SshPrivateKeyImportFormat import_format,
      std::span<const std::uint8_t> private_key_material,
      std::string_view key_comment,
      std::span<const std::uint8_t> optional_passphrase,
      bool confirm_each_use_prompt,
      bool allow_wrapped_backup_export,
      foundation::Deadline deadline) const noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<SshAgentIdentity>>
  complete_async_import_identity(foundation::Expected<system::DescriptorHandle> pending_operation,
                                 coroutines::IAsyncExecutor* executor,
                                 foundation::Deadline deadline) noexcept;

  system::DescriptorHandle endpoint_{};
};

}  // namespace gbx::api::security
