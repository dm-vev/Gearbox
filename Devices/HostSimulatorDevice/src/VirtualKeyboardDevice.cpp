/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Devices (Host Simulator)
 * Module: GbxDeviceHostSimulator
 * File:   VirtualKeyboardDevice.cpp
 *
 * Implementation of the bounded FIFO virtual QWERTY keyboard device.
 */

#include "gbx/Devices/HostSimulatorDevice/VirtualKeyboardDevice.hpp"

namespace gbx::devices::host_simulator
{

using hardware::abstract::HardwarePowerState;
using hardware::abstract::KeyboardFirmwareInfo;
using hardware::abstract::KeyboardMatrixState;
using hardware::abstract::KeyboardModifierMask;
using hardware::abstract::KeyboardOperatingMode;
using hardware::abstract::RawKeyScanEvent;

foundation::Status VirtualKeyboardDevice::initialize() noexcept
{
    m_powerState = HardwarePowerState::Active;
    m_mode = KeyboardOperatingMode::CookedCharacterEvents;
    m_modifiers = {};
    m_backlightPermille = 500U;
    m_wakeEnabled = true;
    m_head = 0U;
    m_tail = 0U;
    m_count = 0U;
    return foundation::Status::ok();
}

foundation::Status VirtualKeyboardDevice::set_power_state(HardwarePowerState targetState) noexcept
{
    m_powerState = targetState;
    return foundation::Status::ok();
}

HardwarePowerState VirtualKeyboardDevice::power_state() const noexcept
{
    return m_powerState;
}

foundation::Status VirtualKeyboardDevice::set_operating_mode(KeyboardOperatingMode mode) noexcept
{
    m_mode = mode;
    return foundation::Status::ok();
}

KeyboardOperatingMode VirtualKeyboardDevice::operating_mode() const noexcept
{
    return m_mode;
}

foundation::Expected<bool> VirtualKeyboardDevice::poll_key_event(RawKeyScanEvent& outEvent) noexcept
{
    if (m_count == 0U)
    {
        return false;
    }
    outEvent = m_queue[m_head];
    m_head = (m_head + 1U) % kQueueCapacity;
    --m_count;
    m_modifiers = outEvent.modifiers;
    return true;
}

foundation::Status VirtualKeyboardDevice::read_matrix_state(KeyboardMatrixState& outMatrix) noexcept
{
    outMatrix = {};
    outMatrix.modifiers = m_modifiers;
    return foundation::Status::ok();
}

KeyboardModifierMask VirtualKeyboardDevice::modifier_state() const noexcept
{
    return m_modifiers;
}

foundation::Status
VirtualKeyboardDevice::set_keyboard_backlight_permille(std::uint16_t permille) noexcept
{
    if (permille > 1000U)
    {
        return foundation::StatusCode::OutOfRange;
    }
    m_backlightPermille = permille;
    return foundation::Status::ok();
}

std::uint16_t VirtualKeyboardDevice::keyboard_backlight_permille() const noexcept
{
    return m_backlightPermille;
}

foundation::Status
VirtualKeyboardDevice::query_firmware_info(KeyboardFirmwareInfo& outInfo) noexcept
{
    outInfo = {};
    outInfo.firmware_major = 1U;
    outInfo.firmware_minor = 0U;
    outInfo.physical_key_count = 35U;
    outInfo.supports_raw_matrix_mode = true;
    outInfo.supports_variable_backlight = true;
    outInfo.supports_host_wake_interrupt = m_wakeEnabled;
    return foundation::Status::ok();
}

foundation::Status VirtualKeyboardDevice::set_wake_on_keypress(bool enabled) noexcept
{
    m_wakeEnabled = enabled;
    return foundation::Status::ok();
}

foundation::Status VirtualKeyboardDevice::EnqueueKeyEvent(const RawKeyScanEvent& event) noexcept
{
    if (m_count >= kQueueCapacity)
    {
        return foundation::StatusCode::QueueFull;
    }
    m_queue[m_tail] = event;
    m_tail = (m_tail + 1U) % kQueueCapacity;
    ++m_count;
    return foundation::Status::ok();
}

std::size_t VirtualKeyboardDevice::PendingCount() const noexcept
{
    return m_count;
}

} // namespace gbx::devices::host_simulator
