/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Devices (Host Simulator)
 * Module: GbxDeviceHostSimulator
 * File:   VirtualTouchDevice.cpp
 *
 * Implementation of the virtual multi-touch capacitive panel queue and wake
 * gesture latch for host simulator pointer testing.
 */

#include "gbx/Devices/HostSimulatorDevice/VirtualTouchDevice.hpp"
#include "gbx/Devices/HostSimulatorDevice/VirtualDisplayDevice.hpp"

namespace gbx::devices::host_simulator
{

using hardware::abstract::HardwarePowerState;
using hardware::abstract::RawTouchPoint;
using hardware::abstract::TouchControllerIdentity;
using hardware::abstract::TouchWakeConfiguration;
using hardware::abstract::TouchWakeGesture;

foundation::Status VirtualTouchDevice::initialize() noexcept
{
    m_powerState = HardwarePowerState::Active;
    m_wakeConfig = {};
    m_pendingGesture = TouchWakeGesture::None;
    m_pointCount = 0U;
    return foundation::Status::ok();
}

foundation::Status VirtualTouchDevice::set_power_state(HardwarePowerState targetState) noexcept
{
    m_powerState = targetState;
    return foundation::Status::ok();
}

HardwarePowerState VirtualTouchDevice::power_state() const noexcept
{
    return m_powerState;
}

foundation::Expected<std::size_t>
VirtualTouchDevice::read_touch_points(std::span<RawTouchPoint> outPoints) noexcept
{
    const std::size_t copyCount =
        (m_pointCount < outPoints.size()) ? m_pointCount : outPoints.size();
    for (std::size_t i = 0U; i < copyCount; ++i)
    {
        outPoints[i] = m_points[i];
    }
    const std::size_t remaining = m_pointCount - copyCount;
    for (std::size_t i = 0U; i < remaining; ++i)
    {
        m_points[i] = m_points[copyCount + i];
    }
    m_pointCount = remaining;
    return copyCount;
}

foundation::Expected<TouchWakeGesture> VirtualTouchDevice::poll_wake_gesture() noexcept
{
    const TouchWakeGesture gesture = m_pendingGesture;
    m_pendingGesture = TouchWakeGesture::None;
    return gesture;
}

foundation::Status
VirtualTouchDevice::configure_wake(const TouchWakeConfiguration& wakeConfig) noexcept
{
    m_wakeConfig = wakeConfig;
    return foundation::Status::ok();
}

foundation::Status
VirtualTouchDevice::query_controller_identity(TouchControllerIdentity& outIdentity) noexcept
{
    outIdentity = {};
    outIdentity.product_id = {'G', 'B', 'X', 'T', '\0'};
    outIdentity.firmware_version = 0x0100U;
    outIdentity.configured_max_x = VirtualDisplayDevice::kWidthPixels;
    outIdentity.configured_max_y = VirtualDisplayDevice::kHeightPixels;
    outIdentity.max_supported_contacts = static_cast<std::uint8_t>(kMaxQueuedContacts);
    return foundation::Status::ok();
}

foundation::Status VirtualTouchDevice::recalibrate_capacitive_baseline() noexcept
{
    m_pointCount = 0U;
    return foundation::Status::ok();
}

foundation::Status VirtualTouchDevice::InjectTouchPoint(const RawTouchPoint& point) noexcept
{
    if (m_pointCount >= kMaxQueuedContacts)
    {
        return foundation::StatusCode::QueueFull;
    }
    m_points[m_pointCount++] = point;
    return foundation::Status::ok();
}

void VirtualTouchDevice::InjectWakeGesture(TouchWakeGesture gesture) noexcept
{
    m_pendingGesture = gesture;
}

TouchWakeConfiguration VirtualTouchDevice::WakeConfig() const noexcept
{
    return m_wakeConfig;
}

} // namespace gbx::devices::host_simulator
