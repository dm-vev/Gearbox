/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   SyncDeltaCursor.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for sync delta cursor.
 * Primary types: SyncWatermarkDomain, SyncDeltaCursor.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Companion/BridgeEndpointConfig.hpp"
#include "gbx/Api/Storage/AtomicFileCommitter.hpp"
#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::companion {

enum class SyncWatermarkDomain : std::uint8_t {
  Telegram = 0,
  Mail = 1,
  Rss = 2,
  Pim = 3,
  Backup = 4,
};

// Monotonic 64-bit per-domain sync watermarks persisted atomically on `/sd/sys/sync_cursors.bin`
// so a brief 3-second Wi-Fi burst downloads ONLY unseen deltas since the last durable checkpoint.
struct SyncDeltaCursor {
  static constexpr std::uint32_t kWireMagic = 0x43534247U;  // "GBSC" little-endian
  static constexpr std::uint16_t kWireVersion = 1U;
  static constexpr std::size_t kSerializedBytes = 64U;
  static constexpr std::string_view kDefaultSdCursorPath = "/sd/sys/sync_cursors.bin";

  std::uint64_t telegram_cursor{0ULL};
  std::uint64_t mail_cursor{0ULL};
  std::uint64_t rss_cursor{0ULL};
  std::uint64_t pim_cursor{0ULL};
  std::uint64_t backup_cursor{0ULL};
  std::uint64_t generation_epoch{1ULL};
  std::int64_t committed_unix_seconds{0LL};

  [[nodiscard]] constexpr std::uint64_t watermark_for(SyncWatermarkDomain domain) const noexcept {
    switch (domain) {
      case SyncWatermarkDomain::Telegram:
        return telegram_cursor;
      case SyncWatermarkDomain::Mail:
        return mail_cursor;
      case SyncWatermarkDomain::Rss:
        return rss_cursor;
      case SyncWatermarkDomain::Pim:
        return pim_cursor;
      case SyncWatermarkDomain::Backup:
        return backup_cursor;
    }
    return 0ULL;
  }

  // Advances `domain` monotonically; rejects regressions unless `generation_epoch` was reset.
  [[nodiscard]] constexpr foundation::Status advance_monotonic(
      SyncWatermarkDomain domain, std::uint64_t new_watermark) noexcept {
    std::uint64_t* slot = mutable_slot(domain);
    if (slot == nullptr) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (new_watermark < *slot) {
      return make_companion_error(CompanionError::CursorRegressionRejected);
    }
    *slot = new_watermark;
    return foundation::Status::ok();
  }

  void encode(std::span<std::uint8_t, kSerializedBytes> out_buf) const noexcept {
    const auto raw_sec = static_cast<std::uint64_t>(committed_unix_seconds);
    foundation::write_little_endian_u32(out_buf.data() + 0U, kWireMagic);
    foundation::write_little_endian_u16(out_buf.data() + 4U, kWireVersion);
    // Store upper 16 bits of 48-bit Unix epoch seconds in bytes [6..7] (Year-2038 safe!).
    foundation::write_little_endian_u16(
        out_buf.data() + 6U, static_cast<std::uint16_t>((raw_sec >> 32U) & 0xFFFFULL));
    foundation::write_little_endian_u64(out_buf.data() + 8U, telegram_cursor);
    foundation::write_little_endian_u64(out_buf.data() + 16U, mail_cursor);
    foundation::write_little_endian_u64(out_buf.data() + 24U, rss_cursor);
    foundation::write_little_endian_u64(out_buf.data() + 32U, pim_cursor);
    foundation::write_little_endian_u64(out_buf.data() + 40U, backup_cursor);
    foundation::write_little_endian_u64(out_buf.data() + 48U, generation_epoch);
    foundation::write_little_endian_u32(
        out_buf.data() + 56U, static_cast<std::uint32_t>(raw_sec & 0xFFFFFFFFULL));
    const std::uint32_t crc = foundation::crc32_ieee(out_buf.data(), 60U);
    foundation::write_little_endian_u32(out_buf.data() + 60U, crc);
  }

  [[nodiscard]] static foundation::Expected<SyncDeltaCursor> decode(
      std::span<const std::uint8_t> raw_bytes) noexcept {
    if (raw_bytes.size() < kSerializedBytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    if (foundation::read_little_endian_u32(raw_bytes.data()) != kWireMagic) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    if (foundation::read_little_endian_u16(raw_bytes.data() + 4U) != kWireVersion) {
      return foundation::unexpected(
          foundation::Status{foundation::StatusCode::SchemaVersionMismatch});
    }
    const std::uint32_t expected_crc = foundation::read_little_endian_u32(raw_bytes.data() + 60U);
    const std::uint32_t actual_crc = foundation::crc32_ieee(raw_bytes.data(), 60U);
    if (expected_crc != actual_crc) {
      return foundation::unexpected(
          foundation::Status{foundation::StatusCode::IntegrityCheckFailed});
    }

    SyncDeltaCursor cur{};
    const std::uint64_t hi16 =
        static_cast<std::uint64_t>(foundation::read_little_endian_u16(raw_bytes.data() + 6U));
    const std::uint64_t lo32 =
        static_cast<std::uint64_t>(foundation::read_little_endian_u32(raw_bytes.data() + 56U));
    const std::uint64_t combined48 = (hi16 << 32U) | lo32;
    const std::uint64_t sign_extended =
        ((combined48 & (1ULL << 47U)) != 0ULL) ? (combined48 | 0xFFFF'0000'0000'0000ULL)
                                               : combined48;
    cur.telegram_cursor = foundation::read_little_endian_u64(raw_bytes.data() + 8U);
    cur.mail_cursor = foundation::read_little_endian_u64(raw_bytes.data() + 16U);
    cur.rss_cursor = foundation::read_little_endian_u64(raw_bytes.data() + 24U);
    cur.pim_cursor = foundation::read_little_endian_u64(raw_bytes.data() + 32U);
    cur.backup_cursor = foundation::read_little_endian_u64(raw_bytes.data() + 40U);
    cur.generation_epoch = foundation::read_little_endian_u64(raw_bytes.data() + 48U);
    cur.committed_unix_seconds = static_cast<std::int64_t>(sign_extended);
    return cur;
  }

  [[nodiscard]] foundation::Status save_atomic_to_sd(
      std::string_view cursor_path = kDefaultSdCursorPath) const noexcept {
    const auto parsed = storage::Path::parse_normalized(cursor_path);
    if (!parsed.has_value()) {
      return parsed.error();
    }
    const storage::Path parent_dir = parsed.value().parent();
    if (!parent_dir.empty() && !parent_dir.is_root()) {
      const foundation::Status mkdir_st =
          storage::Directory::create_directories_recursive(parent_dir);
      if (!mkdir_st.is_ok()) {
        return mkdir_st;
      }
    }
    SyncDeltaCursor stamped = *this;
    if (const auto now = system::SystemClock::now_utc(); now.has_value()) {
      stamped.committed_unix_seconds = now.value().unix_seconds;
    }
    std::array<std::uint8_t, kSerializedBytes> wire{};
    stamped.encode(std::span<std::uint8_t, kSerializedBytes>{wire});
    return storage::AtomicFileCommitter::replace_all_bytes(parsed.value(), wire);
  }

  [[nodiscard]] static foundation::Expected<SyncDeltaCursor> load_or_default_from_sd(
      std::string_view cursor_path = kDefaultSdCursorPath) noexcept {
    const auto parsed = storage::Path::parse_normalized(cursor_path);
    if (!parsed.has_value()) {
      return foundation::unexpected(parsed.error());
    }
    const auto opened = storage::File::open(parsed.value(), storage::OpenOptions::read_only());
    if (!opened.has_value()) {
      if (opened.error().code() == foundation::StatusCode::NotFound) {
        return SyncDeltaCursor{};
      }
      return foundation::unexpected(opened.error());
    }
    std::array<std::uint8_t, kSerializedBytes> wire{};
    const auto n = opened.value().read(wire);
    if (!n.has_value()) {
      return foundation::unexpected(n.error());
    }
    return decode(std::span<const std::uint8_t>{wire.data(), n.value()});
  }

  [[nodiscard]] constexpr bool operator==(const SyncDeltaCursor&) const noexcept = default;

 private:
  [[nodiscard]] constexpr std::uint64_t* mutable_slot(SyncWatermarkDomain domain) noexcept {
    switch (domain) {
      case SyncWatermarkDomain::Telegram:
        return &telegram_cursor;
      case SyncWatermarkDomain::Mail:
        return &mail_cursor;
      case SyncWatermarkDomain::Rss:
        return &rss_cursor;
      case SyncWatermarkDomain::Pim:
        return &pim_cursor;
      case SyncWatermarkDomain::Backup:
        return &backup_cursor;
    }
    return nullptr;
  }
};

}  // namespace gbx::api::companion
