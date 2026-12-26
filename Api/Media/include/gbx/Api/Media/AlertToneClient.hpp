/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMedia
 * File:   AlertToneClient.hpp
 *
 * Layer 2 audio streaming, codecs, playback, and alert-tone API header for alert tone client.
 * Primary types: ToneWaveform, AlertChimeKind, ToneStep, BeepPattern.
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
#include <type_traits>
#include <utility>

#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Media/AudioSampleFormat.hpp"
#include "gbx/Api/Power/CommunicationProfile.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::media {

// Canonical alias binding `Api/Media` chime & key-click attenuation directly to the system-wide
// `gbx::api::power::CommunicationProfile` (`Normal`, `Silent`, `Outdoor`, `Eco`, `Airplane`) with
// zero duplicate enum divergence.
using SoundProfileMode = power::CommunicationProfile;
static_assert(std::is_same_v<SoundProfileMode, power::CommunicationProfile>);

enum class ToneWaveform : std::uint8_t {
  PureSine = 0,
  SoftTriangle = 1,
  CommunicatorSquare = 2,
  BellHarmonic = 3,
};

enum class AlertChimeKind : std::uint8_t {
  QwertyKeyClick = 0,
  TrackballStepTick = 1,
  LoRaDirectMessage = 2,
  LoRaChannelBroadcast = 3,
  TelegramMessage = 4,
  MailIncoming = 5,
  CalendarReminder = 6,
  BatteryLowWarning = 7,
  UsbCableAttached = 8,
  ValidationErrorBeep = 9,
};

struct ToneStep {
  std::uint16_t frequency_hz{0U};  // 0 Hz = silent rest step
  std::uint16_t duration_ms{50U};
  std::uint16_t gain_permille{800U};
  ToneWaveform waveform{ToneWaveform::CommunicatorSquare};

  [[nodiscard]] static constexpr ToneStep note(
      std::uint16_t freq_hz, std::uint16_t len_ms, std::uint16_t gain = 800U,
      ToneWaveform wave = ToneWaveform::CommunicatorSquare) noexcept {
    return ToneStep{freq_hz, len_ms, gain, wave};
  }

  [[nodiscard]] static constexpr ToneStep rest(std::uint16_t len_ms) noexcept {
    return ToneStep{0U, len_ms, 0U, ToneWaveform::PureSine};
  }
};

// Zero-heap multi-note beep sequence with built-in ITU Morse code compiler for field radio alerts.
class BeepPattern {
 public:
  static constexpr std::size_t kMaxSteps = 48U;

  constexpr BeepPattern() noexcept = default;

  [[nodiscard]] constexpr bool empty() const noexcept { return count_ == 0U; }
  [[nodiscard]] constexpr std::size_t step_count() const noexcept { return count_; }

  [[nodiscard]] constexpr std::span<const ToneStep> steps() const noexcept {
    return std::span<const ToneStep>{steps_.data(), count_};
  }

  constexpr bool add_step(ToneStep step) noexcept {
    if (count_ >= kMaxSteps || step.duration_ms == 0U) {
      return false;
    }
    steps_[count_++] = step;
    return true;
  }

  [[nodiscard]] constexpr std::uint32_t total_duration_ms() const noexcept {
    std::uint32_t total = 0U;
    for (std::size_t idx = 0U; idx < count_; ++idx) {
      total += steps_[idx].duration_ms;
    }
    return total;
  }

  // Compiles an ASCII callsign / short cue (e.g. "SOS", "CQ", "K") into ITU-R M.1677 Morse steps.
  [[nodiscard]] static constexpr foundation::Expected<BeepPattern> from_morse_ascii(
      std::string_view text, std::uint16_t tone_hz = 880U, std::uint16_t dit_ms = 55U,
      std::uint16_t gain_permille = 850U) noexcept {
    if (text.empty() || tone_hz < 120U || tone_hz > 8000U || dit_ms < 15U || dit_ms > 500U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    BeepPattern out{};
    const auto dah_ms = static_cast<std::uint16_t>(dit_ms * 3U);
    const auto letter_gap_ms = static_cast<std::uint16_t>(dit_ms * 3U);
    const auto word_gap_ms = static_cast<std::uint16_t>(dit_ms * 7U);

    for (std::size_t char_idx = 0U; char_idx < text.size(); ++char_idx) {
      const char ch = text[char_idx];
      if (ch == ' ') {
        if (!out.empty() && !out.add_step(ToneStep::rest(word_gap_ms))) {
          return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
        }
        continue;
      }
      const std::string_view code = lookup_itu_morse(ch);
      if (code.empty()) {
        continue;
      }
      if (!out.empty() && out.steps_[out.count_ - 1U].frequency_hz != 0U) {
        if (!out.add_step(ToneStep::rest(letter_gap_ms))) {
          return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
        }
      }
      for (std::size_t sym_idx = 0U; sym_idx < code.size(); ++sym_idx) {
        if (sym_idx > 0U && !out.add_step(ToneStep::rest(dit_ms))) {
          return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
        }
        const std::uint16_t sym_len = (code[sym_idx] == '-') ? dah_ms : dit_ms;
        if (!out.add_step(
                ToneStep::note(tone_hz, sym_len, gain_permille, ToneWaveform::PureSine))) {
          return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
        }
      }
    }
    if (out.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    return out;
  }

 private:
  [[nodiscard]] static constexpr std::string_view lookup_itu_morse(char ch) noexcept {
    const char upper = (ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - ('a' - 'A')) : ch;
    switch (upper) {
      case 'A': return ".-";
      case 'B': return "-...";
      case 'C': return "-.-.";
      case 'D': return "-..";
      case 'E': return ".";
      case 'F': return "..-.";
      case 'G': return "--.";
      case 'H': return "....";
      case 'I': return "..";
      case 'J': return ".---";
      case 'K': return "-.-";
      case 'L': return ".-..";
      case 'M': return "--";
      case 'N': return "-.";
      case 'O': return "---";
      case 'P': return ".--.";
      case 'Q': return "--.-";
      case 'R': return ".-.";
      case 'S': return "...";
      case 'T': return "-";
      case 'U': return "..-";
      case 'V': return "...-";
      case 'W': return ".--";
      case 'X': return "-..-";
      case 'Y': return "-.--";
      case 'Z': return "--..";
      case '0': return "-----";
      case '1': return ".----";
      case '2': return "..---";
      case '3': return "...--";
      case '4': return "....-";
      case '5': return ".....";
      case '6': return "-....";
      case '7': return "--...";
      case '8': return "---..";
      case '9': return "----.";
      default: return "";
    }
  }

  std::array<ToneStep, kMaxSteps> steps_{};
  std::size_t count_{0U};
};

// Profile-aware communicator chime, Morse alert, and non-blocking QWERTY key-click synthesizer client
// consuming `gbx::api::power::CommunicationProfile` directly.
class AlertToneClient {
 public:
  static constexpr std::uint16_t kPulseCodeKeyClick = 0x0101U;
  static constexpr std::uint16_t kPulseCodeTrackballTick = 0x0102U;

  AlertToneClient() noexcept = default;
  explicit AlertToneClient(ipc::RpcClient rpc_connection) noexcept
      : rpc_(std::move(rpc_connection)) {}

  AlertToneClient(const AlertToneClient&) = delete;
  AlertToneClient& operator=(const AlertToneClient&) = delete;
  AlertToneClient(AlertToneClient&&) noexcept = default;
  AlertToneClient& operator=(AlertToneClient&&) noexcept = default;
  ~AlertToneClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<AlertToneClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Deterministic attenuation curve enforced for `power::CommunicationProfile`:
  //   - `Silent`   : 0 permille (strict mute for all chimes & key clicks)
  //   - `Outdoor`  : 135% boosted gain clamped to 1500 permille
  //   - `Eco`      : key clicks muted (0), notifications attenuated to 65%
  //   - `Airplane` : radio alerts muted (0), local UI/timer tones attenuated to 80%
  //   - `Normal`   : 100% requested gain
  [[nodiscard]] static constexpr std::uint16_t compute_profile_gain_permille(
      power::CommunicationProfile active_profile, std::uint16_t requested_gain_permille,
      bool is_haptic_or_key_click = false, bool is_radio_arrival_chime = false) noexcept {
    if (!power::profile_metadata(active_profile).allows_audible_alerts) {
      return 0U;
    }
    switch (active_profile) {
      case power::CommunicationProfile::Silent:
        return 0U;
      case power::CommunicationProfile::Outdoor: {
        const std::uint32_t boosted =
            (static_cast<std::uint32_t>(requested_gain_permille) * 135U) / 100U;
        return static_cast<std::uint16_t>(boosted > 1500U ? 1500U : boosted);
      }
      case power::CommunicationProfile::Eco:
        if (is_haptic_or_key_click) {
          return 0U;
        }
        return static_cast<std::uint16_t>(
            (static_cast<std::uint32_t>(requested_gain_permille) * 65U) / 100U);
      case power::CommunicationProfile::Airplane:
        if (is_radio_arrival_chime ||
            !power::profile_metadata(active_profile).allows_radio_transmission) {
          if (is_radio_arrival_chime) {
            return 0U;
          }
        }
        return static_cast<std::uint16_t>(
            (static_cast<std::uint32_t>(requested_gain_permille) * 80U) / 100U);
      case power::CommunicationProfile::Normal:
        return requested_gain_permille > 1500U ? 1500U : requested_gain_permille;
    }
    return 0U;
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  // Non-blocking zero-allocation priority pulse triggering a sub-3ms QWERTY key click (unless muted).
  [[nodiscard]] foundation::Status emit_key_click() const noexcept {
    if (!is_connected()) {
      return foundation::StatusCode::InvalidHandle;
    }
    return rpc_.send_user_pulse(kPulseCodeKeyClick);
  }

  [[nodiscard]] foundation::Status emit_trackball_tick() const noexcept {
    if (!is_connected()) {
      return foundation::StatusCode::InvalidHandle;
    }
    return rpc_.send_user_pulse(kPulseCodeTrackballTick);
  }

  [[nodiscard]] foundation::Status play_chime(
      AlertChimeKind chime,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status play_pattern(
      const BeepPattern& pattern,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status play_morse_cue(
      std::string_view ascii_cue, std::uint16_t tone_hz = 880U, std::uint16_t dit_ms = 55U,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    const auto compiled = BeepPattern::from_morse_ascii(ascii_cue, tone_hz, dit_ms);
    if (!compiled.has_value()) {
      return compiled.error();
    }
    return play_pattern(compiled.value(), deadline);
  }

  [[nodiscard]] foundation::Status stop_all_tones(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<power::CommunicationProfile> query_sound_profile(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status set_key_clicks_enabled(
      bool enabled,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

 private:
  ipc::RpcClient rpc_{};
};

static_assert(AlertToneClient::compute_profile_gain_permille(
                  power::CommunicationProfile::Silent, 900U) == 0U);
static_assert(AlertToneClient::compute_profile_gain_permille(
                  power::CommunicationProfile::Outdoor, 1000U) == 1350U);
static_assert(AlertToneClient::compute_profile_gain_permille(
                  power::CommunicationProfile::Airplane, 900U, false, true) == 0U);
static_assert(ToneStep::note(880U, 55U).frequency_hz == 880U);

}  // namespace gbx::api::media
