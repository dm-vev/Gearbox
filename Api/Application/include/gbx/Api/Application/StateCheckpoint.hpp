/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiApplication
 * File:   StateCheckpoint.hpp
 *
 * Layer 2 application lifecycle, manifest, settings, and runtime API header for state checkpoint.
 * Primary types: CheckpointRestoreDisposition, CheckpointRecoveryReport, CheckpointConstants, CheckpointWriter.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Api/Application/PackageManifest.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/Security/UserSessionKind.hpp"
#include "gbx/Api/Storage/AtomicFileCommitter.hpp"
#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/Storage/SystemDirectories.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Hash.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::api::application {

// Deterministic FourCC section identifier for structured `.chk` application state snapshots.
[[nodiscard]] constexpr std::uint32_t make_checkpoint_section_tag(char c0, char c1, char c2,
                                                                  char c3) noexcept {
  return static_cast<std::uint32_t>(static_cast<std::uint8_t>(c0)) |
         (static_cast<std::uint32_t>(static_cast<std::uint8_t>(c1)) << 8U) |
         (static_cast<std::uint32_t>(static_cast<std::uint8_t>(c2)) << 16U) |
         (static_cast<std::uint32_t>(static_cast<std::uint8_t>(c3)) << 24U);
}

namespace checkpoint_tags {
inline constexpr std::uint32_t kNavigationStack = make_checkpoint_section_tag('N', 'A', 'V', 'S');
inline constexpr std::uint32_t kScrollViewport = make_checkpoint_section_tag('S', 'C', 'R', 'L');
inline constexpr std::uint32_t kDraftTextEditor = make_checkpoint_section_tag('D', 'R', 'F', 'T');
inline constexpr std::uint32_t kSelectionCursor = make_checkpoint_section_tag('S', 'E', 'L', 'C');
inline constexpr std::uint32_t kApplicationModel = make_checkpoint_section_tag('A', 'P', 'P', 'M');
}  // namespace checkpoint_tags

// Returns true when `domain_id` permits persisting `.chk` hibernation snapshots to microSD.
// Quarantined lock-screen (`Locked`) and `GuestReadOnlySession` domains strictly forbid SD writes
// (`DESIGN_SYSTEM.md` §7 & `SessionDomainMapper::policy_for`).
[[nodiscard]] constexpr bool domain_allows_checkpoint_write(
    system::SecurityDomainId domain_id) noexcept {
  if (domain_id.raw() == security::SessionDomainMapper::kQuarantinedLockScreenDomainRaw ||
      domain_id.raw() == security::SessionDomainMapper::kGuestReadOnlyDomainRaw) {
    return false;
  }
  return true;
}

// Maps a kernel `SecurityDomainId` to its compartmentalized `storage::SessionProfileLayout` so
// Primary (`/sd/sys/state/*.chk`), Decoy/Clean (`/sd/sys/profiles/clean/sys/state/*.chk`), and
// secondary compartmentalized domains never cross-contaminate checkpoints (`DESIGN_SYSTEM.md` §7).
[[nodiscard]] inline foundation::Expected<storage::SessionProfileLayout>
resolve_session_profile_for_domain(system::SecurityDomainId domain_id) noexcept {
  if (domain_id.raw() == security::SessionDomainMapper::kQuarantinedLockScreenDomainRaw) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::AccessDenied});
  }
  if (domain_id.is_system_domain()) {
    return storage::SessionProfileLayout::system_global();
  }
  if (domain_id == system::SecurityDomainId::default_user_domain()) {
    return storage::SessionProfileLayout::primary_user();
  }
  if (domain_id.raw() == security::SessionDomainMapper::kDecoySessionDomainRaw) {
    return storage::SessionProfileLayout::isolated_profile(domain_id, "clean");
  }
  if (domain_id.raw() == security::SessionDomainMapper::kGuestReadOnlyDomainRaw) {
    return storage::SessionProfileLayout::isolated_profile(domain_id, "guest");
  }
  foundation::StaticString<storage::SessionProfileLayout::kMaxProfileSlugBytes> dynamic_slug{};
  (void)dynamic_slug.assign("domain_");
  (void)dynamic_slug.append_unsigned(domain_id.raw());
  return storage::SessionProfileLayout::isolated_profile(domain_id, dynamic_slug.view());
}

// Resolves the active `storage::SessionProfileLayout` of the calling World1 process directly from
// `system::CurrentProcess::security_domain()`.
[[nodiscard]] inline foundation::Expected<storage::SessionProfileLayout>
resolve_current_process_session_profile() noexcept {
  return resolve_session_profile_for_domain(system::CurrentProcess::security_domain());
}

// Resolves the canonical profile-scoped SD state snapshot path (`/sd/sys/state/<app_id>.chk` for
// PrimaryOwnerSession, `/sd/sys/profiles/<slug>/sys/state/<app_id>.chk` for Decoy/Clean or
// secondary isolated sessions) for freezing suspended background apps out of 8 MB PSRAM.
[[nodiscard]] inline foundation::Expected<storage::Path> checkpoint_path_for_app(
    std::string_view app_id, const storage::SessionProfileLayout& session_profile) noexcept {
  if (!is_valid_app_identifier(app_id)) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
  }
  foundation::StaticString<47U> file_name{};
  if (!file_name.assign(app_id) || !file_name.append(".chk")) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
  }
  return storage::SystemDirectories::resolve_subpath(
      storage::StandardDirectory::SystemState, file_name.view(), session_profile);
}

// Active-domain overload resolving `CurrentProcess::security_domain()` automatically rather than
// hardcoding `SessionProfileLayout::primary_user()`.
[[nodiscard]] inline foundation::Expected<storage::Path> checkpoint_path_for_app(
    std::string_view app_id) noexcept {
  const auto active_profile = resolve_current_process_session_profile();
  if (!active_profile.has_value()) {
    return foundation::unexpected(active_profile.error());
  }
  return checkpoint_path_for_app(app_id, active_profile.value());
}

// Resolves the profile-scoped quarantine path `<SystemState>/<app_id>.corrupt.chk` used when a
// damaged or version-incompatible `.chk` snapshot is sidelined during startup recovery.
[[nodiscard]] inline foundation::Expected<storage::Path> quarantined_checkpoint_path_for_app(
    std::string_view app_id, const storage::SessionProfileLayout& session_profile) noexcept {
  if (!is_valid_app_identifier(app_id)) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
  }
  foundation::StaticString<47U> file_name{};
  if (!file_name.assign(app_id) || !file_name.append(".corrupt.chk")) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
  }
  return storage::SystemDirectories::resolve_subpath(
      storage::StandardDirectory::SystemState, file_name.view(), session_profile);
}

// Moves a corrupt, oversized, or schema-mismatched `.chk` snapshot out of the active launch path
// into `<app_id>.corrupt.chk` (falling back to `Directory::remove_file` if rename fails) so the
// application can open fresh without repeatedly tripping over bad SD state.
[[nodiscard]] inline foundation::Status quarantine_bad_checkpoint_file(
    std::string_view app_id, const storage::Path& active_chk_path,
    const storage::SessionProfileLayout& session_profile,
    storage::Path* out_quarantine_path = nullptr) noexcept {
  if (out_quarantine_path != nullptr) {
    *out_quarantine_path = storage::Path{};
  }
  const auto quar_path = quarantined_checkpoint_path_for_app(app_id, session_profile);
  if (quar_path.has_value() &&
      domain_allows_checkpoint_write(session_profile.security_domain())) {
    (void)storage::Directory::remove_file(quar_path.value());
    const foundation::Status ren_st =
        storage::Directory::rename(active_chk_path, quar_path.value());
    if (ren_st.is_ok()) {
      if (out_quarantine_path != nullptr) {
        *out_quarantine_path = quar_path.value();
      }
      return foundation::Status::ok();
    }
  }
  return storage::Directory::remove_file(active_chk_path);
}

// Unlinks an active `.chk` snapshot immediately after reading it into RAM on thaw so that if
// poisoned restored state causes a fault during execution, the next relaunch starts clean instead
// of entering a 3-strike World1 crash-quarantine loop (`DESIGN_SYSTEM.md` §1).
[[nodiscard]] inline foundation::Status consume_active_checkpoint_file(
    const storage::Path& active_chk_path) noexcept {
  return storage::Directory::remove_file(active_chk_path);
}

// Outcome taxonomy for startup `.chk` snapshot thaw and automatic `'Open Fresh'` recovery.
enum class CheckpointRestoreDisposition : std::uint8_t {
  NoCheckpointPresent = 0U,          // Cold start: no `.chk` existed on microSD
  RestoredConsumed = 1U,             // Valid `.chk` thawed and unlinked from active SD slot
  QuarantinedCorrupt = 2U,           // Bad magic / CRC32 / app_id hash; quarantined & opened fresh
  QuarantinedVersionMismatch = 3U,   // Schema outside `[min, current]`; quarantined & opened fresh
  QuarantinedOversized = 4U,         // Exceeded scratch arena; quarantined & opened fresh
  QuarantinedDelegateRejected = 5U,  // App delegate rejected restored payload; opened fresh
  IoFailureOpenedFresh = 6U,         // Transient VFS read failure; opened fresh
};

struct CheckpointRecoveryReport {
  CheckpointRestoreDisposition disposition{CheckpointRestoreDisposition::NoCheckpointPresent};
  foundation::Status failure_status{foundation::Status::ok()};
  storage::Path source_checkpoint_path{};
  storage::Path quarantined_path{};
  bool quarantine_succeeded{false};
  bool opened_fresh{false};
};

// Binary `.chk` container layout (little-endian):
//   File Header (32 bytes):
//     [0..3]   magic              = 0x4B434247 ("GBCK")
//     [4..5]   container_version  = 1
//     [6..7]   app_schema_version = caller-supplied schema revision
//     [8..15]  app_id_hash64      = FNV-1a 64-bit hash of `app_id`
//     [16..17] section_count
//     [18..19] reserved           = 0
//     [20..23] payload_bytes      (total bytes following the 32-byte header)
//     [24..27] payload_crc32      (IEEE CRC32 over all section bytes)
//     [28..31] header_crc32       (IEEE CRC32 over header bytes `[0..27]`)
//   Each Section:
//     [0..3]   section_tag        (FourCC u32)
//     [4..7]   section_bytes
//     [8..11]  section_crc32      (IEEE CRC32 over section data bytes)
//     [12..]   section_data
struct CheckpointConstants {
  static constexpr std::uint32_t kFileMagic = 0x4B434247U;  // "GBCK"
  static constexpr std::uint16_t kContainerVersion = 1U;
  static constexpr std::size_t kFileHeaderBytes = 32U;
  static constexpr std::size_t kSectionHeaderBytes = 12U;
  static constexpr std::uint16_t kMaxSections = 64U;
};

// Deterministic zero-heap writer producing CRC32-sealed `.chk` state snapshots in a caller buffer
// and atomically committing them to `/sd/sys/state/<app_id>.chk` (or isolated profile path).
class CheckpointWriter {
 public:
  CheckpointWriter(std::span<std::uint8_t> target_arena, std::string_view owner_app_id,
                   std::uint16_t app_schema_version = 1U) noexcept
      : arena_(target_arena),
        app_id_hash_(foundation::hash_fnv1a_64(owner_app_id)),
        schema_version_(app_schema_version) {
    if (!is_valid_app_identifier(owner_app_id) || app_schema_version == 0U) {
      sticky_error_ = foundation::StatusCode::InvalidArgument;
    } else if (arena_.size() < CheckpointConstants::kFileHeaderBytes) {
      sticky_error_ = foundation::StatusCode::BufferTooSmall;
    } else {
      std::memset(arena_.data(), 0, CheckpointConstants::kFileHeaderBytes);
      cursor_ = CheckpointConstants::kFileHeaderBytes;
    }
  }

  CheckpointWriter(const CheckpointWriter&) = delete;
  CheckpointWriter& operator=(const CheckpointWriter&) = delete;

  [[nodiscard]] bool is_ok() const noexcept { return sticky_error_.is_ok(); }
  [[nodiscard]] foundation::Status status() const noexcept { return sticky_error_; }
  [[nodiscard]] std::uint16_t section_count() const noexcept { return section_count_; }
  [[nodiscard]] std::size_t bytes_written() const noexcept { return cursor_; }

  [[nodiscard]] foundation::Status begin_section(std::uint32_t section_tag) noexcept {
    if (!sticky_error_.is_ok()) {
      return sticky_error_;
    }
    if (section_open_ || finalized_ || section_tag == 0U) {
      return fail(foundation::StatusCode::InvalidState);
    }
    if (section_count_ >= CheckpointConstants::kMaxSections) {
      return fail(foundation::StatusCode::OutOfRange);
    }
    if ((arena_.size() - cursor_) < CheckpointConstants::kSectionHeaderBytes) {
      return fail(foundation::StatusCode::BufferTooSmall);
    }
    active_section_header_offset_ = cursor_;
    foundation::write_little_endian_u32(arena_.data() + cursor_, section_tag);
    foundation::write_little_endian_u32(arena_.data() + cursor_ + 4U, 0U);
    foundation::write_little_endian_u32(arena_.data() + cursor_ + 8U, 0U);
    cursor_ += CheckpointConstants::kSectionHeaderBytes;
    active_section_data_offset_ = cursor_;
    section_open_ = true;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status end_section() noexcept {
    if (!sticky_error_.is_ok()) {
      return sticky_error_;
    }
    if (!section_open_) {
      return fail(foundation::StatusCode::InvalidState);
    }
    const std::size_t data_len = cursor_ - active_section_data_offset_;
    const std::uint32_t sec_crc =
        foundation::crc32_ieee(arena_.data() + active_section_data_offset_, data_len);
    foundation::write_little_endian_u32(arena_.data() + active_section_header_offset_ + 4U,
                                        static_cast<std::uint32_t>(data_len));
    foundation::write_little_endian_u32(arena_.data() + active_section_header_offset_ + 8U,
                                        sec_crc);
    section_open_ = false;
    ++section_count_;
    return foundation::Status::ok();
  }

  foundation::Status write_bool(bool flag_val) noexcept {
    return write_u8(flag_val ? 1U : 0U);
  }

  foundation::Status write_u8(std::uint8_t val) noexcept {
    std::uint8_t* dst = reserve_in_section(1U);
    if (dst == nullptr) {
      return sticky_error_;
    }
    dst[0] = val;
    return foundation::Status::ok();
  }

  foundation::Status write_u16(std::uint16_t val) noexcept {
    std::uint8_t* dst = reserve_in_section(2U);
    if (dst == nullptr) {
      return sticky_error_;
    }
    foundation::write_little_endian_u16(dst, val);
    return foundation::Status::ok();
  }

  foundation::Status write_u32(std::uint32_t val) noexcept {
    std::uint8_t* dst = reserve_in_section(4U);
    if (dst == nullptr) {
      return sticky_error_;
    }
    foundation::write_little_endian_u32(dst, val);
    return foundation::Status::ok();
  }

  foundation::Status write_i32(std::int32_t val) noexcept {
    return write_u32(static_cast<std::uint32_t>(val));
  }

  foundation::Status write_u64(std::uint64_t val) noexcept {
    std::uint8_t* dst = reserve_in_section(8U);
    if (dst == nullptr) {
      return sticky_error_;
    }
    foundation::write_little_endian_u64(dst, val);
    return foundation::Status::ok();
  }

  foundation::Status write_i64(std::int64_t val) noexcept {
    return write_u64(static_cast<std::uint64_t>(val));
  }

  foundation::Status write_bytes(std::span<const std::uint8_t> raw_slice) noexcept {
    if (!section_open_) {
      return fail(foundation::StatusCode::InvalidState);
    }
    if ((arena_.size() - cursor_) < (4U + raw_slice.size())) {
      return fail(foundation::StatusCode::BufferTooSmall);
    }
    (void)write_u32(static_cast<std::uint32_t>(raw_slice.size()));
    if (!raw_slice.empty()) {
      std::uint8_t* dst = reserve_in_section(raw_slice.size());
      if (dst == nullptr) {
        return sticky_error_;
      }
      std::memcpy(dst, raw_slice.data(), raw_slice.size());
    }
    return sticky_error_;
  }

  foundation::Status write_string(std::string_view utf8_text) noexcept {
    const auto bytes_view = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(utf8_text.data()), utf8_text.size()};
    return write_bytes(bytes_view);
  }

  // Seals the 32-byte header with payload & header IEEE CRC32 digests and returns the snapshot.
  [[nodiscard]] foundation::Expected<std::span<const std::uint8_t>> finalize() noexcept {
    if (!sticky_error_.is_ok()) {
      return foundation::unexpected(sticky_error_);
    }
    if (section_open_) {
      return foundation::unexpected(fail(foundation::StatusCode::InvalidState));
    }
    if (!finalized_) {
      const std::size_t payload_len = cursor_ - CheckpointConstants::kFileHeaderBytes;
      const std::uint32_t payload_crc = foundation::crc32_ieee(
          arena_.data() + CheckpointConstants::kFileHeaderBytes, payload_len);

      foundation::write_little_endian_u32(arena_.data() + 0U, CheckpointConstants::kFileMagic);
      foundation::write_little_endian_u16(arena_.data() + 4U,
                                          CheckpointConstants::kContainerVersion);
      foundation::write_little_endian_u16(arena_.data() + 6U, schema_version_);
      foundation::write_little_endian_u64(arena_.data() + 8U, app_id_hash_);
      foundation::write_little_endian_u16(arena_.data() + 16U, section_count_);
      foundation::write_little_endian_u16(arena_.data() + 18U, 0U);
      foundation::write_little_endian_u32(arena_.data() + 20U,
                                          static_cast<std::uint32_t>(payload_len));
      foundation::write_little_endian_u32(arena_.data() + 24U, payload_crc);

      const std::uint32_t header_crc = foundation::crc32_ieee(arena_.data(), 28U);
      foundation::write_little_endian_u32(arena_.data() + 28U, header_crc);
      finalized_ = true;
    }
    return std::span<const std::uint8_t>{arena_.data(), cursor_};
  }

  // Finalizes and crash-safely commits the `.chk` snapshot to `destination_path` via temp+rename,
  // automatically creating the profile-scoped `SystemState` parent directory if missing.
  [[nodiscard]] foundation::Status commit_to_file(const storage::Path& destination_path) noexcept {
    const auto sealed = finalize();
    if (!sealed.has_value()) {
      return sealed.error();
    }
    const storage::Path parent_dir = destination_path.parent();
    if (!parent_dir.empty()) {
      (void)storage::Directory::create_directories_recursive(parent_dir);
    }
    return storage::AtomicFileCommitter::replace_all_bytes(destination_path, sealed.value());
  }

 private:
  [[nodiscard]] std::uint8_t* reserve_in_section(std::size_t byte_count) noexcept {
    if (!sticky_error_.is_ok()) {
      return nullptr;
    }
    if (!section_open_ || finalized_) {
      sticky_error_ = foundation::StatusCode::InvalidState;
      return nullptr;
    }
    if ((arena_.size() - cursor_) < byte_count) {
      sticky_error_ = foundation::StatusCode::BufferTooSmall;
      return nullptr;
    }
    std::uint8_t* ptr = arena_.data() + cursor_;
    cursor_ += byte_count;
    return ptr;
  }

  foundation::Status fail(foundation::StatusCode err_code) noexcept {
    if (sticky_error_.is_ok()) {
      sticky_error_ = foundation::Status{err_code};
    }
    return sticky_error_;
  }

  std::span<std::uint8_t> arena_{};
  std::uint64_t app_id_hash_{0ULL};
  std::uint16_t schema_version_{1U};
  std::size_t cursor_{0U};
  std::size_t active_section_header_offset_{0U};
  std::size_t active_section_data_offset_{0U};
  std::uint16_t section_count_{0U};
  bool section_open_{false};
  bool finalized_{false};
  foundation::Status sticky_error_{foundation::Status::ok()};
};

template <std::size_t CapacityBytes = 4096U>
class InlineCheckpointWriter {
  static_assert(CapacityBytes >= 64U);

 public:
  explicit InlineCheckpointWriter(std::string_view owner_app_id,
                                  std::uint16_t app_schema_version = 1U) noexcept
      : writer_(storage_, owner_app_id, app_schema_version) {}

  InlineCheckpointWriter(const InlineCheckpointWriter&) = delete;
  InlineCheckpointWriter& operator=(const InlineCheckpointWriter&) = delete;

  ~InlineCheckpointWriter() noexcept { security::secure_zero_bytes(storage_); }

  [[nodiscard]] CheckpointWriter& writer() noexcept { return writer_; }
  [[nodiscard]] const CheckpointWriter& writer() const noexcept { return writer_; }

 private:
  alignas(8) std::array<std::uint8_t, CapacityBytes> storage_{};
  CheckpointWriter writer_;
};

// Bounds-checked zero-copy deserializer over a single verified section inside a `CheckpointReader`.
class CheckpointSectionReader {
 public:
  constexpr CheckpointSectionReader() noexcept = default;
  constexpr CheckpointSectionReader(std::uint32_t tag_value,
                                    std::span<const std::uint8_t> section_bytes) noexcept
      : tag_(tag_value), data_(section_bytes) {}

  [[nodiscard]] constexpr std::uint32_t tag() const noexcept { return tag_; }
  [[nodiscard]] constexpr std::size_t size_bytes() const noexcept { return data_.size(); }
  [[nodiscard]] constexpr std::size_t remaining_bytes() const noexcept {
    return (cursor_ <= data_.size()) ? (data_.size() - cursor_) : 0U;
  }
  [[nodiscard]] constexpr bool at_end() const noexcept { return cursor_ >= data_.size(); }
  constexpr void rewind() noexcept { cursor_ = 0U; }

  [[nodiscard]] foundation::Expected<std::uint8_t> read_u8() noexcept {
    if (remaining_bytes() < 1U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::CheckpointCorrupt});
    }
    return data_[cursor_++];
  }

  [[nodiscard]] foundation::Expected<bool> read_bool() noexcept {
    const auto raw = read_u8();
    if (!raw.has_value()) {
      return foundation::unexpected(raw.error());
    }
    if (raw.value() > 1U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::CheckpointCorrupt});
    }
    return raw.value() == 1U;
  }

  [[nodiscard]] foundation::Expected<std::uint16_t> read_u16() noexcept {
    if (remaining_bytes() < 2U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::CheckpointCorrupt});
    }
    const std::uint16_t val = foundation::read_little_endian_u16(data_.data() + cursor_);
    cursor_ += 2U;
    return val;
  }

  [[nodiscard]] foundation::Expected<std::uint32_t> read_u32() noexcept {
    if (remaining_bytes() < 4U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::CheckpointCorrupt});
    }
    const std::uint32_t val = foundation::read_little_endian_u32(data_.data() + cursor_);
    cursor_ += 4U;
    return val;
  }

  [[nodiscard]] foundation::Expected<std::int32_t> read_i32() noexcept {
    const auto u = read_u32();
    if (!u.has_value()) {
      return foundation::unexpected(u.error());
    }
    return static_cast<std::int32_t>(u.value());
  }

  [[nodiscard]] foundation::Expected<std::uint64_t> read_u64() noexcept {
    if (remaining_bytes() < 8U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::CheckpointCorrupt});
    }
    const std::uint64_t val = foundation::read_little_endian_u64(data_.data() + cursor_);
    cursor_ += 8U;
    return val;
  }

  [[nodiscard]] foundation::Expected<std::int64_t> read_i64() noexcept {
    const auto u = read_u64();
    if (!u.has_value()) {
      return foundation::unexpected(u.error());
    }
    return static_cast<std::int64_t>(u.value());
  }

  [[nodiscard]] foundation::Expected<std::span<const std::uint8_t>> read_bytes() noexcept {
    const auto len = read_u32();
    if (!len.has_value()) {
      return foundation::unexpected(len.error());
    }
    if (len.value() > remaining_bytes()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::CheckpointCorrupt});
    }
    const auto slice = data_.subspan(cursor_, len.value());
    cursor_ += len.value();
    return slice;
  }

  [[nodiscard]] foundation::Expected<std::string_view> read_string(
      bool verify_utf8 = true) noexcept {
    const auto bytes_res = read_bytes();
    if (!bytes_res.has_value()) {
      return foundation::unexpected(bytes_res.error());
    }
    const std::string_view sv{reinterpret_cast<const char*>(bytes_res.value().data()),
                              bytes_res.value().size()};
    if (verify_utf8) {
      std::size_t pos = 0U;
      while (pos < sv.size()) {
        const auto d = foundation::utf8::decode_one(sv.substr(pos));
        if (!d.valid || d.byte_length == 0U) {
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::CheckpointCorrupt});
        }
        pos += d.byte_length;
      }
    }
    return sv;
  }

 private:
  std::uint32_t tag_{0U};
  std::span<const std::uint8_t> data_{};
  std::size_t cursor_{0U};
};

// Integrity-verifying `.chk` snapshot reader checking header CRC32, app_id hash, schema revision
// bounds, whole-payload CRC32, and per-section CRC32 before exposing any restored bytes.
class CheckpointReader {
 public:
  constexpr CheckpointReader() noexcept = default;

  [[nodiscard]] static foundation::Expected<CheckpointReader> open_from_bytes(
      std::span<const std::uint8_t> raw_snapshot, std::string_view expected_app_id,
      std::uint16_t min_supported_schema = 1U,
      std::uint16_t max_supported_schema = 0xFFFFU) noexcept {
    if (raw_snapshot.size() < CheckpointConstants::kFileHeaderBytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::CheckpointCorrupt});
    }
    const std::uint32_t magic = foundation::read_little_endian_u32(raw_snapshot.data() + 0U);
    if (magic != CheckpointConstants::kFileMagic) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::CheckpointCorrupt});
    }

    const std::uint32_t expected_hdr_crc =
        foundation::read_little_endian_u32(raw_snapshot.data() + 28U);
    const std::uint32_t actual_hdr_crc = foundation::crc32_ieee(raw_snapshot.data(), 28U);
    if (actual_hdr_crc != expected_hdr_crc) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::CheckpointCorrupt});
    }

    const std::uint16_t container_ver =
        foundation::read_little_endian_u16(raw_snapshot.data() + 4U);
    const std::uint16_t app_schema =
        foundation::read_little_endian_u16(raw_snapshot.data() + 6U);
    if (container_ver != CheckpointConstants::kContainerVersion ||
        app_schema < min_supported_schema || app_schema > max_supported_schema) {
      return foundation::unexpected(
          foundation::Status{foundation::StatusCode::CheckpointVersionMismatch});
    }

    const std::uint64_t stored_hash = foundation::read_little_endian_u64(raw_snapshot.data() + 8U);
    if (stored_hash != foundation::hash_fnv1a_64(expected_app_id)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::CheckpointCorrupt});
    }

    const std::uint16_t sec_count = foundation::read_little_endian_u16(raw_snapshot.data() + 16U);
    const std::uint32_t payload_len =
        foundation::read_little_endian_u32(raw_snapshot.data() + 20U);
    const std::uint32_t expected_payload_crc =
        foundation::read_little_endian_u32(raw_snapshot.data() + 24U);

    if (sec_count > CheckpointConstants::kMaxSections ||
        (CheckpointConstants::kFileHeaderBytes + payload_len) > raw_snapshot.size()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::CheckpointCorrupt});
    }

    const std::span<const std::uint8_t> payload_span =
        raw_snapshot.subspan(CheckpointConstants::kFileHeaderBytes, payload_len);
    if (foundation::crc32_ieee(payload_span.data(), payload_span.size()) != expected_payload_crc) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::CheckpointCorrupt});
    }

    CheckpointReader reader{};
    reader.app_schema_version_ = app_schema;
    reader.section_count_ = sec_count;
    reader.payload_ = payload_span;

    std::size_t scan = 0U;
    for (std::uint16_t idx = 0U; idx < sec_count; ++idx) {
      if ((payload_span.size() - scan) < CheckpointConstants::kSectionHeaderBytes) {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::CheckpointCorrupt});
      }
      const std::uint32_t stag =
          foundation::read_little_endian_u32(payload_span.data() + scan + 0U);
      const std::uint32_t slen =
          foundation::read_little_endian_u32(payload_span.data() + scan + 4U);
      const std::uint32_t scrc =
          foundation::read_little_endian_u32(payload_span.data() + scan + 8U);
      scan += CheckpointConstants::kSectionHeaderBytes;
      if (stag == 0U || slen > (payload_span.size() - scan)) {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::CheckpointCorrupt});
      }
      if (foundation::crc32_ieee(payload_span.data() + scan, slen) != scrc) {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::CheckpointCorrupt});
      }
      reader.sections_[idx] = SectionEntry{stag, static_cast<std::uint32_t>(scan), slen};
      scan += slen;
    }
    if (scan != payload_span.size()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::CheckpointCorrupt});
    }
    return reader;
  }

  // Reads `<SystemState>/<app_id>.chk` into `scratch_arena` and opens a verified CheckpointReader.
  [[nodiscard]] static foundation::Expected<CheckpointReader> load_from_file(
      const storage::Path& checkpoint_path, std::span<std::uint8_t> scratch_arena,
      std::string_view expected_app_id, std::uint16_t min_supported_schema = 1U,
      std::uint16_t max_supported_schema = 0xFFFFU) noexcept {
    auto opened = storage::File::open(checkpoint_path, storage::OpenOptions::read_only());
    if (!opened.has_value()) {
      return foundation::unexpected(opened.error());
    }
    const auto attrs = opened.value().attributes();
    if (!attrs.has_value()) {
      return foundation::unexpected(attrs.error());
    }
    if (attrs.value().size_bytes > scratch_arena.size()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    const auto target_size = static_cast<std::size_t>(attrs.value().size_bytes);
    std::size_t offset = 0U;
    while (offset < target_size) {
      const auto chunk =
          opened.value().read(scratch_arena.subspan(offset, target_size - offset));
      if (!chunk.has_value()) {
        return foundation::unexpected(chunk.error());
      }
      if (chunk.value() == 0U) {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::CheckpointCorrupt});
      }
      offset += chunk.value();
    }
    return open_from_bytes(scratch_arena.subspan(0U, target_size), expected_app_id,
                           min_supported_schema, max_supported_schema);
  }

  [[nodiscard]] constexpr std::uint16_t app_schema_version() const noexcept {
    return app_schema_version_;
  }
  [[nodiscard]] constexpr std::uint16_t section_count() const noexcept { return section_count_; }

  [[nodiscard]] foundation::Optional<CheckpointSectionReader> find_section(
      std::uint32_t target_tag) const noexcept {
    for (std::uint16_t idx = 0U; idx < section_count_; ++idx) {
      if (sections_[idx].tag == target_tag) {
        return CheckpointSectionReader{
            sections_[idx].tag,
            payload_.subspan(sections_[idx].offset, sections_[idx].length),
        };
      }
    }
    return foundation::kNullOpt;
  }

  [[nodiscard]] foundation::Optional<CheckpointSectionReader> section_at(
      std::uint16_t section_index) const noexcept {
    if (section_index >= section_count_) {
      return foundation::kNullOpt;
    }
    return CheckpointSectionReader{
        sections_[section_index].tag,
        payload_.subspan(sections_[section_index].offset, sections_[section_index].length),
    };
  }

 private:
  struct SectionEntry {
    std::uint32_t tag{0U};
    std::uint32_t offset{0U};
    std::uint32_t length{0U};
  };

  std::uint16_t app_schema_version_{1U};
  std::uint16_t section_count_{0U};
  std::span<const std::uint8_t> payload_{};
  std::array<SectionEntry, CheckpointConstants::kMaxSections> sections_{};
};

static_assert(checkpoint_tags::kNavigationStack != checkpoint_tags::kDraftTextEditor);
static_assert(domain_allows_checkpoint_write(system::SecurityDomainId::default_user_domain()));
static_assert(domain_allows_checkpoint_write(
    system::SecurityDomainId{security::SessionDomainMapper::kDecoySessionDomainRaw}));
static_assert(!domain_allows_checkpoint_write(
    system::SecurityDomainId{security::SessionDomainMapper::kGuestReadOnlyDomainRaw}));
static_assert(!domain_allows_checkpoint_write(
    system::SecurityDomainId{security::SessionDomainMapper::kQuarantinedLockScreenDomainRaw}));

}  // namespace gbx::api::application
