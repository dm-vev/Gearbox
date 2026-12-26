/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   KeyStoreClient.hpp
 *
 * Layer 2 cryptographic primitives, vault, TOTP, and keystore API header for key store client.
 * Primary types: KeySlotIdTag, KeyUsage, KeySlotAlgorithm, KeySlotAttributes.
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

#include "gbx/Api/Security/AeadCipher.hpp"
#include "gbx/Api/Security/HashDigest.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::security {

inline constexpr std::string_view kSecurityVaultServiceName = "gbx.env.security_vault";

struct KeySlotIdTag {};
using KeySlotId = foundation::StrongId<KeySlotIdTag, std::uint32_t>;

// Domain-specific cryptographic purpose binding enforced on every non-exportable KeyStore slot.
// A slot generated for `TlsClientAuth` can NEVER be tricked into signing an SSH challenge,
// encrypting a LoRa mesh frame, or unsealing a Wi-Fi PSK.
enum class KeyUsage : std::uint8_t {
  VaultMaster = 0,
  SshIdentity = 1,
  MeshNodeIdentity = 2,
  TlsClientAuth = 3,
  WifiCredential = 4,
  PackageTrust = 5,
  MeshChannelPsk = 6,
  MeshRoomCredential = 7,
  CompanionBridgeToken = 8,
  CompanionAuthToken = 9,
  MailCredential = 10,
  AiProviderApiKey = 11,
  BackupMasterKey = 12,
  SshHostKey = 13,
};

[[nodiscard]] constexpr std::string_view key_usage_name(KeyUsage usage) noexcept {
  switch (usage) {
    case KeyUsage::VaultMaster: return "VaultMaster";
    case KeyUsage::SshIdentity: return "SshIdentity";
    case KeyUsage::MeshNodeIdentity: return "MeshNodeIdentity";
    case KeyUsage::TlsClientAuth: return "TlsClientAuth";
    case KeyUsage::WifiCredential: return "WifiCredential";
    case KeyUsage::PackageTrust: return "PackageTrust";
    case KeyUsage::MeshChannelPsk: return "MeshChannelPsk";
    case KeyUsage::MeshRoomCredential: return "MeshRoomCredential";
    case KeyUsage::CompanionBridgeToken: return "CompanionBridgeToken";
    case KeyUsage::CompanionAuthToken: return "CompanionAuthToken";
    case KeyUsage::MailCredential: return "MailCredential";
    case KeyUsage::AiProviderApiKey: return "AiProviderApiKey";
    case KeyUsage::BackupMasterKey: return "BackupMasterKey";
    case KeyUsage::SshHostKey: return "SshHostKey";
  }
  return "Unknown";
}

enum class KeySlotAlgorithm : std::uint8_t {
  Ed25519 = 0,
  X25519 = 1,
  EcdsaNistP256 = 2,
  Aes256Gcm = 3,
  HmacSha256 = 4,
  SealedSecretBlob = 5,
  Aes128 = 6,           // MeshCore 128-bit group channel cipher / CMAC primitive
  Aes128Gcm = 7,        // 128-bit AEAD wrapping / session primitive
  Aes128Ctr = 8,        // Meshtastic 128-bit AES-CTR over-the-air packet encryption
  Aes256Ctr = 9,        // Meshtastic 256-bit AES-CTR over-the-air packet encryption
  ChaCha20Poly1305 = 10,
};

[[nodiscard]] constexpr std::string_view key_slot_algorithm_name(
    KeySlotAlgorithm algorithm) noexcept {
  switch (algorithm) {
    case KeySlotAlgorithm::Ed25519: return "Ed25519";
    case KeySlotAlgorithm::X25519: return "X25519";
    case KeySlotAlgorithm::EcdsaNistP256: return "EcdsaNistP256";
    case KeySlotAlgorithm::Aes256Gcm: return "Aes256Gcm";
    case KeySlotAlgorithm::HmacSha256: return "HmacSha256";
    case KeySlotAlgorithm::SealedSecretBlob: return "SealedSecretBlob";
    case KeySlotAlgorithm::Aes128: return "Aes128";
    case KeySlotAlgorithm::Aes128Gcm: return "Aes128Gcm";
    case KeySlotAlgorithm::Aes128Ctr: return "Aes128Ctr";
    case KeySlotAlgorithm::Aes256Ctr: return "Aes256Ctr";
    case KeySlotAlgorithm::ChaCha20Poly1305: return "ChaCha20Poly1305";
  }
  return "Unknown";
}

[[nodiscard]] constexpr bool is_asymmetric_key_algorithm(KeySlotAlgorithm algorithm) noexcept {
  return algorithm == KeySlotAlgorithm::Ed25519 || algorithm == KeySlotAlgorithm::X25519 ||
         algorithm == KeySlotAlgorithm::EcdsaNistP256;
}

struct KeySlotAttributes {
  static constexpr std::size_t kMaxLabelBytes = 47U;

  KeySlotId slot_id{};
  KeyUsage usage{KeyUsage::VaultMaster};
  KeySlotAlgorithm algorithm{KeySlotAlgorithm::Ed25519};
  system::SecurityDomainId owner_domain{system::SecurityDomainId::default_user_domain()};
  bool non_exportable{true};
  bool allow_wrapped_backup_export{false};
  bool hardware_efuse_salted{true};
  bool requires_unlocked_session{true};
  system::UtcTimestamp created_utc{};
  Sha256DigestValue public_spki_sha256{};
  foundation::StaticString<kMaxLabelBytes> label{};
};

struct KeyGenerationSpec {
  static constexpr std::size_t kMaxLabelBytes = KeySlotAttributes::kMaxLabelBytes;

  KeyUsage usage{KeyUsage::SshIdentity};
  KeySlotAlgorithm algorithm{KeySlotAlgorithm::Ed25519};
  bool requires_unlocked_session{true};
  bool allow_wrapped_backup_export{false};
  foundation::StaticString<kMaxLabelBytes> label{};

  [[nodiscard]] static KeyGenerationSpec make(
      KeyUsage key_usage, KeySlotAlgorithm key_algo, std::string_view slot_label,
      bool require_unlock = true, bool allow_backup_wrap = false) noexcept {
    KeyGenerationSpec spec{};
    spec.usage = key_usage;
    spec.algorithm = key_algo;
    spec.requires_unlocked_session = require_unlock;
    spec.allow_wrapped_backup_export = allow_backup_wrap;
    (void)spec.label.assign(slot_label);
    return spec;
  }
};

// Client to the isolated hardware-salted KeyStore / Keymaster daemon.
// Private asymmetric keys, symmetric wrapping keys, Mesh channel PSKs, and Wi-Fi / Companion
// credentials reside sealed under an eFuse-derived root wrapping key inside internal Flash and
// NEVER enter untrusted application PSRAM heaps in plaintext.
class KeyStoreClient {
 public:
  static constexpr std::string_view kServiceName = kSecurityVaultServiceName;
  static constexpr std::size_t kMaxPublicKeyBytes = 128U;
  static constexpr std::size_t kMaxSignatureBytes = 128U;
  static constexpr std::size_t kMaxWrappedKeyBlobBytes = 1'024U;
  static constexpr std::size_t kMaxSealedSecretBytes = 1'024U;

  KeyStoreClient() noexcept = default;
  explicit KeyStoreClient(system::DescriptorHandle keystore_endpoint) noexcept
      : endpoint_(std::move(keystore_endpoint)) {}

  KeyStoreClient(const KeyStoreClient&) = delete;
  KeyStoreClient& operator=(const KeyStoreClient&) = delete;
  KeyStoreClient(KeyStoreClient&&) noexcept = default;
  KeyStoreClient& operator=(KeyStoreClient&&) noexcept = default;
  ~KeyStoreClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<KeyStoreClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static KeyStoreClient adopt(system::DescriptorHandle keystore_endpoint) noexcept {
    return KeyStoreClient{std::move(keystore_endpoint)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return endpoint_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return endpoint_.borrow(); }

  // --- Key Generation & Slot Inspection ---

  // Generates a fresh hardware-TRNG key inside a non-exportable hardware-salted KeyStore slot.
  [[nodiscard]] foundation::Expected<KeySlotAttributes> generate_key(
      const KeyGenerationSpec& spec,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<KeySlotAttributes> generate_key(
      KeyUsage usage, KeySlotAlgorithm algorithm, std::string_view label,
      bool requires_unlocked_session = true,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    return generate_key(
        KeyGenerationSpec::make(usage, algorithm, label, requires_unlocked_session), deadline);
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<KeySlotAttributes>> async_generate_key(
      KeyGenerationSpec spec,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<KeySlotAttributes> inspect_slot(
      KeySlotId slot_id,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> list_slots(
      std::span<KeySlotAttributes> out_slots,
      foundation::Optional<KeyUsage> usage_filter = foundation::kNullOpt,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Exports ONLY the public key (raw 32-byte Ed25519/X25519 or DER SubjectPublicKeyInfo for P-256)
  // associated with `slot_id`. Fails with `StatusCode::AccessDenied` for symmetric/secret slots.
  [[nodiscard]] foundation::Expected<std::size_t> export_public_key(
      KeySlotId slot_id, std::span<std::uint8_t> out_public_key,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // --- Asymmetric Signing & X25519 / ECDH Key Agreement ---

  // Signs `payload_to_sign` inside the KeyStore process using `slot_id` without ever exposing the
  // private key bytes to the calling process (used by mTLS `TlsStream`, SSH, and LoRa Mesh).
  [[nodiscard]] foundation::Expected<std::size_t> sign_with_slot(
      KeySlotId slot_id,
      std::span<const std::uint8_t> payload_to_sign,
      std::span<std::uint8_t> out_signature,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_sign_with_slot(
      KeySlotId slot_id,
      std::span<const std::uint8_t> payload_to_sign,
      std::span<std::uint8_t> out_signature,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Performs X25519 / ECDH key agreement inside the KeyStore using `slot_id` and derives a
  // domain-separated 256-bit session key via HKDF-SHA-256 into `out_derived_key`.
  [[nodiscard]] foundation::Status ecdh_with_slot(
      KeySlotId slot_id,
      std::span<const std::uint8_t> peer_public_key,
      std::string_view hkdf_domain_info,
      SecureKey256& out_derived_key,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_ecdh_with_slot(
      KeySlotId slot_id,
      std::span<const std::uint8_t> peer_public_key,
      std::string_view hkdf_domain_info,
      SecureKey256& out_derived_key,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    auto pending =
        begin_async_ecdh_with_slot(slot_id, peer_public_key, hkdf_domain_info, deadline);
    return complete_async_ecdh_with_slot(std::move(pending), &out_derived_key, executor, deadline);
  }

  // --- Symmetric AEAD Encryption, CTR Stream Encryption, Key Wrapping & HMAC ---

  // Performs authenticated encryption inside the KeyStore using a symmetric AEAD slot
  // (`Aes256Gcm`, `Aes128Gcm`, or `ChaCha20Poly1305`, e.g., `VaultMaster` or `BackupMasterKey`).
  [[nodiscard]] foundation::Status encrypt_with_slot(
      KeySlotId slot_id,
      const AeadNonce96& nonce,
      std::span<const std::uint8_t> associated_data,
      std::span<const std::uint8_t> plaintext,
      std::span<std::uint8_t> out_ciphertext,
      AeadTag128& out_tag,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Performs authenticated decryption inside the KeyStore using a symmetric AEAD slot, zeroizing
  // `out_plaintext` unconditionally on any authentication tag or capability failure.
  [[nodiscard]] foundation::Status decrypt_with_slot(
      KeySlotId slot_id,
      const AeadNonce96& nonce,
      std::span<const std::uint8_t> associated_data,
      std::span<const std::uint8_t> ciphertext,
      const AeadTag128& expected_tag,
      std::span<std::uint8_t> out_plaintext,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Applies AES-128-CTR / AES-256-CTR or AES-128 block/stream cipher operation inside the KeyStore
  // (used by `MeshRadioService` for Meshtastic `Aes128Ctr`/`Aes256Ctr` and MeshCore `Aes128`
  // `MeshChannelPsk` slots without exposing channel PSKs in application RAM).
  [[nodiscard]] foundation::Status stream_ctr_with_slot(
      KeySlotId slot_id,
      std::span<const std::uint8_t, 16U> initial_counter_block,
      std::span<const std::uint8_t> input_bytes,
      std::span<std::uint8_t> out_bytes,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Computes HMAC-SHA-256 inside the KeyStore using an `HmacSha256` slot.
  [[nodiscard]] foundation::Expected<Sha256DigestValue> hmac_with_slot(
      KeySlotId slot_id,
      std::span<const std::uint8_t> message,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Wraps (AEAD-seals with fresh CSPRNG nonce + domain-bound AAD) `key_material_to_wrap` under a
  // `VaultMaster` or `BackupMasterKey` slot into `out_wrapped_blob` (`nonce || ciphertext || tag`).
  [[nodiscard]] foundation::Expected<std::size_t> wrap_with_slot(
      KeySlotId wrapping_slot_id,
      std::span<const std::uint8_t> associated_data,
      std::span<const std::uint8_t> key_material_to_wrap,
      std::span<std::uint8_t> out_wrapped_blob,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Unwraps an AEAD-wrapped key blob produced by `wrap_with_slot` using `wrapping_slot_id`,
  // zeroizing `out_unwrapped_key` on any integrity or permission failure.
  [[nodiscard]] foundation::Expected<std::size_t> unwrap_with_slot(
      KeySlotId wrapping_slot_id,
      std::span<const std::uint8_t> associated_data,
      std::span<const std::uint8_t> wrapped_blob,
      std::span<std::uint8_t> out_unwrapped_key,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  template <std::size_t Capacity>
  [[nodiscard]] foundation::Status unwrap_with_slot(
      KeySlotId wrapping_slot_id,
      std::span<const std::uint8_t> associated_data,
      std::span<const std::uint8_t> wrapped_blob,
      SecureBuffer<Capacity>& out_unwrapped_key,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    out_unwrapped_key.zeroize();
    const auto unwrapped_len =
        unwrap_with_slot(wrapping_slot_id, associated_data, wrapped_blob,
                         out_unwrapped_key.writable_capacity_span(), deadline);
    if (!unwrapped_len.has_value()) {
      out_unwrapped_key.zeroize();
      return unwrapped_len.error();
    }
    return out_unwrapped_key.commit_written_length(unwrapped_len.value());
  }

  // --- Wrapped Slot Backup Export & Import (`allow_wrapped_backup_export` Enforced) ---

  // Exports an AEAD-wrapped backup blob of `target_slot_id` encrypted under `wrapping_key_slot_id`
  // (e.g. `KeyUsage::BackupMasterKey`). Strictly rejected with `StatusCode::AccessDenied` unless
  // `target_slot_id` was created with `allow_wrapped_backup_export == true`.
  [[nodiscard]] foundation::Expected<std::size_t> export_wrapped_slot(
      KeySlotId target_slot_id,
      KeySlotId wrapping_key_slot_id,
      std::span<const std::uint8_t> associated_data,
      std::span<std::uint8_t> out_wrapped_slot_blob,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Imports an AEAD-wrapped key or backup-exported slot into persistent KeyStore storage.
  [[nodiscard]] foundation::Expected<KeySlotAttributes> import_wrapped_slot(
      KeyUsage usage,
      KeySlotAlgorithm algorithm,
      std::string_view label,
      std::span<const std::uint8_t> wrapped_slot_blob,
      foundation::Optional<KeySlotId> unwrapping_slot = foundation::kNullOpt,
      std::span<const std::uint8_t> associated_data = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Backward-compatible alias for `import_wrapped_slot` without explicit AAD.
  [[nodiscard]] foundation::Expected<KeySlotAttributes> import_wrapped_key(
      KeyUsage usage, KeySlotAlgorithm algorithm, std::string_view label,
      std::span<const std::uint8_t> wrapped_key_blob,
      foundation::Optional<KeySlotId> unwrapping_slot = foundation::kNullOpt,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    return import_wrapped_slot(usage, algorithm, label, wrapped_key_blob, unwrapping_slot, {},
                               deadline);
  }

  // --- Hardware-Salted Secret Sealing & Authorized Unsealing (`SealedSecretBlob`) ---

  // Seals an opaque credential (`WifiCredential`, `CompanionAuthToken`, `CompanionBridgeToken`,
  // `MailCredential`, `AiProviderApiKey`, or `MeshRoomCredential`) into an eFuse-salted
  // `KeySlotAlgorithm::SealedSecretBlob` slot and returns its `KeySlotId` reference.
  [[nodiscard]] foundation::Expected<KeySlotAttributes> seal_secret(
      KeyUsage usage,
      std::string_view label,
      std::span<const std::uint8_t> plaintext_secret,
      bool requires_unlocked_session = false,
      bool allow_wrapped_backup_export = false,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<KeySlotAttributes> seal_secret_into_slot(
      KeyUsage usage, std::string_view label,
      std::span<const std::uint8_t> plaintext_secret,
      bool requires_unlocked_session = false,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    return seal_secret(usage, label, plaintext_secret, requires_unlocked_session, false, deadline);
  }

  // Unseals a `KeySlotAlgorithm::SealedSecretBlob` slot for an authorized caller in the owning
  // `SecurityDomainId` (e.g., `NetworkManagerService` retrieving a `WifiCredential` PSK or
  // `CompanionSyncService` retrieving an `AiProviderApiKey` / `MailCredential`), scrubbing
  // `out_plaintext_buffer` on any error.
  [[nodiscard]] foundation::Status unseal_secret(
      KeySlotId sealed_slot_id,
      std::span<std::uint8_t> out_plaintext_buffer,
      std::size_t* out_secret_length,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  template <std::size_t Capacity>
  [[nodiscard]] foundation::Status unseal_secret(
      KeySlotId sealed_slot_id,
      SecureBuffer<Capacity>& out_secret,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    out_secret.zeroize();
    std::size_t actual_len = 0U;
    const foundation::Status st =
        unseal_secret(sealed_slot_id, out_secret.writable_capacity_span(), &actual_len, deadline);
    if (!st.is_ok()) {
      out_secret.zeroize();
      return st;
    }
    return out_secret.commit_written_length(actual_len);
  }

  // Cryptographically scrubs and permanently removes `slot_id` from persistent KeyStore storage.
  [[nodiscard]] foundation::Status delete_slot(
      KeySlotId slot_id,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

 private:
  [[nodiscard]] foundation::Expected<system::DescriptorHandle> begin_async_ecdh_with_slot(
      KeySlotId slot_id,
      std::span<const std::uint8_t> peer_public_key,
      std::string_view hkdf_domain_info,
      foundation::Deadline deadline) const noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Status> complete_async_ecdh_with_slot(
      foundation::Expected<system::DescriptorHandle> pending_operation,
      SecureKey256* out_derived_key,
      coroutines::IAsyncExecutor* executor,
      foundation::Deadline deadline) noexcept;

  system::DescriptorHandle endpoint_{};
};

static_assert(is_asymmetric_key_algorithm(KeySlotAlgorithm::Ed25519));
static_assert(!is_asymmetric_key_algorithm(KeySlotAlgorithm::Aes256Ctr));
static_assert(key_usage_name(KeyUsage::AiProviderApiKey) == "AiProviderApiKey");

}  // namespace gbx::api::security
