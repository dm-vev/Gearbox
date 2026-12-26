/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMedia
 * File:   AudioSampleFormat.hpp
 *
 * Layer 2 audio streaming, codecs, playback, and alert-tone API header for audio sample format.
 * Primary types: MediaError, SampleEncoding, AudioSampleFormat.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>

#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::media {

// Dedicated UserDefined error domain for `Api/Media` (`0x1070U`), globally distinct from
// `Api/MeshRadio` (`0x1040U`), `Api/Navigation` (`0x1050U`), `Api/Companion` (`0x1060U`), and
// `Api/HardwareIo` (`0x1080U`).
inline constexpr std::uint16_t kMediaErrorDomainId = 0x1070U;

static_assert(kMediaErrorDomainId >=
              static_cast<std::uint16_t>(foundation::ErrorDomain::UserDefinedBase));

enum class MediaError : std::uint16_t {
  UnsupportedSampleFormat = 1,
  UnsupportedCodec = 2,
  CorruptContainerHeader = 3,
  FrameAlignmentViolation = 4,
  AudioStreamUnderrun = 5,
  AudioStreamOverrun = 6,
  PlaylistFull = 7,
  PlaylistEmpty = 8,
  MutedBySoundProfile = 9,
  RecorderAlreadyActive = 10,
};

[[nodiscard]] constexpr foundation::Status make_media_error(MediaError code) noexcept {
  return foundation::Status{
      foundation::make_custom_status_code(kMediaErrorDomainId, static_cast<std::uint16_t>(code))};
}

enum class SampleEncoding : std::uint8_t {
  Unsigned8 = 0,
  Signed16LittleEndian = 1,
  Signed24In32 = 2,
};

[[nodiscard]] constexpr std::uint32_t bytes_per_sample_for(SampleEncoding encoding) noexcept {
  switch (encoding) {
    case SampleEncoding::Unsigned8:
      return 1U;
    case SampleEncoding::Signed16LittleEndian:
      return 2U;
    case SampleEncoding::Signed24In32:
      return 4U;
  }
  return 0U;
}

[[nodiscard]] constexpr std::string_view sample_encoding_name(SampleEncoding encoding) noexcept {
  switch (encoding) {
    case SampleEncoding::Unsigned8:
      return "U8";
    case SampleEncoding::Signed16LittleEndian:
      return "S16_LE";
    case SampleEncoding::Signed24In32:
      return "S24_32LE";
  }
  return "Unknown";
}

// Deterministic linear PCM stream format describing I2S speaker output, ES7210 microphone capture,
// software codec decode targets, and 60 FPS retro emulator APU synthesis buffers.
struct AudioSampleFormat {
  static constexpr std::uint32_t kMinSampleRateHz = 4'000U;
  static constexpr std::uint32_t kMaxSampleRateHz = 96'000U;
  static constexpr std::uint8_t kMinChannels = 1U;
  static constexpr std::uint8_t kMaxChannels = 2U;

  SampleEncoding encoding{SampleEncoding::Signed16LittleEndian};
  std::uint32_t sample_rate_hz{44'100U};
  std::uint8_t channel_count{2U};

  [[nodiscard]] static constexpr AudioSampleFormat cd_stereo_s16() noexcept {
    return AudioSampleFormat{SampleEncoding::Signed16LittleEndian, 44'100U, 2U};
  }

  [[nodiscard]] static constexpr AudioSampleFormat studio_stereo_s16() noexcept {
    return AudioSampleFormat{SampleEncoding::Signed16LittleEndian, 48'000U, 2U};
  }

  [[nodiscard]] static constexpr AudioSampleFormat voice_mono_16khz() noexcept {
    return AudioSampleFormat{SampleEncoding::Signed16LittleEndian, 16'000U, 1U};
  }

  [[nodiscard]] static constexpr AudioSampleFormat telephony_mono_8khz() noexcept {
    return AudioSampleFormat{SampleEncoding::Signed16LittleEndian, 8'000U, 1U};
  }

  [[nodiscard]] static constexpr AudioSampleFormat retro_emulator_stereo(
      std::uint32_t apu_rate_hz = 32'768U) noexcept {
    return AudioSampleFormat{SampleEncoding::Signed16LittleEndian, apu_rate_hz, 2U};
  }

  [[nodiscard]] constexpr bool is_valid() const noexcept {
    const std::uint32_t bps = bytes_per_sample_for(encoding);
    return bps != 0U && sample_rate_hz >= kMinSampleRateHz && sample_rate_hz <= kMaxSampleRateHz &&
           channel_count >= kMinChannels && channel_count <= kMaxChannels;
  }

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    return is_valid() ? foundation::Status::ok()
                      : make_media_error(MediaError::UnsupportedSampleFormat);
  }

  [[nodiscard]] constexpr std::uint32_t bytes_per_sample() const noexcept {
    return bytes_per_sample_for(encoding);
  }

  [[nodiscard]] constexpr std::uint32_t bytes_per_frame() const noexcept {
    return bytes_per_sample() * static_cast<std::uint32_t>(channel_count);
  }

  [[nodiscard]] constexpr std::uint64_t bytes_per_second() const noexcept {
    return static_cast<std::uint64_t>(bytes_per_frame()) *
           static_cast<std::uint64_t>(sample_rate_hz);
  }

  [[nodiscard]] constexpr bool is_frame_aligned(std::size_t byte_length) const noexcept {
    const std::uint32_t frame_bytes = bytes_per_frame();
    return frame_bytes != 0U && (byte_length % frame_bytes) == 0U;
  }

  [[nodiscard]] constexpr std::size_t frames_for_bytes(std::size_t byte_length) const noexcept {
    const std::uint32_t frame_bytes = bytes_per_frame();
    return frame_bytes != 0U ? (byte_length / frame_bytes) : 0U;
  }

  [[nodiscard]] constexpr foundation::Duration duration_for_frames(
      std::uint64_t frame_count) const noexcept {
    if (!is_valid() || frame_count == 0ULL) {
      return foundation::Duration::zero();
    }
    const std::uint64_t whole_seconds = frame_count / sample_rate_hz;
    const std::uint64_t remainder_frames = frame_count % sample_rate_hz;
    constexpr std::uint64_t kNsPerSec = 1'000'000'000ULL;
    constexpr std::uint64_t kMaxSafeSeconds =
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) / kNsPerSec;
    if (whole_seconds >= kMaxSafeSeconds) {
      return foundation::Duration::infinite();
    }
    const std::uint64_t total_ns =
        (whole_seconds * kNsPerSec) + ((remainder_frames * kNsPerSec) / sample_rate_hz);
    return foundation::Duration::from_nanoseconds(static_cast<std::int64_t>(total_ns));
  }

  [[nodiscard]] constexpr foundation::Duration duration_for_bytes(
      std::uint64_t byte_count) const noexcept {
    const std::uint32_t frame_bytes = bytes_per_frame();
    if (frame_bytes == 0U) {
      return foundation::Duration::zero();
    }
    return duration_for_frames(byte_count / frame_bytes);
  }

  [[nodiscard]] constexpr std::uint64_t frames_for_duration(
      foundation::Duration target_duration) const noexcept {
    if (!is_valid() || target_duration.nanoseconds() <= 0 || target_duration.is_infinite()) {
      return 0ULL;
    }
    constexpr std::uint64_t kNsPerSec = 1'000'000'000ULL;
    const auto ns = static_cast<std::uint64_t>(target_duration.nanoseconds());
    const std::uint64_t whole_sec = ns / kNsPerSec;
    const std::uint64_t rem_ns = ns % kNsPerSec;
    return (whole_sec * sample_rate_hz) +
           ((rem_ns * sample_rate_hz + (kNsPerSec - 1ULL)) / kNsPerSec);
  }

  [[nodiscard]] constexpr std::uint64_t bytes_for_duration(
      foundation::Duration target_duration) const noexcept {
    return frames_for_duration(target_duration) * static_cast<std::uint64_t>(bytes_per_frame());
  }

  [[nodiscard]] constexpr std::uint8_t silence_fill_byte() const noexcept {
    return (encoding == SampleEncoding::Unsigned8) ? 0x80U : 0x00U;
  }

  [[nodiscard]] constexpr auto operator<=>(const AudioSampleFormat&) const noexcept = default;
};

static_assert(AudioSampleFormat::cd_stereo_s16().bytes_per_frame() == 4U);
static_assert(AudioSampleFormat::voice_mono_16khz().bytes_per_frame() == 2U);
static_assert(AudioSampleFormat::voice_mono_16khz().duration_for_bytes(32'000ULL) ==
              foundation::Duration::from_seconds(1));

}  // namespace gbx::api::media
