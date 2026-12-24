#pragma once

#include <cstdint>

#include "gbx/Hardware/Abstract/InputDevices.hpp"

namespace gbx::devices::host_simulator
{

// Virtual 4-way trackball and click accumulator implementing ITrackballDevice.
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

    void InjectMotion(std::int8_t deltaX, std::int8_t deltaY) noexcept;
    void InjectClick(bool pressed) noexcept;

private:
    hardware::abstract::HardwarePowerState m_powerState{
        hardware::abstract::HardwarePowerState::Active};
    hardware::abstract::TrackballConfiguration m_config{};
    std::int32_t m_deltaX{0};
    std::int32_t m_deltaY{0};
    bool m_buttonPressed{false};
    std::uint8_t m_pressEdges{0U};
    std::uint8_t m_releaseEdges{0U};
};

} // namespace gbx::devices::host_simulator
