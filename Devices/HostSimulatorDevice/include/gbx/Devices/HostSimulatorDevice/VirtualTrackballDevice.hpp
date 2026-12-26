/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Devices (Host Simulator)
 * Module: GbxDeviceHostSimulator
 * File:   VirtualTrackballDevice.hpp
 *
 * Virtual 4-way optical/Hall trackball and click-edge accumulator implementing
 * `ITrackballDevice` for host simulator navigation testing.
 *
 * Invariants:
 *   - Motion deltas and press/release edge counters saturate instead of wrapping.
 *   - Reading accumulated deltas clears the latched snapshot automatically.
 *
 * Concurrency:
 *   - Single-threaded simulator execution; zero dynamic allocation.
 */

#pragma once

#include <cstdint>

#include "gbx/Hardware/Abstract/InputDevices.hpp"

namespace gbx::devices::host_simulator
{

/// @brief Virtual 4-way trackball and click accumulator implementing `ITrackballDevice`.
class VirtualTrackballDevice final : public hardware::abstract::ITrackballDevice
{
public:
    [[nodiscard]] std::string_view component_name() const noexcept override
    {
        return "VirtualHostTrackball";
    }
    [[nodiscard]] foundation::Status initialize() noexcept override;
    [[nodiscard]] foundation::Status
    set_power_state(hardware::abstract::HardwarePowerState targetState) noexcept override;
    [[nodiscard]] hardware::abstract::HardwarePowerState power_state() const noexcept override;

    [[nodiscard]] foundation::Status
    configure(const hardware::abstract::TrackballConfiguration& config) noexcept override;
    [[nodiscard]] hardware::abstract::TrackballConfiguration
    configuration() const noexcept override;
    [[nodiscard]] foundation::Status
    read_accumulated_delta(hardware::abstract::RawTrackballDelta& outDelta) noexcept override;
    void clear_accumulated_delta() noexcept override;
    [[nodiscard]] foundation::Status set_wake_triggers(bool wakeOnMotion,
                                                       bool wakeOnClick) noexcept override;

    /// @brief Adds relative X/Y motion ticks to the pending accumulator.
    void InjectMotion(std::int8_t deltaX, std::int8_t deltaY) noexcept;

    /// @brief Updates the simulated center-click button state and counts edge transitions.
    void InjectClick(bool pressed) noexcept;

private:
    hardware::abstract::HardwarePowerState m_powerState{
        hardware::abstract::HardwarePowerState::Active};   ///< Simulated power state.
    hardware::abstract::TrackballConfiguration m_config{}; ///< Active sensitivity/wake settings.
    std::int32_t m_deltaX{0};                              ///< Accumulated horizontal ticks.
    std::int32_t m_deltaY{0};                              ///< Accumulated vertical ticks.
    bool m_buttonPressed{false};                           ///< Current center-button state.
    std::uint8_t m_pressEdges{0U};                         ///< Pending press edge count.
    std::uint8_t m_releaseEdges{0U};                       ///< Pending release edge count.
};

} // namespace gbx::devices::host_simulator
