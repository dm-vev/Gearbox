/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiPower
 * File:   ProfileRuleSet.hpp
 *
 * Layer 2 battery, charger, communication profile, and wake-lock API header for profile rule set.
 * Primary types: LoraReceivePolicy, ProfileRuleSet, ProfileRuleSetBuilder.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstdint>

#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Power/CommunicationProfile.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::power {

// Background LoRa SX1262 receiver duty-cycle mode governed by the active CommunicationProfile.
enum class LoraReceivePolicy : std::uint8_t {
  Continuous = 0U,  // SX1262 stays in continuous RX + DIO1 EXT wakeup across Light Sleep
  DutyCycled = 1U,  // Hardware CAD / periodic RX window saving idle radio current in Eco mode
  PoweredOff = 2U,  // SX1262 placed in deep sleep / RF silence (mandatory in Airplane mode)
};

// Complete tunable power, display, audio, radio, and CPU policy for a CommunicationProfile.
struct ProfileRuleSet {
  static constexpr std::uint16_t kMaxPermille = 1000U;
  static constexpr std::uint16_t kPreserveCurrentBrightnessPermille = 0xFFFFU;
  static constexpr std::uint16_t kDefaultFallbackBrightnessPermille = 650U;
  static constexpr std::uint16_t kMinDisplayIdleTimeoutSec = 5U;
  static constexpr std::uint16_t kMaxDisplayIdleTimeoutSec = 3600U;
  static constexpr std::uint16_t kMaxWifiSyncIntervalMin = 1440U;

  // Display & physical QWERTY keypad illumination (`[0, 1000]` permille, or
  // `kPreserveCurrentBrightnessPermille` when `preserve_current_brightness == true`).
  std::uint16_t display_brightness_permille{650U};
  bool preserve_current_brightness{false};
  std::uint16_t display_dim_timeout_sec{20U};
  std::uint16_t display_idle_timeout_sec{45U};
  std::uint16_t keyboard_backlight_permille{350U};
  std::uint16_t keyboard_backlight_timeout_sec{12U};

  // Audible communicator cues (`[0, 1000]` permille).
  std::uint16_t alert_volume_permille{700U};
  bool key_click_enabled{true};

  // Radio & navigation policy.
  LoraReceivePolicy lora_receive_policy{LoraReceivePolicy::Continuous};
  std::uint16_t lora_duty_listen_ms{250U};
  std::uint16_t lora_duty_sleep_ms{1750U};
  std::uint16_t wifi_background_sync_interval_min{15U};  // 0 = automatic background sync disabled
  bool wifi_on_demand_allowed{true};
  bool ble_allowed{false};
  bool gnss_allowed{true};

  // Xtensa LX7 dual-core dynamic frequency ceiling (`80`, `160`, or `240` MHz).
  std::uint16_t cpu_max_mhz{240U};
  bool prefer_sunlight_theme{false};

  [[nodiscard]] static constexpr bool is_supported_cpu_mhz(std::uint16_t mhz) noexcept {
    return mhz == 80U || mhz == 160U || mhz == 240U;
  }

  [[nodiscard]] constexpr bool preserves_current_brightness() const noexcept {
    return preserve_current_brightness ||
           (display_brightness_permille == kPreserveCurrentBrightnessPermille);
  }

  // Resolves effective panel backlight in `[0, 1000]` permille across profile switches.
  // Honors `DESIGN_SYSTEM.md` §6 ("В самолёте: Сохранить выбор яркости") when
  // `preserves_current_brightness()` is active.
  [[nodiscard]] constexpr std::uint16_t resolve_effective_brightness_permille(
      std::uint16_t current_panel_brightness_permille,
      std::uint16_t cold_boot_fallback_permille = kDefaultFallbackBrightnessPermille)
      const noexcept {
    const std::uint16_t safe_fallback =
        (cold_boot_fallback_permille <= kMaxPermille) ? cold_boot_fallback_permille
                                                      : kDefaultFallbackBrightnessPermille;
    if (preserves_current_brightness()) {
      if (current_panel_brightness_permille <= kMaxPermille) {
        return current_panel_brightness_permille;
      }
      return (display_brightness_permille <= kMaxPermille) ? display_brightness_permille
                                                           : safe_fallback;
    }
    return (display_brightness_permille <= kMaxPermille) ? display_brightness_permille
                                                         : safe_fallback;
  }

  // Canonical factory preset for each of the 5 signature Nokia Communicator profiles.
  [[nodiscard]] static constexpr ProfileRuleSet factory_default_for(
      CommunicationProfile target_profile) noexcept {
    ProfileRuleSet preset{};
    switch (target_profile) {
      case CommunicationProfile::Normal:
        preset.display_brightness_permille = 650U;
        preset.preserve_current_brightness = false;
        preset.display_dim_timeout_sec = 20U;
        preset.display_idle_timeout_sec = 45U;
        preset.keyboard_backlight_permille = 350U;
        preset.keyboard_backlight_timeout_sec = 12U;
        preset.alert_volume_permille = 700U;
        preset.key_click_enabled = true;
        preset.lora_receive_policy = LoraReceivePolicy::Continuous;
        preset.wifi_background_sync_interval_min = 15U;
        preset.wifi_on_demand_allowed = true;
        preset.ble_allowed = false;
        preset.gnss_allowed = true;
        preset.cpu_max_mhz = 240U;
        preset.prefer_sunlight_theme = false;
        return preset;

      case CommunicationProfile::Silent:
        preset.display_brightness_permille = 500U;
        preset.preserve_current_brightness = false;
        preset.display_dim_timeout_sec = 15U;
        preset.display_idle_timeout_sec = 35U;
        preset.keyboard_backlight_permille = 250U;
        preset.keyboard_backlight_timeout_sec = 10U;
        preset.alert_volume_permille = 0U;
        preset.key_click_enabled = false;
        preset.lora_receive_policy = LoraReceivePolicy::Continuous;
        preset.wifi_background_sync_interval_min = 15U;
        preset.wifi_on_demand_allowed = true;
        preset.ble_allowed = false;
        preset.gnss_allowed = true;
        preset.cpu_max_mhz = 240U;
        preset.prefer_sunlight_theme = false;
        return preset;

      case CommunicationProfile::Outdoor:
        preset.display_brightness_permille = 1000U;
        preset.preserve_current_brightness = false;
        preset.display_dim_timeout_sec = 30U;
        preset.display_idle_timeout_sec = 60U;
        preset.keyboard_backlight_permille = 0U;  // Direct daylight needs zero keypad LED waste
        preset.keyboard_backlight_timeout_sec = 0U;
        preset.alert_volume_permille = 1000U;
        preset.key_click_enabled = true;
        preset.lora_receive_policy = LoraReceivePolicy::Continuous;
        preset.wifi_background_sync_interval_min = 15U;
        preset.wifi_on_demand_allowed = true;
        preset.ble_allowed = false;
        preset.gnss_allowed = true;
        preset.cpu_max_mhz = 240U;
        preset.prefer_sunlight_theme = true;
        return preset;

      case CommunicationProfile::Eco:
        preset.display_brightness_permille = 350U;
        preset.preserve_current_brightness = false;
        preset.display_dim_timeout_sec = 10U;
        preset.display_idle_timeout_sec = 20U;
        preset.keyboard_backlight_permille = 0U;
        preset.keyboard_backlight_timeout_sec = 0U;
        preset.alert_volume_permille = 400U;
        preset.key_click_enabled = false;
        preset.lora_receive_policy = LoraReceivePolicy::DutyCycled;
        preset.lora_duty_listen_ms = 200U;
        preset.lora_duty_sleep_ms = 1800U;
        preset.wifi_background_sync_interval_min = 0U;  // Background Wi-Fi bursts disabled
        preset.wifi_on_demand_allowed = true;
        preset.ble_allowed = false;
        preset.gnss_allowed = true;
        preset.cpu_max_mhz = 160U;
        preset.prefer_sunlight_theme = false;
        return preset;

      case CommunicationProfile::Airplane:
        // DESIGN_SYSTEM.md §6: "В самолёте | Сохранить выбор яркости | Отключить радио..."
        preset.display_brightness_permille = kPreserveCurrentBrightnessPermille;
        preset.preserve_current_brightness = true;
        preset.display_dim_timeout_sec = 20U;
        preset.display_idle_timeout_sec = 45U;
        preset.keyboard_backlight_permille = 300U;
        preset.keyboard_backlight_timeout_sec = 12U;
        preset.alert_volume_permille = 600U;
        preset.key_click_enabled = true;
        preset.lora_receive_policy = LoraReceivePolicy::PoweredOff;
        preset.wifi_background_sync_interval_min = 0U;
        preset.wifi_on_demand_allowed = false;
        preset.ble_allowed = false;
        preset.gnss_allowed = false;
        preset.cpu_max_mhz = 160U;
        preset.prefer_sunlight_theme = false;
        return preset;
    }
    return preset;
  }

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    const bool brightness_in_range = (display_brightness_permille <= kMaxPermille);
    const bool brightness_sentinel_valid =
        preserve_current_brightness &&
        (display_brightness_permille == kPreserveCurrentBrightnessPermille);
    if ((!brightness_in_range && !brightness_sentinel_valid) ||
        keyboard_backlight_permille > kMaxPermille ||
        alert_volume_permille > kMaxPermille) {
      return foundation::StatusCode::OutOfRange;
    }
    if (display_idle_timeout_sec != 0U &&
        (display_idle_timeout_sec < kMinDisplayIdleTimeoutSec ||
         display_idle_timeout_sec > kMaxDisplayIdleTimeoutSec)) {
      return foundation::StatusCode::OutOfRange;
    }
    if (display_idle_timeout_sec != 0U && display_dim_timeout_sec > display_idle_timeout_sec) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (static_cast<std::uint8_t>(lora_receive_policy) >
        static_cast<std::uint8_t>(LoraReceivePolicy::PoweredOff)) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (lora_receive_policy == LoraReceivePolicy::DutyCycled &&
        (lora_duty_listen_ms == 0U || lora_duty_sleep_ms == 0U)) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (wifi_background_sync_interval_min > kMaxWifiSyncIntervalMin) {
      return foundation::StatusCode::OutOfRange;
    }
    if (wifi_background_sync_interval_min > 0U && !wifi_on_demand_allowed) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (!is_supported_cpu_mhz(cpu_max_mhz)) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }

  // Enforces profile-specific RF safety invariants (e.g. Airplane mode cannot enable any RF rail).
  [[nodiscard]] constexpr foundation::Status validate_for_profile(
      CommunicationProfile target_profile) const noexcept {
    const foundation::Status base_status = validate();
    if (!base_status.is_ok()) {
      return base_status;
    }
    if (target_profile == CommunicationProfile::Airplane) {
      if (lora_receive_policy != LoraReceivePolicy::PoweredOff ||
          wifi_background_sync_interval_min != 0U ||
          wifi_on_demand_allowed || ble_allowed || gnss_allowed) {
        return foundation::StatusCode::CapabilityScopeViolation;
      }
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_u16(display_brightness_permille);
    (void)writer.write_bool(preserve_current_brightness);
    (void)writer.write_u16(display_dim_timeout_sec);
    (void)writer.write_u16(display_idle_timeout_sec);
    (void)writer.write_u16(keyboard_backlight_permille);
    (void)writer.write_u16(keyboard_backlight_timeout_sec);
    (void)writer.write_u16(alert_volume_permille);
    (void)writer.write_bool(key_click_enabled);
    (void)writer.write_u8(static_cast<std::uint8_t>(lora_receive_policy));
    (void)writer.write_u16(lora_duty_listen_ms);
    (void)writer.write_u16(lora_duty_sleep_ms);
    (void)writer.write_u16(wifi_background_sync_interval_min);
    (void)writer.write_bool(wifi_on_demand_allowed);
    (void)writer.write_bool(ble_allowed);
    (void)writer.write_bool(gnss_allowed);
    (void)writer.write_u16(cpu_max_mhz);
    return writer.write_bool(prefer_sunlight_theme);
  }

  [[nodiscard]] static foundation::Expected<ProfileRuleSet> decode(
      ipc::MessageReader& reader) noexcept {
    ProfileRuleSet out{};
    const auto disp_b = reader.read_u16();
    const auto pres_b = reader.read_bool();
    const auto dim_s = reader.read_u16();
    const auto idle_s = reader.read_u16();
    const auto kbd_b = reader.read_u16();
    const auto kbd_t = reader.read_u16();
    const auto vol_b = reader.read_u16();
    const auto click_b = reader.read_bool();
    const auto lora_pol = reader.read_u8();
    const auto lora_on = reader.read_u16();
    const auto lora_off = reader.read_u16();
    const auto wifi_min = reader.read_u16();
    const auto wifi_ok = reader.read_bool();
    const auto ble_ok = reader.read_bool();
    const auto gnss_ok = reader.read_bool();
    const auto cpu_mhz = reader.read_u16();
    const auto sun_theme = reader.read_bool();

    if (!disp_b.has_value() || !pres_b.has_value() || !dim_s.has_value() || !idle_s.has_value() ||
        !kbd_b.has_value() || !kbd_t.has_value() || !vol_b.has_value() || !click_b.has_value() ||
        !lora_pol.has_value() || !lora_on.has_value() || !lora_off.has_value() ||
        !wifi_min.has_value() || !wifi_ok.has_value() || !ble_ok.has_value() ||
        !gnss_ok.has_value() || !cpu_mhz.has_value() || !sun_theme.has_value()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    out.display_brightness_permille = disp_b.value();
    out.preserve_current_brightness = pres_b.value();
    out.display_dim_timeout_sec = dim_s.value();
    out.display_idle_timeout_sec = idle_s.value();
    out.keyboard_backlight_permille = kbd_b.value();
    out.keyboard_backlight_timeout_sec = kbd_t.value();
    out.alert_volume_permille = vol_b.value();
    out.key_click_enabled = click_b.value();
    out.lora_receive_policy = static_cast<LoraReceivePolicy>(lora_pol.value());
    out.lora_duty_listen_ms = lora_on.value();
    out.lora_duty_sleep_ms = lora_off.value();
    out.wifi_background_sync_interval_min = wifi_min.value();
    out.wifi_on_demand_allowed = wifi_ok.value();
    out.ble_allowed = ble_ok.value();
    out.gnss_allowed = gnss_ok.value();
    out.cpu_max_mhz = cpu_mhz.value();
    out.prefer_sunlight_theme = sun_theme.value();

    const foundation::Status valid_st = out.validate();
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    return out;
  }

  [[nodiscard]] constexpr bool operator==(const ProfileRuleSet&) const noexcept = default;
};

// Fluent validated builder customizing a `ProfileRuleSet` from a base communicator profile preset.
class ProfileRuleSetBuilder {
 public:
  explicit constexpr ProfileRuleSetBuilder(
      CommunicationProfile base_profile = CommunicationProfile::Normal) noexcept
      : target_profile_(base_profile),
        rules_(ProfileRuleSet::factory_default_for(base_profile)) {}

  constexpr ProfileRuleSetBuilder& with_display_brightness_permille(
      std::uint16_t brightness_permille) noexcept {
    rules_.display_brightness_permille = brightness_permille;
    rules_.preserve_current_brightness =
        (brightness_permille == ProfileRuleSet::kPreserveCurrentBrightnessPermille);
    return *this;
  }

  constexpr ProfileRuleSetBuilder& with_preserve_current_brightness(
      bool preserve = true) noexcept {
    rules_.preserve_current_brightness = preserve;
    if (preserve) {
      rules_.display_brightness_permille = ProfileRuleSet::kPreserveCurrentBrightnessPermille;
    } else if (rules_.display_brightness_permille > ProfileRuleSet::kMaxPermille) {
      rules_.display_brightness_permille = ProfileRuleSet::kDefaultFallbackBrightnessPermille;
    }
    return *this;
  }

  constexpr ProfileRuleSetBuilder& with_display_timeouts_sec(
      std::uint16_t dim_timeout_sec, std::uint16_t idle_timeout_sec) noexcept {
    rules_.display_dim_timeout_sec = dim_timeout_sec;
    rules_.display_idle_timeout_sec = idle_timeout_sec;
    return *this;
  }

  constexpr ProfileRuleSetBuilder& with_keyboard_backlight_permille(
      std::uint16_t backlight_permille, std::uint16_t timeout_sec = 12U) noexcept {
    rules_.keyboard_backlight_permille = backlight_permille;
    rules_.keyboard_backlight_timeout_sec = timeout_sec;
    return *this;
  }

  constexpr ProfileRuleSetBuilder& with_alert_volume_permille(
      std::uint16_t volume_permille) noexcept {
    rules_.alert_volume_permille = volume_permille;
    return *this;
  }

  constexpr ProfileRuleSetBuilder& with_key_click(bool enabled) noexcept {
    rules_.key_click_enabled = enabled;
    return *this;
  }

  constexpr ProfileRuleSetBuilder& with_lora_receive_policy(
      LoraReceivePolicy policy, std::uint16_t listen_ms = 250U,
      std::uint16_t sleep_ms = 1750U) noexcept {
    rules_.lora_receive_policy = policy;
    rules_.lora_duty_listen_ms = listen_ms;
    rules_.lora_duty_sleep_ms = sleep_ms;
    return *this;
  }

  constexpr ProfileRuleSetBuilder& with_wifi_background_sync_interval_min(
      std::uint16_t interval_minutes) noexcept {
    rules_.wifi_background_sync_interval_min = interval_minutes;
    return *this;
  }

  constexpr ProfileRuleSetBuilder& with_wifi_on_demand_allowed(bool allowed) noexcept {
    rules_.wifi_on_demand_allowed = allowed;
    return *this;
  }

  constexpr ProfileRuleSetBuilder& with_gnss_allowed(bool allowed) noexcept {
    rules_.gnss_allowed = allowed;
    return *this;
  }

  constexpr ProfileRuleSetBuilder& with_cpu_max_mhz(std::uint16_t ceiling_mhz) noexcept {
    rules_.cpu_max_mhz = ceiling_mhz;
    return *this;
  }

  [[nodiscard]] constexpr foundation::Expected<ProfileRuleSet> build() const noexcept {
    const foundation::Status valid_st = rules_.validate_for_profile(target_profile_);
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    return rules_;
  }

 private:
  CommunicationProfile target_profile_{CommunicationProfile::Normal};
  ProfileRuleSet rules_{};
};

static_assert(ProfileRuleSet::factory_default_for(CommunicationProfile::Normal)
                  .validate_for_profile(CommunicationProfile::Normal)
                  .is_ok());
static_assert(ProfileRuleSet::factory_default_for(CommunicationProfile::Silent)
                  .alert_volume_permille == 0U);
static_assert(ProfileRuleSet::factory_default_for(CommunicationProfile::Outdoor)
                  .display_brightness_permille == 1000U);
static_assert(ProfileRuleSet::factory_default_for(CommunicationProfile::Eco)
                  .wifi_background_sync_interval_min == 0U);
static_assert(ProfileRuleSet::factory_default_for(CommunicationProfile::Airplane)
                  .lora_receive_policy == LoraReceivePolicy::PoweredOff);
static_assert(ProfileRuleSet::factory_default_for(CommunicationProfile::Airplane)
                  .validate_for_profile(CommunicationProfile::Airplane)
                  .is_ok());
static_assert(ProfileRuleSet::factory_default_for(CommunicationProfile::Airplane)
                  .preserves_current_brightness());
static_assert(ProfileRuleSet::factory_default_for(CommunicationProfile::Airplane)
                  .resolve_effective_brightness_permille(820U) == 820U);

}  // namespace gbx::api::power
