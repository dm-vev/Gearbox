/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   KeePassReader.hpp
 *
 * Layer 2 cryptographic primitives, vault, TOTP, and keystore API header for kee pass reader.
 * Primary types: KdbxOuterCipher, KdbxInnerStreamCipher, KdbxKdfAlgorithm, KdbxHeaderInspection.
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

#include "gbx/Api/Security/KeyDerivation.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/Security/VaultEntry.hpp"
#include "gbx/Api/Security/VaultSession.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Uuid.hpp"

namespace gbx::api::security {

enum class KdbxOuterCipher : std::uint8_t {
  Unknown = 0,
  Aes256Cbc = 1,
  ChaCha20 = 2,
  TwofishUnsupported = 3,
};

enum class KdbxInnerStreamCipher : std::uint8_t {
  None = 0,
  Salsa20 = 2,
  ChaCha20 = 3,
};

enum class KdbxKdfAlgorithm : std::uint8_t {
  Unknown = 0,
  Argon2d = 1,
  Argon2id = 2,
  AesKdfLegacy = 3,
};

// Pre-unlock outer-header inspection of a KeePass `.kdbx` file on microSD.
struct KdbxHeaderInspection {
  std::uint16_t format_version_major{0U};
  std::uint16_t format_version_minor{0U};
  KdbxOuterCipher outer_cipher{KdbxOuterCipher::Unknown};
  KdbxInnerStreamCipher inner_cipher{KdbxInnerStreamCipher::None};
  KdbxKdfAlgorithm kdf_algorithm{KdbxKdfAlgorithm::Unknown};
  bool gzip_compressed{false};
  Argon2idParameters argon2_parameters{};

  [[nodiscard]] constexpr bool is_kdbx_v4() const noexcept { return format_version_major == 4U; }

  [[nodiscard]] constexpr bool fits_device_psram_budget() const noexcept {
    if (kdf_algorithm == KdbxKdfAlgorithm::Argon2id || kdf_algorithm == KdbxKdfAlgorithm::Argon2d) {
      return argon2_parameters.memory_kib <= Argon2idParameters::kAbsolutePsramCeilingKiB;
    }
    return true;
  }
};

struct KdbxSyncReport {
  std::uint32_t entries_imported{0U};
  std::uint32_t entries_updated{0U};
  std::uint32_t entries_skipped{0U};
  std::uint32_t totp_seeds_imported{0U};
  std::uint32_t private_keys_imported{0U};
  std::uint32_t oversized_attachments_skipped{0U};
};

// KeePass `.kdbx` v4 (Argon2id / Argon2d + AES-256 / ChaCha20 + HMAC-SHA-256 block stream) reader,
// importer, and atomic exporter for microSD interoperability with desktop KeePassXC / Strongbox
// (default location `/sd/pim/passwords.kdbx`).
class KeePassReader {
 public:
  static constexpr std::string_view kServiceName = kSecurityVaultServiceName;
  static constexpr std::string_view kDefaultDatabasePath = "/sd/pim/passwords.kdbx";
  static constexpr std::uint32_t kKdbxSignature1 = 0x9AA2D903U;
  static constexpr std::uint32_t kKdbxSignature2 = 0xB54BFB67U;
  static constexpr std::size_t kMinimumPreambleBytes = 12U;
  static constexpr std::size_t kMaxSecretFieldBytes = VaultEntry::kMaxSecretPayloadBytes;

  KeePassReader() noexcept = default;
  explicit KeePassReader(system::DescriptorHandle reader_session) noexcept
      : reader_session_(std::move(reader_session)) {}

  KeePassReader(const KeePassReader&) = delete;
  KeePassReader& operator=(const KeePassReader&) = delete;
  KeePassReader(KeePassReader&&) noexcept = default;
  KeePassReader& operator=(KeePassReader&&) noexcept = default;
  ~KeePassReader() noexcept { close(); }

  [[nodiscard]] static foundation::Expected<storage::Path> default_sd_path() noexcept {
    return storage::Path::parse_normalized(kDefaultDatabasePath);
  }

  // Pure deterministic validator inspecting the 12-byte `.kdbx` file preamble without VFS I/O.
  // Rejects corrupt files (`MalformedPayload`), KeePass 1.x `.kdb` files (`NotSupported`), and
  // unsupported future major versions (`SchemaVersionMismatch`).
  [[nodiscard]] static constexpr foundation::Status parse_preamble_bytes(
      std::span<const std::uint8_t> header_prefix,
      KdbxHeaderInspection& out_inspection) noexcept {
    if (header_prefix.size() < kMinimumPreambleBytes) {
      return foundation::StatusCode::BufferTooSmall;
    }
    const std::uint32_t sig1 = foundation::read_little_endian_u32(header_prefix.data());
    const std::uint32_t sig2 = foundation::read_little_endian_u32(header_prefix.data() + 4U);
    if (sig1 != kKdbxSignature1 || sig2 != kKdbxSignature2) {
      return foundation::StatusCode::MalformedPayload;
    }
    const std::uint16_t ver_minor = foundation::read_little_endian_u16(header_prefix.data() + 8U);
    const std::uint16_t ver_major = foundation::read_little_endian_u16(header_prefix.data() + 10U);
    if (ver_major < 3U) {
      return foundation::StatusCode::NotSupported;
    }
    if (ver_major > 4U) {
      return foundation::StatusCode::SchemaVersionMismatch;
    }
    out_inspection = KdbxHeaderInspection{};
    out_inspection.format_version_major = ver_major;
    out_inspection.format_version_minor = ver_minor;
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<KdbxHeaderInspection> inspect_preamble_bytes(
      std::span<const std::uint8_t> header_prefix) noexcept {
    KdbxHeaderInspection info{};
    const foundation::Status st = parse_preamble_bytes(header_prefix, info);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return info;
  }

  // Reads and validates the full unencrypted outer VariantDictionary header of `kdbx_path` on SD
  // so callers can display Argon2id memory requirements before prompting for the master password.
  [[nodiscard]] static foundation::Expected<KdbxHeaderInspection> inspect_file(
      const storage::Path& kdbx_path) noexcept;

  // Opens and authenticates a `.kdbx` v4 database in read-only streaming mode inside the isolated
  // Security parser worker (protecting the UI process from malformed XML / gzip payloads).
  [[nodiscard]] static foundation::Expected<KeePassReader> open(
      const storage::Path& kdbx_path,
      std::span<const std::uint8_t> master_passphrase,
      foundation::Optional<storage::Path> optional_keyfile_path = foundation::kNullOpt,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<KeePassReader>> async_open(
      const storage::Path& kdbx_path,
      std::span<const std::uint8_t> master_passphrase,
      foundation::Optional<storage::Path> optional_keyfile_path = foundation::kNullOpt,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto pending = begin_async_open(kdbx_path, master_passphrase, optional_keyfile_path, deadline);
    return complete_async_open(std::move(pending), executor, deadline);
  }

  void close() noexcept { (void)reader_session_.reset(); }

  [[nodiscard]] bool is_open() const noexcept { return reader_session_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_open(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return reader_session_.borrow(); }

  [[nodiscard]] foundation::Expected<KdbxHeaderInspection> header_info() const noexcept;

  // Streams parsed entry metadata (zero plaintext passwords) from the opened `.kdbx` database.
  [[nodiscard]] foundation::Expected<std::size_t> list_entries(
      std::span<VaultEntry> out_entries, std::uint32_t start_offset = 0U) const noexcept;

  // Unmasks a single entry's protected ChaCha20 inner-stream field (`Password`, `otp`, PEM private
  // key attachment, or confidential `Notes`) into `out_secret_buffer` (up to 4096 B) identified by
  // its 128-bit KeePass entry UUID, scrubbing `out_secret_buffer` before writing and on any error.
  [[nodiscard]] foundation::Status read_secret_by_uuid(
      const foundation::Uuid128& entry_uuid,
      SecretFieldKind field_kind,
      std::span<std::uint8_t> out_secret_buffer,
      std::size_t* out_secret_length,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  template <std::size_t Capacity>
  [[nodiscard]] foundation::Status read_secret_by_uuid(
      const foundation::Uuid128& entry_uuid,
      SecretFieldKind field_kind,
      SecureBuffer<Capacity>& out_secret,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    out_secret.zeroize();
    std::size_t actual_len = 0U;
    const foundation::Status st =
        read_secret_by_uuid(entry_uuid, field_kind, out_secret.writable_capacity_span(),
                            &actual_len, deadline);
    if (!st.is_ok()) {
      out_secret.zeroize();
      return st;
    }
    return out_secret.commit_written_length(actual_len);
  }

  template <std::size_t Capacity = kMaxSecretFieldBytes>
  [[nodiscard]] foundation::Expected<SecureBuffer<Capacity>> read_secret_by_uuid(
      const foundation::Uuid128& entry_uuid,
      SecretFieldKind field_kind = SecretFieldKind::PrimarySecret,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    SecureBuffer<Capacity> secret{};
    const foundation::Status st = read_secret_by_uuid(entry_uuid, field_kind, secret, deadline);
    if (!st.is_ok()) {
      secret.zeroize();
      return foundation::unexpected(st);
    }
    return secret;
  }

  // Imports entries (including `otpauth://` TOTP configurations and SSH/PEM private keys) from this
  // `.kdbx` archive directly into an unlocked Gearbox6 `VaultSession`, matching existing entries by
  // 128-bit `keepass_uuid`.
  [[nodiscard]] foundation::Expected<KdbxSyncReport> import_into_vault(
      VaultSession& destination_vault,
      bool update_existing_if_newer = true,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<KdbxSyncReport>> async_import_into_vault(
      VaultSession& destination_vault,
      bool update_existing_if_newer = true,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Atomically exports an unlocked `VaultSession` to a `.kdbx` v4 archive on microSD (defaulting
  // to ChaCha20 outer cipher + ChaCha20 inner protected stream + T-Deck 2 MiB Argon2id parameters).
  [[nodiscard]] static foundation::Status export_vault_to_kdbx(
      const VaultSession& source_vault,
      const storage::Path& target_kdbx_path,
      std::span<const std::uint8_t> export_passphrase,
      const Argon2idParameters& kdf_parameters = Argon2idParameters::tdeck_interactive_unlock(),
      KdbxOuterCipher outer_cipher = KdbxOuterCipher::ChaCha20,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Status> async_export_vault_to_kdbx(
      const VaultSession& source_vault,
      const storage::Path& target_kdbx_path,
      std::span<const std::uint8_t> export_passphrase,
      Argon2idParameters kdf_parameters = Argon2idParameters::tdeck_interactive_unlock(),
      KdbxOuterCipher outer_cipher = KdbxOuterCipher::ChaCha20,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto pending = begin_async_export_vault_to_kdbx(
        source_vault, target_kdbx_path, export_passphrase, kdf_parameters, outer_cipher, deadline);
    return complete_async_export_vault_to_kdbx(std::move(pending), executor, deadline);
  }

 private:
  [[nodiscard]] static foundation::Expected<system::DescriptorHandle> begin_async_open(
      const storage::Path& kdbx_path,
      std::span<const std::uint8_t> master_passphrase,
      const foundation::Optional<storage::Path>& optional_keyfile_path,
      foundation::Deadline deadline) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<KeePassReader>> complete_async_open(
      foundation::Expected<system::DescriptorHandle> pending_session,
      coroutines::IAsyncExecutor* executor,
      foundation::Deadline deadline) noexcept;

  [[nodiscard]] static foundation::Expected<system::DescriptorHandle>
  begin_async_export_vault_to_kdbx(
      const VaultSession& source_vault,
      const storage::Path& target_kdbx_path,
      std::span<const std::uint8_t> export_passphrase,
      const Argon2idParameters& kdf_parameters,
      KdbxOuterCipher outer_cipher,
      foundation::Deadline deadline) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Status> complete_async_export_vault_to_kdbx(
      foundation::Expected<system::DescriptorHandle> pending_operation,
      coroutines::IAsyncExecutor* executor,
      foundation::Deadline deadline) noexcept;

  system::DescriptorHandle reader_session_{};
};

static_assert([]() constexpr {
  KdbxHeaderInspection inspected{};
  const std::array<std::uint8_t, 12> kBytes{0x03U, 0xD9U, 0xA2U, 0x9AU, 0x67U, 0xFBU,
                                            0x4BU, 0xB5U, 0x00U, 0x00U, 0x04U, 0x00U};
  return KeePassReader::parse_preamble_bytes(kBytes, inspected).is_ok() && inspected.is_kdbx_v4();
}());

}  // namespace gbx::api::security
