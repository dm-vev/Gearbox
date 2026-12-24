#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Hardware/Abstract/InputDevices.hpp"

namespace gbx::devices::host_simulator
{

// Virtual multi-touch panel queue implementing ITouchPanelDevice.
class VirtualTouchDevice final : public hardware::abstract::ITouchPanelDevice
{
public:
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

    [[nodiscard]] foundation::Status
    InjectTouchPoint(const hardware::abstract::RawTouchPoint& point) noexcept;
    void InjectWakeGesture(hardware::abstract::TouchWakeGesture gesture) noexcept;
    [[nodiscard]] hardware::abstract::TouchWakeConfiguration WakeConfig() const noexcept;

private:
    hardware::abstract::HardwarePowerState m_powerState{
        hardware::abstract::HardwarePowerState::Active};
    hardware::abstract::TouchWakeConfiguration m_wakeConfig{};
    hardware::abstract::TouchWakeGesture m_pendingGesture{
        hardware::abstract::TouchWakeGesture::None};
    std::array<hardware::abstract::RawTouchPoint, kMaxQueuedContacts> m_points{};
    std::size_t m_pointCount{0U};
};

} // namespace gbx::devices::host_simulator
