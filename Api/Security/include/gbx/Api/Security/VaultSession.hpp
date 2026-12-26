/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   VaultSession.hpp
 *
 * Layer 2 cryptographic primitives, vault, TOTP, and keystore API header for vault session.
 * Primary types: VaultOpenOptions, VaultSearchFilter, VaultSecretUpdateSet, ExpiringClipboardReceipt.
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

#include "gbx/Api/Security/KeyDerivation.hpp"
#include "gbx/Api/Security/KeyStoreClient.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/Security/TotpGenerator.hpp"
#include "gbx/Api/Security/VaultEntry.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Uuid.hpp"

namespace gbx::api::security {

struct VaultOpenOptions {
  storage::Path vault_container_path{};  // Empty = active session domain's default `/sd/pim/vault.gbxv`
  foundation::Duration auto_seal_idle_timeout{foundation::Duration::from_seconds(120)};
  foundation::Optional<KeySlotId> hardware_salt_slot{foundation::kNullOpt};
  bool create_if_missing{false};
  bool read_only{false};
};

// Metadata-only filter evaluated against decrypted index headers without touching secret payloads.
struct VaultSearchFilter {
  static constexpr std::size_t kMaxQueryBytes = 63U;

  foundation::StaticString<kMaxQueryBytes> query_utf8{};
  foundation::Optional<EntryCategory> category{foundation::kNullOpt};
  foundation::StaticString<VaultEntry::kMaxTagBytes> required_tag{};
  bool favorites_only{false};
  std::uint16_t offset{0U};

  [[nodiscard]] static VaultSearchFilter by_query(
      std::string_view needle,
      foundation::Optional<EntryCategory> category_filter = foundation::kNullOpt) noexcept {
    VaultSearchFilter filter{};
    (void)filter.query_utf8.assign(needle);
    filter.category = category_filter;
    return filter;
  }
};

// Bundle of optional secret fields updated atomically alongside a `VaultEntry` upsert.
// Accepts any `SecureBuffer<N>` or byte span up to `VaultEntry::kMaxSecretPayloadBytes` (4096 B),
// covering passwords, `otpauth://` TOTP seeds, OpenSSH/PGP PEM private keys (~400-3500 B), long
// OAuth2/JWT API tokens, and multi-line recovery-code protected notes.
// Unengaged optional spans leave existing encrypted fields untouched during metadata-only edits.
struct VaultSecretUpdateSet {
  foundation::Optional<std::span<const std::uint8_t>> primary_secret{foundation::kNullOpt};
  foundation::Optional<std::span<const std::uint8_t>> totp_uri_or_seed{foundation::kNullOpt};
  foundation::Optional<std::span<const std::uint8_t>> private_key_payload{foundation::kNullOpt};
  foundation::Optional<std::span<const std::uint8_t>> protected_notes{foundation::kNullOpt};
  bool erase_primary_secret{false};
  bool erase_totp{false};
  bool erase_private_key{false};
  bool erase_protected_notes{false};

  VaultSecretUpdateSet& set_primary_secret_bytes(std::span<const std::uint8_t> bytes) noexcept {
    primary_secret = bytes;
    erase_primary_secret = false;
    return *this;
  }

  template <std::size_t Capacity>
  VaultSecretUpdateSet& set_primary_secret(const SecureBuffer<Capacity>& secret) noexcept {
    return set_primary_secret_bytes(secret.bytes());
  }

  VaultSecretUpdateSet& set_totp_bytes(std::span<const std::uint8_t> bytes) noexcept {
    totp_uri_or_seed = bytes;
    erase_totp = false;
    return *this;
  }

  template <std::size_t Capacity>
  VaultSecretUpdateSet& set_totp(const SecureBuffer<Capacity>& totp_secret) noexcept {
    return set_totp_bytes(totp_secret.bytes());
  }

  VaultSecretUpdateSet& set_private_key_bytes(std::span<const std::uint8_t> bytes) noexcept {
    private_key_payload = bytes;
    erase_private_key = false;
    return *this;
  }

  template <std::size_t Capacity>
  VaultSecretUpdateSet& set_private_key(const SecureBuffer<Capacity>& pem_or_key) noexcept {
    return set_private_key_bytes(pem_or_key.bytes());
  }

  VaultSecretUpdateSet& set_protected_notes_bytes(std::span<const std::uint8_t> bytes) noexcept {
    protected_notes = bytes;
    erase_protected_notes = false;
    return *this;
  }

  template <std::size_t Capacity>
  VaultSecretUpdateSet& set_protected_notes(const SecureBuffer<Capacity>& notes) noexcept {
    return set_protected_notes_bytes(notes.bytes());
  }

  VaultSecretUpdateSet& clear_totp() noexcept {
    totp_uri_or_seed = foundation::kNullOpt;
    erase_totp = true;
    return *this;
  }

  VaultSecretUpdateSet& clear_private_key() noexcept {
    private_key_payload = foundation::kNullOpt;
    erase_private_key = true;
    return *this;
  }

  VaultSecretUpdateSet& clear_protected_notes() noexcept {
    protected_notes = foundation::kNullOpt;
    erase_protected_notes = true;
    return *this;
  }

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if ((primary_secret.has_value() && erase_primary_secret) ||
        (totp_uri_or_seed.has_value() && erase_totp) ||
        (private_key_payload.has_value() && erase_private_key) ||
        (protected_notes.has_value() && erase_protected_notes)) {
      return foundation::StatusCode::InvalidArgument;
    }
    if ((primary_secret.has_value() &&
         primary_secret.value().size() > VaultEntry::kMaxSecretPayloadBytes) ||
        (totp_uri_or_seed.has_value() &&
         totp_uri_or_seed.value().size() > VaultEntry::kMaxSecretPayloadBytes) ||
        (private_key_payload.has_value() &&
         private_key_payload.value().size() > VaultEntry::kMaxSecretPayloadBytes) ||
        (protected_notes.has_value() &&
         protected_notes.value().size() > VaultEntry::kMaxSecretPayloadBytes)) {
      return foundation::StatusCode::MessageTooLarge;
    }
    return foundation::Status::ok();
  }
};

struct ExpiringClipboardReceipt {
  std::uint64_t clipboard_generation{0ULL};
  foundation::Duration auto_wipe_duration{foundation::Duration::from_seconds(20)};
  foundation::MonotonicTime expires_at_monotonic{};
};

struct VaultStatistics {
  std::uint32_t total_entries{0U};
  std::uint32_t totp_enabled_entries{0U};
  std::uint32_t private_key_entries{0U};
  std::uint64_t container_size_bytes{0ULL};
  foundation::Duration remaining_until_auto_seal{foundation::Duration::zero()};
  bool read_only{false};
};

// Move-only RAII unlocked session to the Gearbox6 encrypted Password & Secret Vault.
// Automatically invokes `seal_vault()` on destruction so navigating away, crashing, or closing the
// handle immediately scrubs the derived master key inside the Vault daemon.
class VaultSession {
 public:
  static constexpr std::string_view kServiceName = kSecurityVaultServiceName;
  static constexpr std::size_t kMaxSecretFieldBytes = VaultEntry::kMaxSecretPayloadBytes;
  static constexpr foundation::Duration kDefaultClipboardAutoWipe =
      foundation::Duration::from_seconds(20);
  static constexpr foundation::Duration kMaxClipboardAutoWipe =
      foundation::Duration::from_seconds(60);

  VaultSession() noexcept = default;
  explicit VaultSession(system::DescriptorHandle session_handle, bool is_read_only = false) noexcept
      : session_handle_(std::move(session_handle)), read_only_(is_read_only) {}

  VaultSession(const VaultSession&) = delete;
  VaultSession& operator=(const VaultSession&) = delete;

  VaultSession(VaultSession&& other) noexcept
      : session_handle_(std::move(other.session_handle_)),
        read_only_(std::exchange(other.read_only_, false)) {}

  VaultSession& operator=(VaultSession&& other) noexcept {
    if (this != &other) {
      (void)seal_vault();
      session_handle_ = std::move(other.session_handle_);
      read_only_ = std::exchange(other.read_only_, false);
    }
    return *this;
  }

  ~VaultSession() noexcept { (void)seal_vault(); }

  // Unlocks (or creates) an encrypted Vault container using `master_passphrase` + hardware eFuse
  // KeyStore salt via dual-core Argon2id in PSRAM.
  [[nodiscard]] static foundation::Expected<VaultSession> open_vault(
      std::span<const std::uint8_t> master_passphrase,
      const VaultOpenOptions& options = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  template <std::size_t SecretCapacity>
  [[nodiscard]] static foundation::Expected<VaultSession> open_vault(
      const SecureBuffer<SecretCapacity>& master_passphrase,
      const VaultOpenOptions& options = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    return open_vault(master_passphrase.bytes(), options, deadline);
  }

  // Non-coroutine thin wrapper capturing `options` eagerly before suspension so temporary
  // `VaultOpenOptions{}` defaults never dangle across lazy `Task` scheduling.
  [[nodiscard]] static coroutines::Task<foundation::Expected<VaultSession>> async_open_vault(
      std::span<const std::uint8_t> master_passphrase,
      const VaultOpenOptions& options = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto pending = begin_async_open_vault(master_passphrase, options, deadline);
    return complete_async_open_vault(std::move(pending), options.read_only, executor, deadline);
  }

  // Immediately scrubs the unlocked Vault master key inside the Security service and closes the
  // session handle. Safe and idempotent when already sealed.
  foundation::Status seal_vault() noexcept;

  [[nodiscard]] bool is_unlocked() const noexcept { return session_handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_unlocked(); }
  [[nodiscard]] bool is_read_only() const noexcept { return read_only_; }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return session_handle_.borrow(); }

  [[nodiscard]] foundation::Expected<VaultStatistics> statistics(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // --- Metadata-Only Search & Lookup ---

  // Metadata-only search across titles, usernames, URLs, and tags (Latin + Cyrillic case-folding)
  // without decrypting any password/token/private-key/seed ciphertext blocks.
  [[nodiscard]] foundation::Expected<std::size_t> search_entries(
      const VaultSearchFilter& filter,
      std::span<VaultEntry> out_entries,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_search_entries(
      VaultSearchFilter filter,
      std::span<VaultEntry> out_entries,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<VaultEntry> get_entry(
      VaultEntryId entry_id,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<VaultEntry> get_entry_by_uuid(
      const foundation::Uuid128& entry_uuid,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // --- On-Demand Secret Decryption (Arbitrary Span + Templated `SecureBuffer<N>` up to 4096 B) ---

  // Decrypts a single requested secret field for `entry_id` directly into `out_secret_buffer`,
  // writing its exact byte count to `*out_secret_length`. Scrubs `out_secret_buffer` before writing
  // and unconditionally zeroizes it on any error (including `StatusCode::BufferTooSmall`).
  [[nodiscard]] foundation::Status read_entry_secret(
      VaultEntryId entry_id,
      SecretFieldKind field_kind,
      std::span<std::uint8_t> out_secret_buffer,
      std::size_t* out_secret_length,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  template <std::size_t Capacity>
  [[nodiscard]] foundation::Status read_entry_secret(
      VaultEntryId entry_id,
      SecretFieldKind field_kind,
      SecureBuffer<Capacity>& out_secret,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    out_secret.zeroize();
    std::size_t actual_len = 0U;
    const foundation::Status st =
        read_entry_secret(entry_id, field_kind, out_secret.writable_capacity_span(), &actual_len,
                          deadline);
    if (!st.is_ok()) {
      out_secret.zeroize();
      return st;
    }
    return out_secret.commit_written_length(actual_len);
  }

  template <std::size_t Capacity = kMaxSecretFieldBytes>
  [[nodiscard]] foundation::Expected<SecureBuffer<Capacity>> read_entry_secret(
      VaultEntryId entry_id,
      SecretFieldKind field_kind = SecretFieldKind::PrimarySecret,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    SecureBuffer<Capacity> secret{};
    const foundation::Status st = read_entry_secret(entry_id, field_kind, secret, deadline);
    if (!st.is_ok()) {
      secret.zeroize();
      return foundation::unexpected(st);
    }
    return secret;
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_read_entry_secret(
      VaultEntryId entry_id,
      SecretFieldKind field_kind,
      std::span<std::uint8_t> out_secret_buffer,
      std::size_t* out_secret_length,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  template <std::size_t Capacity>
  [[nodiscard]] coroutines::Task<foundation::Status> async_read_entry_secret(
      VaultEntryId entry_id,
      SecretFieldKind field_kind,
      SecureBuffer<Capacity>& out_secret,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    out_secret.zeroize();
    std::size_t actual_len = 0U;
    const foundation::Status st = co_await async_read_entry_secret(
        entry_id, field_kind, out_secret.writable_capacity_span(), &actual_len, executor, deadline);
    if (!st.is_ok()) {
      out_secret.zeroize();
      co_return st;
    }
    co_return out_secret.commit_written_length(actual_len);
  }

  // --- Daemon-Side TOTP Generation (Zero Raw Seed Exposure in UI Process RAM) ---

  // Computes the live 6/7/8-digit RFC 6238 TOTP (or RFC 4226 HOTP) code inside `SecurityVaultService`
  // for `entry_id` or 128-bit `entry_uuid`, returning only `TotpCodeSample` + RTC clock health
  // without ever transmitting the entry's raw `TotpUriOrSeed` across IPC into UI application RAM.
  [[nodiscard]] foundation::Expected<TotpCodeSample> generate_entry_totp(
      VaultEntryId entry_id,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<TotpCodeSample> generate_entry_totp(
      const foundation::Uuid128& entry_uuid,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<TotpCodeSample>> async_generate_entry_totp(
      VaultEntryId entry_id,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<TotpCodeSample>> async_generate_entry_totp(
      foundation::Uuid128 entry_uuid,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // --- Atomic Entry Upsert, Delete & Master Passphrase Rotation ---

  // Atomically inserts (`entry.entry_id.is_valid() == false`) or updates an entry and re-encrypts
  // any supplied secret fields (including `PrivateKeyPayload`) via journaled temp-file commit on SD.
  [[nodiscard]] foundation::Expected<VaultEntryId> upsert_entry(
      const VaultEntry& entry_metadata,
      const VaultSecretUpdateSet& secrets = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<VaultEntryId>> async_upsert_entry(
      const VaultEntry& entry_metadata,
      const VaultSecretUpdateSet& secrets = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    auto pending = begin_async_upsert_entry(entry_metadata, secrets, deadline);
    return complete_async_upsert_entry(std::move(pending), executor, deadline);
  }

  [[nodiscard]] foundation::Status delete_entry(
      VaultEntryId entry_id,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Atomically rotates the Vault container's master passphrase: verifies `current_master_passphrase`
  // in constant time, generates a fresh CSPRNG salt, derives a new Argon2id master wrapping key,
  // re-wraps the Vault DEK via journaled atomic file replacement on microSD, and updates this live
  // `VaultSession` lease without exposing entry plaintexts.
  [[nodiscard]] foundation::Status change_master_passphrase(
      std::span<const std::uint8_t> current_master_passphrase,
      std::span<const std::uint8_t> new_master_passphrase,
      const Argon2idParameters& new_kdf_parameters =
          Argon2idParameters::tdeck_interactive_unlock(),
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  template <std::size_t CurrentCap, std::size_t NewCap>
  [[nodiscard]] foundation::Status change_master_passphrase(
      const SecureBuffer<CurrentCap>& current_master_passphrase,
      const SecureBuffer<NewCap>& new_master_passphrase,
      const Argon2idParameters& new_kdf_parameters =
          Argon2idParameters::tdeck_interactive_unlock(),
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    return change_master_passphrase(current_master_passphrase.bytes(),
                                    new_master_passphrase.bytes(), new_kdf_parameters, deadline);
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_change_master_passphrase(
      std::span<const std::uint8_t> current_master_passphrase,
      std::span<const std::uint8_t> new_master_passphrase,
      Argon2idParameters new_kdf_parameters = Argon2idParameters::tdeck_interactive_unlock(),
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto pending = begin_async_change_master_passphrase(
        current_master_passphrase, new_master_passphrase, new_kdf_parameters, deadline);
    return complete_async_change_master_passphrase(std::move(pending), executor, deadline);
  }

  // Transfers a decrypted secret directly inside the Environment from the Vault service to the
  // System Clipboard with a strict hardware-timer auto-wipe lease (default 20 seconds, clamped to
  // <= 60 seconds) so the calling UI app never even holds the plaintext password in its own heap!
  [[nodiscard]] foundation::Expected<ExpiringClipboardReceipt> copy_secret_to_expiring_clipboard(
      VaultEntryId entry_id,
      SecretFieldKind field_kind = SecretFieldKind::PrimarySecret,
      foundation::Duration auto_wipe_ttl = kDefaultClipboardAutoWipe,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

 private:
  [[nodiscard]] static foundation::Expected<system::DescriptorHandle> begin_async_open_vault(
      std::span<const std::uint8_t> master_passphrase,
      const VaultOpenOptions& options,
      foundation::Deadline deadline) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<VaultSession>>
  complete_async_open_vault(foundation::Expected<system::DescriptorHandle> pending_session,
                            bool read_only,
                            coroutines::IAsyncExecutor* executor,
                            foundation::Deadline deadline) noexcept;

  [[nodiscard]] foundation::Expected<system::DescriptorHandle> begin_async_upsert_entry(
      const VaultEntry& entry_metadata,
      const VaultSecretUpdateSet& secrets,
      foundation::Deadline deadline) const noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<VaultEntryId>>
  complete_async_upsert_entry(foundation::Expected<system::DescriptorHandle> pending_operation,
                              coroutines::IAsyncExecutor* executor,
                              foundation::Deadline deadline) noexcept;

  [[nodiscard]] foundation::Expected<system::DescriptorHandle>
  begin_async_change_master_passphrase(
      std::span<const std::uint8_t> current_master_passphrase,
      std::span<const std::uint8_t> new_master_passphrase,
      const Argon2idParameters& new_kdf_parameters,
      foundation::Deadline deadline) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Status>
  complete_async_change_master_passphrase(
      foundation::Expected<system::DescriptorHandle> pending_operation,
      coroutines::IAsyncExecutor* executor,
      foundation::Deadline deadline) noexcept;

  system::DescriptorHandle session_handle_{};
  bool read_only_{false};
};

static_assert(VaultSecretUpdateSet{}.validate().is_ok());

}  // namespace gbx::api::security
