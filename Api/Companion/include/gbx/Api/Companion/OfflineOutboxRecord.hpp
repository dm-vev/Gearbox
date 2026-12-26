/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   OfflineOutboxRecord.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for offline outbox record.
 * Primary types: OutboxDomain, OutboxState, OfflineOutboxRecord.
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
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Api/Companion/BridgeEndpointConfig.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Uuid.hpp"

namespace gbx::api::companion {

// 128-bit idempotency key guaranteeing at-most-once execution on `gearbox-bridge` across Wi-Fi retries.
using OutboxItemId = foundation::Uuid128;

enum class OutboxDomain : std::uint8_t {
  Telegram = 0,
  Mail = 1,
  AiPrompt = 2,
};

enum class OutboxState : std::uint8_t {
  PendingOnSd = 0,
  Syncing = 1,
  Delivered = 2,
  PermanentError = 3,
};

// Persistent idempotent outbound action record stored under `/sd/sys/outbox/<uuid>.obx`
// so Telegram replies, outgoing emails, and offline AI prompts survive reboots and retry cleanly
// in strict monotonic FIFO sequence order without truncating 64-bit timestamps or diagnostic notes.
struct OfflineOutboxRecord {
  static constexpr std::uint32_t kWireMagic = 0x58424F47U;  // "GOBX" little-endian
  static constexpr std::uint16_t kLegacyWireVersionV1 = 1U;
  static constexpr std::uint16_t kWireVersion = 2U;
  static constexpr std::size_t kLegacyHeaderWireBytesV1 = 64U;
  static constexpr std::size_t kHeaderWireBytes = 192U;
  static constexpr std::size_t kMaxSummaryBytes = 95U;

  OutboxItemId item_id{};
  OutboxDomain domain{OutboxDomain::Telegram};
  OutboxState state{OutboxState::PendingOnSd};
  std::uint16_t retry_count{0U};
  std::uint16_t max_retries{8U};
  std::uint64_t enqueue_sequence{0ULL};
  system::UtcTimestamp created_utc{};
  system::UtcTimestamp last_attempt_utc{};
  std::int64_t target_entity_id{0LL};
  storage::Path payload_sd_path{};
  foundation::StaticString<kMaxSummaryBytes> diagnostic_note{};

  [[nodiscard]] constexpr bool is_terminal() const noexcept {
    return state == OutboxState::Delivered || state == OutboxState::PermanentError;
  }

  [[nodiscard]] constexpr bool is_permanent_error() const noexcept {
    return state == OutboxState::PermanentError;
  }

  [[nodiscard]] constexpr bool can_attempt_sync() const noexcept {
    return !item_id.is_nil() &&
           (state == OutboxState::PendingOnSd || state == OutboxState::Syncing) &&
           retry_count < max_retries;
  }

  // Deterministic FIFO ordering comparator across reboots and FAT32 directory-slot permutations:
  //   1. Monotonic `enqueue_sequence` when present on both records
  //   2. Full 64-bit + nanosecond `created_utc` timestamp
  //   3. `enqueue_sequence` (legacy 0 before assigned sequence on identical timestamp)
  //   4. 128-bit `item_id` tie-breaker
  [[nodiscard]] constexpr std::strong_ordering fifo_order_compare(
      const OfflineOutboxRecord& other) const noexcept {
    if (enqueue_sequence != 0ULL && other.enqueue_sequence != 0ULL &&
        enqueue_sequence != other.enqueue_sequence) {
      return enqueue_sequence <=> other.enqueue_sequence;
    }
    if (const auto ts_cmp = (created_utc <=> other.created_utc); ts_cmp != 0) {
      return ts_cmp;
    }
    if (enqueue_sequence != other.enqueue_sequence) {
      return enqueue_sequence <=> other.enqueue_sequence;
    }
    if (const auto hi_cmp = (item_id.high <=> other.item_id.high); hi_cmp != 0) {
      return hi_cmp;
    }
    return item_id.low <=> other.item_id.low;
  }

  [[nodiscard]] foundation::StaticString<39> filename_stem_hex() const noexcept {
    foundation::StaticString<39> out{};
    (void)out.append_hex(item_id.high, 16U);
    (void)out.append_hex(item_id.low, 16U);
    return out;
  }

  // Wire format v2 (192 bytes, IEEE CRC32 protected):
  //   [0..3]    u32  magic "GOBX"
  //   [4..5]    u16  version (2)
  //   [6]       u8   domain
  //   [7]       u8   state
  //   [8..15]   u64  item_id.high
  //   [16..23]  u64  item_id.low
  //   [24..25]  u16  retry_count
  //   [26..27]  u16  max_retries
  //   [28..31]  u32  created_utc.nanoseconds
  //   [32..39]  i64  created_utc.unix_seconds (full 64-bit)
  //   [40..47]  i64  last_attempt_utc.unix_seconds (full 64-bit)
  //   [48..51]  u32  last_attempt_utc.nanoseconds
  //   [52..55]  u32  reserved flags (0)
  //   [56..63]  u64  enqueue_sequence (monotonic FIFO sequence)
  //   [64..71]  i64  target_entity_id
  //   [72..79]  u64  payload_sd_path.hash64()
  //   [80..81]  u16  diagnostic_note.size() (0..95)
  //   [82..177] u8[96] diagnostic_note UTF-8 bytes (zero-padded)
  //   [178..187] u8[10] reserved (0)
  //   [188..191] u32  crc32_ieee([0..187])
  void encode_fixed_header(std::span<std::uint8_t, kHeaderWireBytes> out_hdr) const noexcept {
    std::memset(out_hdr.data(), 0, kHeaderWireBytes);
    foundation::write_little_endian_u32(out_hdr.data() + 0U, kWireMagic);
    foundation::write_little_endian_u16(out_hdr.data() + 4U, kWireVersion);
    out_hdr[6] = static_cast<std::uint8_t>(domain);
    out_hdr[7] = static_cast<std::uint8_t>(state);
    foundation::write_little_endian_u64(out_hdr.data() + 8U, item_id.high);
    foundation::write_little_endian_u64(out_hdr.data() + 16U, item_id.low);
    foundation::write_little_endian_u16(out_hdr.data() + 24U, retry_count);
    foundation::write_little_endian_u16(out_hdr.data() + 26U, max_retries);
    foundation::write_little_endian_u32(out_hdr.data() + 28U, created_utc.nanoseconds);
    foundation::write_little_endian_u64(
        out_hdr.data() + 32U, static_cast<std::uint64_t>(created_utc.unix_seconds));
    foundation::write_little_endian_u64(
        out_hdr.data() + 40U, static_cast<std::uint64_t>(last_attempt_utc.unix_seconds));
    foundation::write_little_endian_u32(out_hdr.data() + 48U, last_attempt_utc.nanoseconds);
    foundation::write_little_endian_u32(out_hdr.data() + 52U, 0U);
    foundation::write_little_endian_u64(out_hdr.data() + 56U, enqueue_sequence);
    foundation::write_little_endian_u64(
        out_hdr.data() + 64U, static_cast<std::uint64_t>(target_entity_id));
    foundation::write_little_endian_u64(out_hdr.data() + 72U, payload_sd_path.hash64());

    const std::string_view note_sv = diagnostic_note.view();
    const std::size_t bounded_note_len =
        (note_sv.size() <= kMaxSummaryBytes) ? note_sv.size() : kMaxSummaryBytes;
    foundation::write_little_endian_u16(
        out_hdr.data() + 80U, static_cast<std::uint16_t>(bounded_note_len));
    if (bounded_note_len > 0U) {
      std::memcpy(out_hdr.data() + 82U, note_sv.data(), bounded_note_len);
    }

    const std::uint32_t crc = foundation::crc32_ieee(out_hdr.data(), 188U);
    foundation::write_little_endian_u32(out_hdr.data() + 188U, crc);
  }

  [[nodiscard]] static foundation::Expected<OfflineOutboxRecord> decode_fixed_header(
      std::span<const std::uint8_t> raw_hdr) noexcept {
    if (raw_hdr.size() < kLegacyHeaderWireBytesV1) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    if (foundation::read_little_endian_u32(raw_hdr.data()) != kWireMagic) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::uint16_t version = foundation::read_little_endian_u16(raw_hdr.data() + 4U);
    if (version == kWireVersion) {
      if (raw_hdr.size() < kHeaderWireBytes) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
      }
      const std::uint32_t expected_crc =
          foundation::read_little_endian_u32(raw_hdr.data() + 188U);
      if (foundation::crc32_ieee(raw_hdr.data(), 188U) != expected_crc) {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::IntegrityCheckFailed});
      }
      const std::uint16_t note_len = foundation::read_little_endian_u16(raw_hdr.data() + 80U);
      if (note_len > kMaxSummaryBytes) {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::MalformedPayload});
      }

      OfflineOutboxRecord rec{};
      rec.domain = static_cast<OutboxDomain>(raw_hdr[6]);
      rec.state = static_cast<OutboxState>(raw_hdr[7]);
      rec.item_id.high = foundation::read_little_endian_u64(raw_hdr.data() + 8U);
      rec.item_id.low = foundation::read_little_endian_u64(raw_hdr.data() + 16U);
      rec.retry_count = foundation::read_little_endian_u16(raw_hdr.data() + 24U);
      rec.max_retries = foundation::read_little_endian_u16(raw_hdr.data() + 26U);
      const std::uint32_t created_ns = foundation::read_little_endian_u32(raw_hdr.data() + 28U);
      const auto created_sec =
          static_cast<std::int64_t>(foundation::read_little_endian_u64(raw_hdr.data() + 32U));
      rec.created_utc = system::UtcTimestamp::from_components_normalized(
          created_sec, static_cast<std::int64_t>(created_ns));

      const auto attempt_sec =
          static_cast<std::int64_t>(foundation::read_little_endian_u64(raw_hdr.data() + 40U));
      const std::uint32_t attempt_ns = foundation::read_little_endian_u32(raw_hdr.data() + 48U);
      rec.last_attempt_utc = system::UtcTimestamp::from_components_normalized(
          attempt_sec, static_cast<std::int64_t>(attempt_ns));

      rec.enqueue_sequence = foundation::read_little_endian_u64(raw_hdr.data() + 56U);
      rec.target_entity_id =
          static_cast<std::int64_t>(foundation::read_little_endian_u64(raw_hdr.data() + 64U));
      if (note_len > 0U) {
        const std::string_view note_sv{reinterpret_cast<const char*>(raw_hdr.data() + 82U),
                                       note_len};
        (void)rec.diagnostic_note.assign(note_sv);
      }
      return rec;
    }

    if (version == kLegacyWireVersionV1) {
      const std::uint32_t expected_crc =
          foundation::read_little_endian_u32(raw_hdr.data() + 60U);
      if (foundation::crc32_ieee(raw_hdr.data(), 60U) != expected_crc) {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::IntegrityCheckFailed});
      }
      OfflineOutboxRecord rec{};
      rec.domain = static_cast<OutboxDomain>(raw_hdr[6]);
      rec.state = static_cast<OutboxState>(raw_hdr[7]);
      rec.item_id.high = foundation::read_little_endian_u64(raw_hdr.data() + 8U);
      rec.item_id.low = foundation::read_little_endian_u64(raw_hdr.data() + 16U);
      rec.retry_count = foundation::read_little_endian_u16(raw_hdr.data() + 24U);
      rec.max_retries = foundation::read_little_endian_u16(raw_hdr.data() + 26U);
      rec.created_utc = system::UtcTimestamp::from_unix_seconds(
          static_cast<std::int64_t>(foundation::read_little_endian_u32(raw_hdr.data() + 28U)));
      rec.last_attempt_utc = system::UtcTimestamp::from_unix_seconds(
          static_cast<std::int64_t>(foundation::read_little_endian_u32(raw_hdr.data() + 32U)));
      rec.target_entity_id =
          static_cast<std::int64_t>(foundation::read_little_endian_u64(raw_hdr.data() + 36U));
      return rec;
    }

    return foundation::unexpected(
        foundation::Status{foundation::StatusCode::SchemaVersionMismatch});
  }
};

static_assert(OfflineOutboxRecord::kHeaderWireBytes == 192U);
static_assert([]() constexpr {
  OfflineOutboxRecord a{};
  a.enqueue_sequence = 10ULL;
  OfflineOutboxRecord b{};
  b.enqueue_sequence = 11ULL;
  return a.fifo_order_compare(b) < 0;
}());

}  // namespace gbx::api::companion
