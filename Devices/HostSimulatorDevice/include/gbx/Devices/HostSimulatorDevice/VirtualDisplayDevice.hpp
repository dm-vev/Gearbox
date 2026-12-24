#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Hardware/Abstract/DisplayDevice.hpp"

namespace gbx::devices::host_simulator
{

// 320x240 RGB565 virtual framebuffer with partial dirty-rect tracking and CRC-32 hashing.
class VirtualDisplayDevice final : public hardware::abstract::IDisplayDevice
{
public:
    static constexpr std::uint16_t kWidthPixels = 320U;
    static constexpr std::uint16_t kHeightPixels = 240U;
    static constexpr std::size_t kPixelCount =
        static_cast<std::size_t>(kWidthPixels) * static_cast<std::size_t>(kHeightPixels);
    static constexpr std::size_t kFramebufferBytes = kPixelCount * 2U;

    [[nodiscard]] std::string_view component_name() const noexcept override
    {
        return "VirtualHostDisplay";
    }
    [[nodiscard]] foundation::Status initialize() noexcept override;
    [[nodiscard]] foundation::Status
    set_power_state(hardware::abstract::HardwarePowerState targetState) noexcept override;
    [[nodiscard]] hardware::abstract::HardwarePowerState power_state() const noexcept override;
    [[nodiscard]] hardware::abstract::DisplayCapabilities capabilities() const noexcept override;
    [[nodiscard]] foundation::Status
    set_orientation(hardware::abstract::DisplayOrientation orientation) noexcept override;
    [[nodiscard]] foundation::Status
    present_rectangle(hardware::abstract::DisplayRectangle region,
                      std::span<const std::uint8_t> pixelBytes) noexcept override;
    [[nodiscard]] foundation::Status
    present_rectangle_async(hardware::abstract::DisplayRectangle region,
                            std::span<const std::uint8_t> pixelBytes,
                            hardware::abstract::DisplayPresentAsyncCallback callback,
                            void* callbackContext) noexcept override;
    [[nodiscard]] foundation::Status
    wait_present_complete(foundation::Duration timeout) noexcept override;
    [[nodiscard]] foundation::Status
    set_vertical_scroll_area(std::uint16_t topFixedLines, std::uint16_t scrollAreaLines,
                             std::uint16_t bottomFixedLines) noexcept override;
    [[nodiscard]] foundation::Status
    set_vertical_scroll_offset(std::uint16_t scrollStartLine) noexcept override;
    [[nodiscard]] foundation::Status
    configure_tearing_effect(hardware::abstract::DisplayTearingEffectMode mode) noexcept override;
    [[nodiscard]] foundation::Status wait_for_vsync(foundation::Duration timeout) noexcept override;
    [[nodiscard]] foundation::Status
    set_gamma_preset(hardware::abstract::DisplayGammaPreset preset) noexcept override;
    [[nodiscard]] foundation::Status set_color_inversion(bool inverted) noexcept override;
    [[nodiscard]] foundation::Status
    set_backlight_permille(std::uint16_t permille) noexcept override;
    [[nodiscard]] std::uint16_t backlight_permille() const noexcept override;
    [[nodiscard]] foundation::Status set_blanked(bool blanked) noexcept override;
    [[nodiscard]] foundation::Status
    read_gram_rectangle(hardware::abstract::DisplayRectangle region,
                        std::span<std::uint8_t> outRgb888Bytes) noexcept override;
    [[nodiscard]] foundation::Expected<hardware::abstract::DisplaySelfTestDiagnostics>
    run_self_test() noexcept override;

    [[nodiscard]] std::span<const std::uint16_t> FramebufferPixels() const noexcept;
    [[nodiscard]] std::uint32_t FramebufferCrc32() const noexcept;
    [[nodiscard]] std::uint32_t FlushCount() const noexcept;
    [[nodiscard]] std::uint16_t ScrollOffset() const noexcept;
    [[nodiscard]] bool IsInverted() const noexcept;
    [[nodiscard]] hardware::abstract::DisplayRectangle LastDirtyRect() const noexcept;
    void ClearDirtyRect() noexcept;

private:
    [[nodiscard]] bool IsValidRegion(hardware::abstract::DisplayRectangle region) const noexcept;
    void RecordDirtyRect(hardware::abstract::DisplayRectangle region) noexcept;

    hardware::abstract::HardwarePowerState m_powerState{
        hardware::abstract::HardwarePowerState::Active};
    hardware::abstract::DisplayOrientation m_orientation{
        hardware::abstract::DisplayOrientation::Landscape0};
    hardware::abstract::DisplayRectangle m_lastDirtyRect{};
    std::uint16_t m_backlightPermille{800U};
    std::uint16_t m_scrollOffset{0U};
    std::uint32_t m_flushCount{0U};
    bool m_inverted{false};
    bool m_blanked{false};
    std::array<std::uint16_t, kPixelCount> m_framebuffer{};
};

} // namespace gbx::devices::host_simulator
