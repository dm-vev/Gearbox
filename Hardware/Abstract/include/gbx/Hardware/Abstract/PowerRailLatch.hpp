/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Abstract
 * Module: GbxHardwareAbstract
 * File:   PowerRailLatch.hpp
 *
 * Abstract board peripheral power-rail latch and deep-sleep wake-mask contract.
 * Controls rail hold across sleep states, external/timer wake sources, and clean
 * board power-off. Zero heap allocation; non-ISR context.
 */
#pragma once

#include <cstdint>

#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract
{

/// @brief Bitmask flags representing supported deep-sleep wake sources.
enum class BoardWakeSourceBit : std::uint32_t
{
    None = 0U,
    Ext0SingleGpio = 1U << 0,
    Ext1GpioBitmask = 1U << 1,
    RtcScheduledTimer = 1U << 2,
    UsbVbusInsertion = 1U << 3,
};
using BoardWakeSourceMask = foundation::Flags<BoardWakeSourceBit>;

/// @brief Configuration for GPIO and RTC deep-sleep wakeup triggers.
struct BoardWakeupMaskConfig
{
    BoardWakeSourceMask enabled_sources{};
    std::uint8_t ext0_gpio_pin{0};
    bool ext0_active_high{false};
    std::uint64_t ext1_gpio_bitmask{0};
    bool ext1_wake_on_any_high{false};
    std::uint64_t rtc_timer_wakeup_microseconds{0};
};

/// @brief Abstract hardware contract for master peripheral power-rail latches and wake masks.
class IPowerRailLatch : public IHardwareComponent
{
public:
    [[nodiscard]] HardwareClass hardware_class() const noexcept final
    {
        return HardwareClass::PowerRail;
    }

    /// @brief Asserts or releases the peripheral power rail hold latch.
    [[nodiscard]] virtual foundation::Status set_peripheral_rail_hold(bool hold_on) noexcept = 0;

    /// @brief Returns true when the peripheral power rail is actively latched on.
    [[nodiscard]] virtual bool is_peripheral_rail_held() const noexcept = 0;

    /// @brief Configures wake sources armed during sleep or power-off.
    [[nodiscard]] virtual foundation::Status
    configure_wakeup_mask(const BoardWakeupMaskConfig& wake_config) noexcept = 0;

    /// @brief Returns the active wake-source configuration.
    [[nodiscard]] virtual BoardWakeupMaskConfig wakeup_mask_configuration() const noexcept = 0;

    /// @brief Returns the wake source bitmask latched at the most recent boot/wake.
    [[nodiscard]] virtual BoardWakeSourceMask latched_wake_sources() const noexcept = 0;

    /// @brief Returns the EXT1 GPIO bitmask that triggered the most recent wake.
    [[nodiscard]] virtual std::uint64_t latched_ext1_gpio_bitmask() const noexcept = 0;

    /// @brief Arms configured wake sources, unlatches the peripheral rail, and powers down.
    [[nodiscard]] virtual foundation::Status release_rail_and_power_off() noexcept = 0;
};

} // namespace gbx::hardware::abstract
