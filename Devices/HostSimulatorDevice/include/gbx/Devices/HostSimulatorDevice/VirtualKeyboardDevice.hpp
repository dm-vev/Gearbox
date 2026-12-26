/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Devices (Host Simulator)
 * Module: GbxDeviceHostSimulator
 * File:   VirtualKeyboardDevice.hpp
 *
 * Bounded ring-buffer virtual keyboard implementing `IKeyboardDevice` for host
 * simulator input injection, modifier tracking, and backlight state testing.
 *
 * Invariants:
 *   - Fixed FIFO queue capacity (`kQueueCapacity` = 32); zero dynamic allocation.
 *   - Overflowing `EnqueueKeyEvent()` returns `StatusCode::ResourceExhausted`
 *     rather than silently dropping older keystrokes.
 *
 * Concurrency:
 *   - Single-threaded simulator execution; no internal locking.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Hardware/Abstract/InputDevices.hpp"

namespace gbx::devices::host_simulator
{

/// @brief Bounded virtual QWERTY keyboard implementing `IKeyboardDevice`.
class VirtualKeyboardDevice final : public hardware::abstract::IKeyboardDevice
{
public:
    /// Maximum number of unread key events retained in the FIFO ring buffer.
    static constexpr std::size_t kQueueCapacity = 32U;

    [[nodiscard]] std::string_view component_name() const noexcept override
    {
        return "VirtualHostKeyboard";
    }
    [[nodiscard]] foundation::Status initialize() noexcept override;
    [[nodiscard]] foundation::Status
    set_power_state(hardware::abstract::HardwarePowerState targetState) noexcept override;
    [[nodiscard]] hardware::abstract::HardwarePowerState power_state() const noexcept override;

    [[nodiscard]] foundation::Status
    set_operating_mode(hardware::abstract::KeyboardOperatingMode mode) noexcept override;
    [[nodiscard]] hardware::abstract::KeyboardOperatingMode
    operating_mode() const noexcept override;
    [[nodiscard]] foundation::Expected<bool>
    poll_key_event(hardware::abstract::RawKeyScanEvent& outEvent) noexcept override;
    [[nodiscard]] foundation::Status
    read_matrix_state(hardware::abstract::KeyboardMatrixState& outMatrix) noexcept override;
    [[nodiscard]] hardware::abstract::KeyboardModifierMask modifier_state() const noexcept override;
    [[nodiscard]] foundation::Status
    set_keyboard_backlight_permille(std::uint16_t permille) noexcept override;
    [[nodiscard]] std::uint16_t keyboard_backlight_permille() const noexcept override;
    [[nodiscard]] foundation::Status
    query_firmware_info(hardware::abstract::KeyboardFirmwareInfo& outInfo) noexcept override;
    [[nodiscard]] foundation::Status set_wake_on_keypress(bool enabled) noexcept override;

    /// @brief Injects a simulated raw key scan event at the tail of the FIFO.
    /// @param event Scan event to enqueue.
    /// @return `StatusCode::Ok`, or `StatusCode::QueueFull` when full.
    [[nodiscard]] foundation::Status
    EnqueueKeyEvent(const hardware::abstract::RawKeyScanEvent& event) noexcept;

    /// @brief Returns the number of unread events currently buffered.
    [[nodiscard]] std::size_t PendingCount() const noexcept;

private:
    hardware::abstract::HardwarePowerState m_powerState{
        hardware::abstract::HardwarePowerState::Active}; ///< Current simulated power state.
    hardware::abstract::KeyboardOperatingMode m_mode{
        hardware::abstract::KeyboardOperatingMode::CookedCharacterEvents}; ///< Active scan mode.
    hardware::abstract::KeyboardModifierMask m_modifiers{}; ///< Tracked Shift/Alt/Sym bitmask.
    std::uint16_t m_backlightPermille{500U};                ///< Key backlight duty in [0, 1000].
    bool m_wakeEnabled{true};                               ///< True if keypress wakes from sleep.
    std::array<hardware::abstract::RawKeyScanEvent, kQueueCapacity>
        m_queue{};           ///< Ring buffer storage.
    std::size_t m_head{0U};  ///< Next read index in `m_queue`.
    std::size_t m_tail{0U};  ///< Next write index in `m_queue`.
    std::size_t m_count{0U}; ///< Active element count in `m_queue`.
};

} // namespace gbx::devices::host_simulator
