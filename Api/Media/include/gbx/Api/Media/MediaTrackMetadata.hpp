/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMedia
 * File:   MediaTrackMetadata.hpp
 *
 * Layer 2 audio streaming, codecs, playback, and alert-tone API header for media track metadata.
 * Primary types: MediaTrackMetadata, MediaResumeBookmarkRecord, MediaBookmarkStore.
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

#include "gbx/Api/Media/AudioCodecKind.hpp"
#include "gbx/Api/Media/PlaybackSpeed.hpp"
#include "gbx/Api/Storage/AtomicFileCommitter.hpp"
#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Hash.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::media {

// UTF-8 (Latin + Cyrillic) ID3v2 / Vorbis comment tag summary paired with SD-persisted
// `resume_bookmark_ms` for podcasts, lectures, and multi-hour audiobooks.
struct MediaTrackMetadata {
  static constexpr std::size_t kMaxTitleBytes = 127U;
  static constexpr std::size_t kMaxArtistBytes = 95U;
  static constexpr std::size_t kMaxAlbumBytes = 95U;
  static constexpr std::size_t kMaxGenreBytes = 47U;

  storage::Path file_path{};
  AudioCodecKind codec{AudioCodecKind::Unknown};
  foundation::StaticString<kMaxTitleBytes> title{};
  foundation::StaticString<kMaxArtistBytes> artist{};
  foundation::StaticString<kMaxAlbumBytes> album{};
  foundation::StaticString<kMaxGenreBytes> genre{};
  std::uint32_t track_number{0U};
  std::uint16_t release_year{0U};
  std::uint64_t duration_ms{0ULL};
  std::uint32_t bitrate_kbps{0U};
  std::uint32_t sample_rate_hz{0U};
  std::uint8_t channel_count{0U};
  std::uint64_t resume_bookmark_ms{0ULL};
  PlaybackSpeed preferred_speed{PlaybackSpeed::x1_00()};
  system::UtcTimestamp bookmark_updated_utc{};
  bool finished_listening{false};

  [[nodiscard]] std::string_view display_title() const noexcept {
    if (!title.empty()) {
      return title.view();
    }
    return file_path.stem();
  }

  [[nodiscard]] constexpr std::uint16_t progress_permille() const noexcept {
    if (duration_ms == 0ULL) {
      return 0U;
    }
    if (resume_bookmark_ms >= duration_ms) {
      return 1000U;
    }
    return static_cast<std::uint16_t>((resume_bookmark_ms * 1000ULL) / duration_ms);
  }

  [[nodiscard]] constexpr std::uint64_t remaining_ms() const noexcept {
    return (duration_ms > resume_bookmark_ms) ? (duration_ms - resume_bookmark_ms) : 0ULL;
  }

  [[nodiscard]] constexpr bool has_resumable_position() const noexcept {
    return !finished_listening && resume_bookmark_ms >= 3'000ULL &&
           (duration_ms == 0ULL || (resume_bookmark_ms + 5'000ULL) < duration_ms);
  }
};

// Crash-safe 48-byte wire record persisted under `/sd/media/.bookmarks/<track_hash>.bmk`.
// Preserves full 64-bit timestamps AND all `PlaybackSpeed` parameters (`rate_permille`,
// `pitch_preserving`, `silence_trim_mode`, `silence_gate_dbfs`) across save/load cycles.
struct MediaResumeBookmarkRecord {
  static constexpr std::uint32_t kWireMagic = 0x4B4D4247U;  // "GBMK" little-endian
  static constexpr std::uint16_t kLegacyWireVersionV1 = 1U;
  static constexpr std::uint16_t kWireVersion = 2U;
  static constexpr std::size_t kLegacyV1SerializedBytes = 40U;
  static constexpr std::size_t kSerializedBytes = 48U;

  static constexpr std::uint8_t kFlagFinishedListening = (1U << 0);
  static constexpr std::uint8_t kFlagPitchPreserving = (1U << 1);

  std::uint64_t path_hash64{0ULL};
  std::uint64_t resume_bookmark_ms{0ULL};
  std::uint64_t duration_ms{0ULL};
  std::int64_t updated_unix_seconds{0LL};
  std::uint16_t preferred_speed_permille{1000U};
  bool pitch_preserving{true};
  SilenceTrimMode silence_trim_mode{SilenceTrimMode::Disabled};
  std::int16_t silence_gate_dbfs{PlaybackSpeed::kDefaultSilenceGateDbfs};
  bool finished_listening{false};

  [[nodiscard]] static constexpr MediaResumeBookmarkRecord from_playback_speed(
      std::uint64_t track_path_hash64, std::uint64_t position_ms, std::uint64_t total_duration_ms,
      PlaybackSpeed speed, bool is_finished, std::int64_t unix_sec = 0LL) noexcept {
    MediaResumeBookmarkRecord rec{};
    rec.path_hash64 = track_path_hash64;
    rec.resume_bookmark_ms = position_ms;
    rec.duration_ms = total_duration_ms;
    rec.updated_unix_seconds = unix_sec;
    rec.preferred_speed_permille = speed.rate_permille();
    rec.pitch_preserving = speed.is_pitch_preserving();
    rec.silence_trim_mode = speed.silence_trim_mode();
    rec.silence_gate_dbfs = speed.silence_gate_dbfs();
    rec.finished_listening = is_finished;
    return rec;
  }

  [[nodiscard]] constexpr foundation::Expected<PlaybackSpeed> to_playback_speed() const noexcept {
    auto built =
        PlaybackSpeed::from_permille(preferred_speed_permille, pitch_preserving, silence_trim_mode);
    if (!built.has_value()) {
      return built;
    }
    built.value().set_silence_trim(silence_trim_mode, silence_gate_dbfs);
    return built;
  }

  void encode(std::span<std::uint8_t, kSerializedBytes> out_bytes) const noexcept {
    foundation::write_little_endian_u32(out_bytes.data() + 0U, kWireMagic);
    foundation::write_little_endian_u16(out_bytes.data() + 4U, kWireVersion);
    foundation::write_little_endian_u16(out_bytes.data() + 6U, preferred_speed_permille);
    const auto flags = static_cast<std::uint8_t>(
        (finished_listening ? kFlagFinishedListening : 0U) |
        (pitch_preserving ? kFlagPitchPreserving : 0U));
    out_bytes[8] = flags;
    out_bytes[9] = static_cast<std::uint8_t>(silence_trim_mode);
    foundation::write_little_endian_u16(out_bytes.data() + 10U,
                                        static_cast<std::uint16_t>(silence_gate_dbfs));
    foundation::write_little_endian_u64(out_bytes.data() + 12U, path_hash64);
    foundation::write_little_endian_u64(out_bytes.data() + 20U, resume_bookmark_ms);
    foundation::write_little_endian_u64(out_bytes.data() + 28U, duration_ms);
    foundation::write_little_endian_u64(out_bytes.data() + 36U,
                                        static_cast<std::uint64_t>(updated_unix_seconds));
    const std::uint32_t final_crc = foundation::crc32_ieee(out_bytes.data(), 44U);
    foundation::write_little_endian_u32(out_bytes.data() + 44U, final_crc);
  }

  [[nodiscard]] static foundation::Expected<MediaResumeBookmarkRecord> decode(
      std::span<const std::uint8_t> raw_bytes) noexcept {
    if (raw_bytes.size() < kLegacyV1SerializedBytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    if (foundation::read_little_endian_u32(raw_bytes.data()) != kWireMagic) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::uint16_t wire_ver = foundation::read_little_endian_u16(raw_bytes.data() + 4U);
    if (wire_ver == kWireVersion) {
      if (raw_bytes.size() < kSerializedBytes) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
      }
      const std::uint32_t expected_crc = foundation::read_little_endian_u32(raw_bytes.data() + 44U);
      const std::uint32_t computed_crc = foundation::crc32_ieee(raw_bytes.data(), 44U);
      if (expected_crc != computed_crc) {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::IntegrityCheckFailed});
      }
      const std::uint8_t raw_trim = raw_bytes[9];
      if (raw_trim > static_cast<std::uint8_t>(SilenceTrimMode::AggressiveLecture)) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
      }
      MediaResumeBookmarkRecord rec{};
      rec.preferred_speed_permille = foundation::read_little_endian_u16(raw_bytes.data() + 6U);
      const std::uint8_t flags = raw_bytes[8];
      rec.finished_listening = (flags & kFlagFinishedListening) != 0U;
      rec.pitch_preserving = (flags & kFlagPitchPreserving) != 0U;
      rec.silence_trim_mode = static_cast<SilenceTrimMode>(raw_trim);
      rec.silence_gate_dbfs =
          static_cast<std::int16_t>(foundation::read_little_endian_u16(raw_bytes.data() + 10U));
      rec.path_hash64 = foundation::read_little_endian_u64(raw_bytes.data() + 12U);
      rec.resume_bookmark_ms = foundation::read_little_endian_u64(raw_bytes.data() + 20U);
      rec.duration_ms = foundation::read_little_endian_u64(raw_bytes.data() + 28U);
      rec.updated_unix_seconds =
          static_cast<std::int64_t>(foundation::read_little_endian_u64(raw_bytes.data() + 36U));
      return rec;
    }

    if (wire_ver == kLegacyWireVersionV1) {
      const std::uint32_t expected_crc = foundation::read_little_endian_u32(raw_bytes.data() + 36U);
      const std::uint32_t computed_crc = foundation::crc32_ieee(raw_bytes.data(), 36U);
      if (expected_crc != computed_crc) {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::IntegrityCheckFailed});
      }
      MediaResumeBookmarkRecord rec{};
      const std::uint16_t packed_speed_flags =
          static_cast<std::uint16_t>(raw_bytes[6]) |
          static_cast<std::uint16_t>(static_cast<std::uint16_t>(raw_bytes[7]) << 8U);
      rec.preferred_speed_permille = static_cast<std::uint16_t>(packed_speed_flags & 0x7FFFU);
      rec.finished_listening = (packed_speed_flags & 0x8000U) != 0U;
      rec.path_hash64 = foundation::read_little_endian_u64(raw_bytes.data() + 8U);
      rec.resume_bookmark_ms = foundation::read_little_endian_u64(raw_bytes.data() + 16U);
      rec.duration_ms = foundation::read_little_endian_u64(raw_bytes.data() + 24U);
      rec.updated_unix_seconds =
          static_cast<std::int64_t>(foundation::read_little_endian_u32(raw_bytes.data() + 32U));
      return rec;
    }

    return foundation::unexpected(
        foundation::Status{foundation::StatusCode::SchemaVersionMismatch});
  }
};

// Atomic microSD sidecar persistence for podcast and audiobook resume positions.
class MediaBookmarkStore {
 public:
  static constexpr std::string_view kDefaultBookmarkDirectory = "/sd/media/.bookmarks";

  MediaBookmarkStore() = delete;

  [[nodiscard]] static foundation::Expected<storage::Path> bookmark_path_for_track(
      const storage::Path& track_path,
      std::string_view bookmark_dir = kDefaultBookmarkDirectory) noexcept {
    if (track_path.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const auto base = storage::Path::parse_normalized(bookmark_dir);
    if (!base.has_value()) {
      return foundation::unexpected(base.error());
    }
    foundation::StaticString<31> filename{};
    (void)filename.append_hex(track_path.hash64(), 16U);
    (void)filename.append(".bmk");
    return base.value().join_single_component(filename.view());
  }

  [[nodiscard]] static foundation::Status save_bookmark(
      const storage::Path& track_path, std::uint64_t resume_bookmark_ms,
      std::uint64_t duration_ms = 0ULL,
      PlaybackSpeed speed = PlaybackSpeed::x1_00(),
      bool finished_listening = false,
      std::string_view bookmark_dir = kDefaultBookmarkDirectory) noexcept {
    const auto base_dir = storage::Path::parse_normalized(bookmark_dir);
    if (!base_dir.has_value()) {
      return base_dir.error();
    }
    const foundation::Status mkdir_st =
        storage::Directory::create_directories_recursive(base_dir.value());
    if (!mkdir_st.is_ok()) {
      return mkdir_st;
    }
    const auto bmk_path = bookmark_path_for_track(track_path, bookmark_dir);
    if (!bmk_path.has_value()) {
      return bmk_path.error();
    }

    std::int64_t now_sec = 0LL;
    if (const auto now = system::SystemClock::now_utc(); now.has_value()) {
      now_sec = now.value().unix_seconds;
    }
    const MediaResumeBookmarkRecord rec = MediaResumeBookmarkRecord::from_playback_speed(
        track_path.hash64(), resume_bookmark_ms, duration_ms, speed, finished_listening, now_sec);

    std::array<std::uint8_t, MediaResumeBookmarkRecord::kSerializedBytes> buf{};
    rec.encode(std::span<std::uint8_t, MediaResumeBookmarkRecord::kSerializedBytes>{buf});
    return storage::AtomicFileCommitter::replace_all_bytes(bmk_path.value(), buf);
  }

  [[nodiscard]] static foundation::Expected<MediaResumeBookmarkRecord> load_bookmark(
      const storage::Path& track_path,
      std::string_view bookmark_dir = kDefaultBookmarkDirectory) noexcept {
    const auto bmk_path = bookmark_path_for_track(track_path, bookmark_dir);
    if (!bmk_path.has_value()) {
      return foundation::unexpected(bmk_path.error());
    }
    const auto file = storage::File::open(bmk_path.value(), storage::OpenOptions::read_only());
    if (!file.has_value()) {
      return foundation::unexpected(file.error());
    }
    std::array<std::uint8_t, MediaResumeBookmarkRecord::kSerializedBytes> buf{};
    const auto n = file.value().read(buf);
    if (!n.has_value()) {
      return foundation::unexpected(n.error());
    }
    const auto decoded =
        MediaResumeBookmarkRecord::decode(std::span<const std::uint8_t>{buf.data(), n.value()});
    if (!decoded.has_value()) {
      return decoded;
    }
    if (decoded.value().path_hash64 != track_path.hash64()) {
      return foundation::unexpected(
          foundation::Status{foundation::StatusCode::IntegrityCheckFailed});
    }
    return decoded;
  }
};

static_assert([]() constexpr {
  PlaybackSpeed spd = PlaybackSpeed::x1_50(SilenceTrimMode::CompactPodcast);
  spd.set_silence_trim(SilenceTrimMode::CompactPodcast, -36).set_pitch_preserving(false);
  const auto rec = MediaResumeBookmarkRecord::from_playback_speed(
      0x1234ULL, 45'000ULL, 120'000ULL, spd, false, 1'900'000'000LL);
  return rec.preferred_speed_permille == 1500U && !rec.pitch_preserving &&
         rec.silence_trim_mode == SilenceTrimMode::CompactPodcast &&
         rec.silence_gate_dbfs == -36 && rec.updated_unix_seconds == 1'900'000'000LL;
}());

}  // namespace gbx::api::media
