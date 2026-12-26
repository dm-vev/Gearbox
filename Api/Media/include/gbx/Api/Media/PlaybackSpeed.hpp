/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMedia
 * File:   PlaybackSpeed.hpp
 *
 * Layer 2 audio streaming, codecs, playback, and alert-tone API header for playback speed.
 * Primary types: PlaybackSpeedPreset, SilenceTrimMode, PlaybackSpeed.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstdint>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::media {

enum class PlaybackSpeedPreset : std::uint8_t {
  ThreeQuarter0_75x = 0,
  Normal1_00x = 1,
  QuarterFast1_25x = 2,
  HalfFast1_50x = 3,
  ThreeQuarterFast1_75x = 4,
  Double2_00x = 5,
};

enum class SilenceTrimMode : std::uint8_t {
  Disabled = 0,
  GentleSpeech = 1,
  CompactPodcast = 2,
  AggressiveLecture = 3,
};

// Pitch-preserving fixed-point WSOLA time-stretch speed & voice silence-trimming configuration
// for podcasts, audiobooks, and recorded voice notes.
class PlaybackSpeed {
 public:
  static constexpr std::uint16_t kMinRatePermille = 750U;
  static constexpr std::uint16_t kNormalRatePermille = 1000U;
  static constexpr std::uint16_t kMaxRatePermille = 2000U;
  static constexpr std::int16_t kDefaultSilenceGateDbfs = -42;

  constexpr PlaybackSpeed() noexcept = default;

  [[nodiscard]] static constexpr PlaybackSpeed from_preset(
      PlaybackSpeedPreset preset,
      SilenceTrimMode trim_mode = SilenceTrimMode::Disabled) noexcept {
    PlaybackSpeed out{};
    out.rate_permille_ = permille_for_preset(preset);
    out.pitch_preserving_ = true;
    out.silence_trim_ = trim_mode;
    return out;
  }

  [[nodiscard]] static constexpr foundation::Expected<PlaybackSpeed> from_permille(
      std::uint16_t rate_permille, bool preserve_pitch = true,
      SilenceTrimMode trim_mode = SilenceTrimMode::Disabled) noexcept {
    if (rate_permille < kMinRatePermille || rate_permille > kMaxRatePermille) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    PlaybackSpeed out{};
    out.rate_permille_ = rate_permille;
    out.pitch_preserving_ = preserve_pitch;
    out.silence_trim_ = trim_mode;
    return out;
  }

  [[nodiscard]] static constexpr PlaybackSpeed x0_75(
      SilenceTrimMode trim_mode = SilenceTrimMode::Disabled) noexcept {
    return from_preset(PlaybackSpeedPreset::ThreeQuarter0_75x, trim_mode);
  }

  [[nodiscard]] static constexpr PlaybackSpeed x1_00(
      SilenceTrimMode trim_mode = SilenceTrimMode::Disabled) noexcept {
    return from_preset(PlaybackSpeedPreset::Normal1_00x, trim_mode);
  }

  [[nodiscard]] static constexpr PlaybackSpeed x1_25(
      SilenceTrimMode trim_mode = SilenceTrimMode::Disabled) noexcept {
    return from_preset(PlaybackSpeedPreset::QuarterFast1_25x, trim_mode);
  }

  [[nodiscard]] static constexpr PlaybackSpeed x1_50(
      SilenceTrimMode trim_mode = SilenceTrimMode::Disabled) noexcept {
    return from_preset(PlaybackSpeedPreset::HalfFast1_50x, trim_mode);
  }

  [[nodiscard]] static constexpr PlaybackSpeed x1_75(
      SilenceTrimMode trim_mode = SilenceTrimMode::Disabled) noexcept {
    return from_preset(PlaybackSpeedPreset::ThreeQuarterFast1_75x, trim_mode);
  }

  [[nodiscard]] static constexpr PlaybackSpeed x2_00(
      SilenceTrimMode trim_mode = SilenceTrimMode::Disabled) noexcept {
    return from_preset(PlaybackSpeedPreset::Double2_00x, trim_mode);
  }

  constexpr PlaybackSpeed& set_silence_trim(
      SilenceTrimMode mode, std::int16_t gate_threshold_dbfs = kDefaultSilenceGateDbfs) noexcept {
    silence_trim_ = mode;
    if (gate_threshold_dbfs < -66) {
      silence_gate_dbfs_ = -66;
    } else if (gate_threshold_dbfs > -18) {
      silence_gate_dbfs_ = -18;
    } else {
      silence_gate_dbfs_ = gate_threshold_dbfs;
    }
    return *this;
  }

  constexpr PlaybackSpeed& set_pitch_preserving(bool enabled) noexcept {
    pitch_preserving_ = enabled;
    return *this;
  }

  [[nodiscard]] constexpr std::uint16_t rate_permille() const noexcept { return rate_permille_; }
  [[nodiscard]] constexpr bool is_normal_rate() const noexcept {
    return rate_permille_ == kNormalRatePermille;
  }
  [[nodiscard]] constexpr bool is_pitch_preserving() const noexcept { return pitch_preserving_; }
  [[nodiscard]] constexpr SilenceTrimMode silence_trim_mode() const noexcept {
    return silence_trim_;
  }
  [[nodiscard]] constexpr bool silence_trim_enabled() const noexcept {
    return silence_trim_ != SilenceTrimMode::Disabled;
  }
  [[nodiscard]] constexpr std::int16_t silence_gate_dbfs() const noexcept {
    return silence_gate_dbfs_;
  }

  // Cycles `1.0x -> 1.25x -> 1.5x -> 1.75x -> 2.0x -> 0.75x -> 1.0x` for single-key QWERTY control.
  [[nodiscard]] constexpr PlaybackSpeed cycle_next_preset() const noexcept {
    PlaybackSpeed next = *this;
    if (rate_permille_ < 1000U) {
      next.rate_permille_ = 1000U;
    } else if (rate_permille_ < 1250U) {
      next.rate_permille_ = 1250U;
    } else if (rate_permille_ < 1500U) {
      next.rate_permille_ = 1500U;
    } else if (rate_permille_ < 1750U) {
      next.rate_permille_ = 1750U;
    } else if (rate_permille_ < 2000U) {
      next.rate_permille_ = 2000U;
    } else {
      next.rate_permille_ = 750U;
    }
    return next;
  }

  [[nodiscard]] constexpr foundation::Duration effective_wall_duration(
      foundation::Duration track_media_duration) const noexcept {
    if (track_media_duration.nanoseconds() <= 0 || track_media_duration.is_infinite() ||
        rate_permille_ == 0U) {
      return track_media_duration;
    }
    const auto ns = static_cast<std::uint64_t>(track_media_duration.nanoseconds());
    const std::uint64_t scaled = (ns / rate_permille_) * 1000ULL +
                                 (((ns % rate_permille_) * 1000ULL) / rate_permille_);
    return foundation::Duration::from_nanoseconds(static_cast<std::int64_t>(scaled));
  }

  [[nodiscard]] constexpr foundation::Duration media_advance_for_wall_elapsed(
      foundation::Duration wall_elapsed) const noexcept {
    if (wall_elapsed.nanoseconds() <= 0 || wall_elapsed.is_infinite()) {
      return wall_elapsed;
    }
    const auto ns = static_cast<std::uint64_t>(wall_elapsed.nanoseconds());
    const std::uint64_t scaled =
        (ns / 1000ULL) * rate_permille_ + (((ns % 1000ULL) * rate_permille_) / 1000ULL);
    return foundation::Duration::from_nanoseconds(static_cast<std::int64_t>(scaled));
  }

  [[nodiscard]] constexpr std::string_view label() const noexcept {
    switch (rate_permille_) {
      case 750U:
        return "0.75x";
      case 1000U:
        return "1.0x";
      case 1250U:
        return "1.25x";
      case 1500U:
        return "1.5x";
      case 1750U:
        return "1.75x";
      case 2000U:
        return "2.0x";
      default:
        return "Custom";
    }
  }

  [[nodiscard]] constexpr auto operator<=>(const PlaybackSpeed&) const noexcept = default;

 private:
  [[nodiscard]] static constexpr std::uint16_t permille_for_preset(
      PlaybackSpeedPreset preset) noexcept {
    switch (preset) {
      case PlaybackSpeedPreset::ThreeQuarter0_75x:
        return 750U;
      case PlaybackSpeedPreset::Normal1_00x:
        return 1000U;
      case PlaybackSpeedPreset::QuarterFast1_25x:
        return 1250U;
      case PlaybackSpeedPreset::HalfFast1_50x:
        return 1500U;
      case PlaybackSpeedPreset::ThreeQuarterFast1_75x:
        return 1750U;
      case PlaybackSpeedPreset::Double2_00x:
        return 2000U;
    }
    return 1000U;
  }

  std::uint16_t rate_permille_{kNormalRatePermille};
  bool pitch_preserving_{true};
  SilenceTrimMode silence_trim_{SilenceTrimMode::Disabled};
  std::int16_t silence_gate_dbfs_{kDefaultSilenceGateDbfs};
};

static_assert(PlaybackSpeed::x2_00().effective_wall_duration(foundation::Duration::from_seconds(60)) ==
              foundation::Duration::from_seconds(30));
static_assert(PlaybackSpeed::x1_50().cycle_next_preset().rate_permille() == 1750U);

}  // namespace gbx::api::media
