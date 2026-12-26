/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Devices (Host Simulator)
 * Module: GbxDeviceHostSimulator
 * File:   VirtualTouchDevice.hpp
 *
 * Virtual multi-touch capacitive panel queue implementing `ITouchPanelDevice`
 * for host simulator pointer injection, wake gesture delivery, and baseline
 * recalibration tests.
 *
 * Invariants:
 *   - Fixed contact array bounded by `hardware::abstract::kMaxTouchContacts`;
 *     zero dynamic allocation.
 *   - Reading contacts drains the pending snapshot atomically in one call.
 *
 * Concurrency:
 *   - Single-threaded simulator execution; no internal locking.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Hardware/Abstract/InputDevices.hpp"

namespace gbx::devices::host_simulator
{

/// @brief Virtual multi-touch panel queue implementing `ITouchPanelDevice`.
class VirtualTouchDevice final : public hardware::abstract::ITouchPanelDevice
{
public:
    /// Maximum simultaneous touch contacts buffered per scan snapshot.
    static constexpr std::size_t kMaxQueuedContacts = hardware::abstract::kMaxTouchContacts;

    [[nodiscard]] std::string_view component_name() const noexcept override
    {
        return "VirtualHostTouch";
    }
    [[nodiscard]] foundation::Status initialize() noexcept override;
    [[nodiscard]] foundation::Status
    set_power_state(hardware::abstract::HardwarePowerState targetState) noexcept override;
    [[nodiscard]] hardware::abstract::HardwarePowerState power_state() const noexcept override;

    [[nodiscard]] foundation::Expected<std::size_t>
    read_touch_points(std::span<hardware::abstract::RawTouchPoint> outPoints) noexcept override;
    [[nodiscard]] foundation::Expected<hardware::abstract::TouchWakeGesture>
    poll_wake_gesture() noexcept override;
    [[nodiscard]] foundation::Status
    configure_wake(const hardware::abstract::TouchWakeConfiguration& wakeConfig) noexcept override;
    [[nodiscard]] foundation::Status query_controller_identity(
        hardware::abstract::TouchControllerIdentity& outIdentity) noexcept override;
    [[nodiscard]] foundation::Status recalibrate_capacitive_baseline() noexcept override;

    /// @brief Appends a simulated touch contact into the current pending snapshot.
    /// @return `StatusCode::QueueFull` if `kMaxQueuedContacts` is reached.
    [[nodiscard]] foundation::Status
    InjectTouchPoint(const hardware::abstract::RawTouchPoint& point) noexcept;

    /// @brief Latches a simulated wake gesture returned by the next `poll_wake_gesture()`.
    void InjectWakeGesture(hardware::abstract::TouchWakeGesture gesture) noexcept;

    /// @brief Returns the active touch wake configuration.
    [[nodiscard]] hardware::abstract::TouchWakeConfiguration WakeConfig() const noexcept;

private:
    hardware::abstract::HardwarePowerState m_powerState{
        hardware::abstract::HardwarePowerState::Active};       ///< Simulated power state.
    hardware::abstract::TouchWakeConfiguration m_wakeConfig{}; ///< Wake gesture filter settings.
    hardware::abstract::TouchWakeGesture m_pendingGesture{
        hardware::abstract::TouchWakeGesture::None}; ///< Latched wake gesture awaiting poll.
    std::array<hardware::abstract::RawTouchPoint, kMaxQueuedContacts>
        m_points{};               ///< Pending touch contacts snapshot.
    std::size_t m_pointCount{0U}; ///< Number of valid entries in `m_points`.
};

} // namespace gbx::devices::host_simulator
