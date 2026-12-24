#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Hardware/Abstract/InputDevices.hpp"

namespace gbx::devices::host_simulator
{

// Bounded virtual QWERTY keyboard implementing IKeyboardDevice.
class VirtualKeyboardDevice final : public hardware::abstract::IKeyboardDevice
{
public:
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

    [[nodiscard]] foundation::Status
    EnqueueKeyEvent(const hardware::abstract::RawKeyScanEvent& event) noexcept;
    [[nodiscard]] std::size_t PendingCount() const noexcept;

private:
    hardware::abstract::HardwarePowerState m_powerState{
        hardware::abstract::HardwarePowerState::Active};
    hardware::abstract::KeyboardOperatingMode m_mode{
        hardware::abstract::KeyboardOperatingMode::CookedCharacterEvents};
    hardware::abstract::KeyboardModifierMask m_modifiers{};
    std::uint16_t m_backlightPermille{500U};
    bool m_wakeEnabled{true};
    std::array<hardware::abstract::RawKeyScanEvent, kQueueCapacity> m_queue{};
    std::size_t m_head{0U};
    std::size_t m_tail{0U};
    std::size_t m_count{0U};
};

} // namespace gbx::devices::host_simulator
