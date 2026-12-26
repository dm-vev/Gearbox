/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Abstract
 * Module: GbxHardwareAbstract
 * File:   InputDevices.hpp
 *
 * Abstract human-input device contracts for matrix keyboards, 4-way trackballs,
 * and multi-point capacitive touch panels including wake-on-input configuration.
 * Zero heap allocation; non-ISR polling interface.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract
{

// 1. Physical Keyboard Contract (Cooked vs Raw Matrix, Modifiers, Wake)

enum class KeyboardOperatingMode : std::uint8_t
{
    CookedCharacterEvents = 0,
    RawMatrixUpDownEvents = 1,
};

enum class KeyboardModifierBit : std::uint32_t
{
    None = 0U,
    Shift = 1U << 0,
    Alt = 1U << 1,
    Symbol = 1U << 2,
    Control = 1U << 3,
    ShiftLock = 1U << 4,
    AltLock = 1U << 5,
};
using KeyboardModifierMask = foundation::Flags<KeyboardModifierBit>;

struct RawKeyScanEvent
{
    std::uint8_t scan_code{0};
    bool pressed{false};
    std::uint8_t translated_ascii{0};
    std::uint8_t matrix_row{0};
    std::uint8_t matrix_column{0};
    KeyboardModifierMask modifiers{};
};

struct KeyboardMatrixState
{
    static constexpr std::size_t kMaxMatrixRows = 8;
    std::array<std::uint8_t, kMaxMatrixRows> row_key_bitmasks{};
    KeyboardModifierMask modifiers{};
};

struct KeyboardFirmwareInfo
{
    std::uint8_t firmware_major{1};
    std::uint8_t firmware_minor{0};
    std::uint8_t physical_key_count{35};
    bool supports_raw_matrix_mode{false};
    bool supports_variable_backlight{true};
    bool supports_host_wake_interrupt{true};
};

class IKeyboardDevice : public IHardwareComponent
{
public:
    [[nodiscard]] HardwareClass hardware_class() const noexcept final
    {
        return HardwareClass::Keyboard;
    }

    [[nodiscard]] virtual foundation::Status
    set_operating_mode(KeyboardOperatingMode mode) noexcept = 0;
    [[nodiscard]] virtual KeyboardOperatingMode operating_mode() const noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<bool>
    poll_key_event(RawKeyScanEvent& out_event) noexcept = 0;

    [[nodiscard]] virtual foundation::Status
    read_matrix_state(KeyboardMatrixState& out_matrix) noexcept = 0;
    [[nodiscard]] virtual KeyboardModifierMask modifier_state() const noexcept = 0;

    [[nodiscard]] virtual foundation::Status
    set_keyboard_backlight_permille(std::uint16_t permille) noexcept = 0;
    [[nodiscard]] virtual std::uint16_t keyboard_backlight_permille() const noexcept = 0;

    [[nodiscard]] virtual foundation::Status
    query_firmware_info(KeyboardFirmwareInfo& out_info) noexcept = 0;
    [[nodiscard]] virtual foundation::Status set_wake_on_keypress(bool enabled) noexcept = 0;
};

// 2. 4-Way Hall/Optical Trackball Contract (Resolution, Debounce, Wake)

struct TrackballConfiguration
{
    std::uint8_t pulses_per_detent{1};
    std::uint8_t velocity_acceleration_shift{0};
    std::uint32_t pulse_debounce_microseconds{1'500U};
    std::uint32_t click_debounce_microseconds{10'000U};
    bool invert_x_axis{false};
    bool invert_y_axis{false};
    bool wake_on_motion{false};
    bool wake_on_click{true};
};

struct RawTrackballDelta
{
    std::int8_t delta_x{0};
    std::int8_t delta_y{0};
    bool button_pressed{false};
    std::uint8_t click_press_edges{0};
    std::uint8_t click_release_edges{0};
};

class ITrackballDevice : public IHardwareComponent
{
public:
    [[nodiscard]] HardwareClass hardware_class() const noexcept final
    {
        return HardwareClass::Trackball;
    }

    [[nodiscard]] virtual foundation::Status
    configure(const TrackballConfiguration& config) noexcept = 0;
    [[nodiscard]] virtual TrackballConfiguration configuration() const noexcept = 0;

    [[nodiscard]] virtual foundation::Status
    read_accumulated_delta(RawTrackballDelta& out_delta) noexcept = 0;
    virtual void clear_accumulated_delta() noexcept = 0;
    [[nodiscard]] virtual foundation::Status set_wake_triggers(bool wake_on_motion,
                                                               bool wake_on_click) noexcept = 0;
};

// 3. Multi-Point Capacitive Touch Panel Contract (Up to 5 Contacts + Gestures)

inline constexpr std::size_t kMaxTouchContacts = 5;

enum class TouchContactPhase : std::uint8_t
{
    Began = 0,
    Moved = 1,
    Stationary = 2,
    Ended = 3,
};

enum class TouchWakeGesture : std::uint8_t
{
    None = 0,
    DoubleTapWake = 1,
    SlideUpWake = 2,
    SlideDownWake = 3,
    SlideLeftWake = 4,
    SlideRightWake = 5,
};

struct RawTouchPoint
{
    std::uint16_t x{0};
    std::uint16_t y{0};
    std::uint8_t pointer_id{0};
    bool touching{false};
    std::uint16_t contact_diameter_or_weight{0};
    TouchContactPhase phase{TouchContactPhase::Moved};
};

struct TouchWakeConfiguration
{
    bool wake_on_any_touch{false};
    bool enable_double_tap_wake_gesture{false};
    std::uint16_t low_power_scan_interval_ms{20};
};

struct TouchControllerIdentity
{
    std::array<char, 5> product_id{};
    std::uint16_t firmware_version{0};
    std::uint16_t configured_max_x{320};
    std::uint16_t configured_max_y{240};
    std::uint8_t max_supported_contacts{5};
    std::uint8_t active_i2c_address_7bit{0x5DU};
    std::uint8_t config_version{0};
};

class ITouchPanelDevice : public IHardwareComponent
{
public:
    [[nodiscard]] HardwareClass hardware_class() const noexcept final
    {
        return HardwareClass::TouchPanel;
    }

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    read_touch_points(std::span<RawTouchPoint> out_points) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<TouchWakeGesture> poll_wake_gesture() noexcept = 0;
    [[nodiscard]] virtual foundation::Status
    configure_wake(const TouchWakeConfiguration& wake_config) noexcept = 0;
    [[nodiscard]] virtual foundation::Status
    query_controller_identity(TouchControllerIdentity& out_identity) noexcept = 0;
    [[nodiscard]] virtual foundation::Status recalibrate_capacitive_baseline() noexcept = 0;
};

} // namespace gbx::hardware::abstract
