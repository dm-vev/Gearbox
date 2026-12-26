/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiPower
 * File:   CommunicationProfile.hpp
 *
 * Layer 2 battery, charger, communication profile, and wake-lock API header for communication profile.
 * Primary types: CommunicationProfile, CommunicationProfileMetadata, ProfileTransitionReason, ProfileTransitionEvent.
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
#include <string_view>

#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::power {

// The 5 signature Nokia Communicator system operating profiles governing radio duty cycles,
// ST7789 IPS backlight brightness, keypad LED behavior, audible cues, and CPU frequency ceilings.
enum class CommunicationProfile : std::uint8_t {
  Normal = 0U,    // Обычный
  Silent = 1U,    // Тихий
  Outdoor = 2U,   // Улица
  Eco = 3U,       // Эко
  Airplane = 4U,  // В самолёте
};

inline constexpr std::size_t kCommunicationProfileCount = 5U;

[[nodiscard]] constexpr bool is_valid_communication_profile(std::uint8_t raw_value) noexcept {
  return raw_value < static_cast<std::uint8_t>(kCommunicationProfileCount);
}

[[nodiscard]] constexpr std::array<CommunicationProfile, kCommunicationProfileCount>
all_communication_profiles() noexcept {
  return {
      CommunicationProfile::Normal,
      CommunicationProfile::Silent,
      CommunicationProfile::Outdoor,
      CommunicationProfile::Eco,
      CommunicationProfile::Airplane,
  };
}

[[nodiscard]] constexpr CommunicationProfile next_profile_cyclic(
    CommunicationProfile current_profile) noexcept {
  const auto raw = static_cast<std::uint8_t>(current_profile);
  const auto next_raw =
      static_cast<std::uint8_t>((raw + 1U) % static_cast<std::uint8_t>(kCommunicationProfileCount));
  return static_cast<CommunicationProfile>(next_raw);
}

// Static localized and capability metadata for each signature communicator profile.
struct CommunicationProfileMetadata {
  CommunicationProfile id{CommunicationProfile::Normal};
  std::string_view slug{"normal"};
  std::string_view title_english{"Normal"};
  std::string_view title_russian{"Обычный"};
  std::string_view status_bar_short_english{"Normal"};
  std::string_view status_bar_short_russian{"Обычный"};
  char quick_select_digit{'1'};
  bool allows_radio_transmission{true};
  bool allows_audible_alerts{true};
  bool prefers_sunlight_theme{false};
  bool disables_background_wifi_autosync{false};

  [[nodiscard]] constexpr std::string_view localized_title(bool prefer_russian) const noexcept {
    return prefer_russian ? title_russian : title_english;
  }

  [[nodiscard]] constexpr std::string_view localized_short_label(
      bool prefer_russian) const noexcept {
    return prefer_russian ? status_bar_short_russian : status_bar_short_english;
  }
};

[[nodiscard]] constexpr CommunicationProfileMetadata profile_metadata(
    CommunicationProfile target_profile) noexcept {
  switch (target_profile) {
    case CommunicationProfile::Normal:
      return CommunicationProfileMetadata{
          CommunicationProfile::Normal,
          "normal",
          "Normal",
          "Обычный",
          "Normal",
          "Обычный",
          '1',
          true,
          true,
          false,
          false,
      };
    case CommunicationProfile::Silent:
      return CommunicationProfileMetadata{
          CommunicationProfile::Silent,
          "silent",
          "Silent",
          "Тихий",
          "Silent",
          "Тихий",
          '2',
          true,
          false,
          false,
          false,
      };
    case CommunicationProfile::Outdoor:
      return CommunicationProfileMetadata{
          CommunicationProfile::Outdoor,
          "outdoor",
          "Outdoor",
          "Улица",
          "Outdoor",
          "Улица",
          '3',
          true,
          true,
          true,
          false,
      };
    case CommunicationProfile::Eco:
      return CommunicationProfileMetadata{
          CommunicationProfile::Eco,
          "eco",
          "Eco",
          "Эко",
          "Eco",
          "Эко",
          '4',
          true,
          true,
          false,
          true,
      };
    case CommunicationProfile::Airplane:
      return CommunicationProfileMetadata{
          CommunicationProfile::Airplane,
          "airplane",
          "Airplane",
          "В самолёте",
          "Flight",
          "Полёт",
          '5',
          false,
          true,
          false,
          true,
      };
  }
  return CommunicationProfileMetadata{};
}

namespace detail {

[[nodiscard]] constexpr char ascii_to_lower(char ch) noexcept {
  return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

[[nodiscard]] constexpr bool ascii_equals_ignore_case(std::string_view lhs,
                                                      std::string_view rhs) noexcept {
  if (lhs.size() != rhs.size()) {
    return false;
  }
  for (std::size_t idx = 0U; idx < lhs.size(); ++idx) {
    if (ascii_to_lower(lhs[idx]) != ascii_to_lower(rhs[idx])) {
      return false;
    }
  }
  return true;
}

}  // namespace detail

// Parses a profile slug, English display title, Russian UTF-8 title, or digit `'1'..'5'`.
[[nodiscard]] constexpr foundation::Optional<CommunicationProfile> parse_communication_profile(
    std::string_view token) noexcept {
  if (token.empty()) {
    return foundation::kNullOpt;
  }
  if (token.size() == 1U && token[0] >= '1' && token[0] <= '5') {
    return static_cast<CommunicationProfile>(static_cast<std::uint8_t>(token[0] - '1'));
  }
  for (CommunicationProfile candidate : all_communication_profiles()) {
    const CommunicationProfileMetadata meta = profile_metadata(candidate);
    if (detail::ascii_equals_ignore_case(token, meta.slug) ||
        detail::ascii_equals_ignore_case(token, meta.title_english) ||
        detail::ascii_equals_ignore_case(token, meta.status_bar_short_english) ||
        token == meta.title_russian || token == meta.status_bar_short_russian) {
      return candidate;
    }
  }
  return foundation::kNullOpt;
}

// Attribution cause recorded whenever the active system CommunicationProfile transitions.
enum class ProfileTransitionReason : std::uint8_t {
  BootRestored = 0U,
  UserSelected = 1U,
  TimedOverrideActivated = 2U,
  TimedOverrideExpired = 3U,
  CriticalBatteryEcoFallback = 4U,
  DeskDockOverride = 5U,
  AdministrativePolicy = 6U,
};

// System-wide `<50ms` broadcast payload emitted on every CommunicationProfile switch.
struct ProfileTransitionEvent {
  CommunicationProfile previous_profile{CommunicationProfile::Normal};
  CommunicationProfile active_profile{CommunicationProfile::Normal};
  ProfileTransitionReason reason{ProfileTransitionReason::UserSelected};
  std::uint64_t transition_sequence{0ULL};
  foundation::MonotonicTime changed_at{};

  [[nodiscard]] constexpr bool radios_disabled_by_transition() const noexcept {
    return active_profile == CommunicationProfile::Airplane &&
           previous_profile != CommunicationProfile::Airplane;
  }

  [[nodiscard]] constexpr bool operator==(const ProfileTransitionEvent&) const noexcept = default;
};

static_assert(profile_metadata(CommunicationProfile::Airplane).allows_radio_transmission == false);
static_assert(profile_metadata(CommunicationProfile::Silent).allows_audible_alerts == false);
static_assert(profile_metadata(CommunicationProfile::Outdoor).prefers_sunlight_theme == true);
static_assert(profile_metadata(CommunicationProfile::Outdoor).title_russian == "Улица");
static_assert(profile_metadata(CommunicationProfile::Airplane).status_bar_short_russian == "Полёт");

}  // namespace gbx::api::power
