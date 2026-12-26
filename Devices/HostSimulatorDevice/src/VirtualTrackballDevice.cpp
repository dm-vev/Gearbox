/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Devices (Host Simulator)
 * Module: GbxDeviceHostSimulator
 * File:   VirtualTrackballDevice.cpp
 *
 * Implementation of the virtual 4-way Hall trackball delta accumulator with
 * saturating signed 8-bit motion clamping and click-edge counting.
 */

#include "gbx/Devices/HostSimulatorDevice/VirtualTrackballDevice.hpp"

namespace gbx::devices::host_simulator
{

using hardware::abstract::HardwarePowerState;
using hardware::abstract::RawTrackballDelta;
using hardware::abstract::TrackballConfiguration;

namespace
{

[[nodiscard]] std::int8_t ClampToI8(std::int32_t value) noexcept
{
    if (value > 127)
    {
        return 127;
    }
    if (value < -128)
    {
        return -128;
    }
    return static_cast<std::int8_t>(value);
}

} // namespace

foundation::Status VirtualTrackballDevice::initialize() noexcept
{
    m_powerState = HardwarePowerState::Active;
    m_config = {};
    clear_accumulated_delta();
    m_buttonPressed = false;
    return foundation::Status::ok();
}

foundation::Status VirtualTrackballDevice::set_power_state(HardwarePowerState targetState) noexcept
{
    m_powerState = targetState;
    return foundation::Status::ok();
}

HardwarePowerState VirtualTrackballDevice::power_state() const noexcept
{
    return m_powerState;
}

foundation::Status VirtualTrackballDevice::configure(const TrackballConfiguration& config) noexcept
{
    m_config = config;
    return foundation::Status::ok();
}

TrackballConfiguration VirtualTrackballDevice::configuration() const noexcept
{
    return m_config;
}

foundation::Status
VirtualTrackballDevice::read_accumulated_delta(RawTrackballDelta& outDelta) noexcept
{
    outDelta.delta_x = ClampToI8(m_config.invert_x_axis ? -m_deltaX : m_deltaX);
    outDelta.delta_y = ClampToI8(m_config.invert_y_axis ? -m_deltaY : m_deltaY);
    outDelta.button_pressed = m_buttonPressed;
    outDelta.click_press_edges = m_pressEdges;
    outDelta.click_release_edges = m_releaseEdges;
    clear_accumulated_delta();
    return foundation::Status::ok();
}

void VirtualTrackballDevice::clear_accumulated_delta() noexcept
{
    m_deltaX = 0;
    m_deltaY = 0;
    m_pressEdges = 0U;
    m_releaseEdges = 0U;
}

foundation::Status VirtualTrackballDevice::set_wake_triggers(bool wakeOnMotion,
                                                             bool wakeOnClick) noexcept
{
    m_config.wake_on_motion = wakeOnMotion;
    m_config.wake_on_click = wakeOnClick;
    return foundation::Status::ok();
}

void VirtualTrackballDevice::InjectMotion(std::int8_t deltaX, std::int8_t deltaY) noexcept
{
    const auto nextX = static_cast<std::int64_t>(m_deltaX) + deltaX;
    const auto nextY = static_cast<std::int64_t>(m_deltaY) + deltaY;
    m_deltaX = static_cast<std::int32_t>((nextX > 127) ? 127 : ((nextX < -128) ? -128 : nextX));
    m_deltaY = static_cast<std::int32_t>((nextY > 127) ? 127 : ((nextY < -128) ? -128 : nextY));
}

void VirtualTrackballDevice::InjectClick(bool pressed) noexcept
{
    if (pressed && !m_buttonPressed && m_pressEdges < 255U)
    {
        ++m_pressEdges;
    }
    else if (!pressed && m_buttonPressed && m_releaseEdges < 255U)
    {
        ++m_releaseEdges;
    }
    m_buttonPressed = pressed;
}

} // namespace gbx::devices::host_simulator
