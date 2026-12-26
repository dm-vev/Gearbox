/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Devices (Host Simulator)
 * Module: GbxDeviceHostSimulator
 * File:   VirtualDisplayDevice.hpp
 *
 * Host-side 320x240 RGB565 virtual display implementing `IDisplayDevice` with
 * partial dirty-rectangle tracking, vertical hardware scroll simulation, and
 * deterministic CRC-32 framebuffer hashing for automated UI smoke tests.
 *
 * Invariants:
 *   - Framebuffer is statically sized inside the object (`320 * 240 * 2` bytes);
 *     zero dynamic heap allocation.
 *   - Incoming pixel rectangles are bounds-checked against panel dimensions
 *     before writing into `m_framebuffer`.
 *
 * Concurrency:
 *   - Single-threaded simulator execution; asynchronous presents complete
 *     synchronously and invoke the callback immediately on the calling thread.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Hardware/Abstract/DisplayDevice.hpp"

namespace gbx::devices::host_simulator
{

/// @brief 320x240 RGB565 virtual framebuffer with dirty-rect tracking and CRC-32 hashing.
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

    /// @brief Returns a read-only view of the full RGB565 backing framebuffer.
    [[nodiscard]] std::span<const std::uint16_t> FramebufferPixels() const noexcept;

    /// @brief Computes IEEE CRC-32 over the raw framebuffer bytes for golden-frame checks.
    [[nodiscard]] std::uint32_t FramebufferCrc32() const noexcept;

    /// @brief Returns total number of accepted `present_rectangle` flushes.
    [[nodiscard]] std::uint32_t FlushCount() const noexcept;

    /// @brief Returns the currently programmed vertical scroll start line.
    [[nodiscard]] std::uint16_t ScrollOffset() const noexcept;

    /// @brief Returns true if hardware color inversion mode is currently active.
    [[nodiscard]] bool IsInverted() const noexcept;

    /// @brief Returns the union bounding box of all flushes since `ClearDirtyRect()`.
    [[nodiscard]] hardware::abstract::DisplayRectangle LastDirtyRect() const noexcept;

    /// @brief Resets the accumulated dirty bounding box back to empty.
    void ClearDirtyRect() noexcept;

private:
    /// @brief Validates that `region` is non-empty and lies within `[0, W) x [0, H)`.
    [[nodiscard]] bool IsValidRegion(hardware::abstract::DisplayRectangle region) const noexcept;

    /// @brief Expands `m_lastDirtyRect` to enclose `region`.
    void RecordDirtyRect(hardware::abstract::DisplayRectangle region) noexcept;

    hardware::abstract::HardwarePowerState m_powerState{
        hardware::abstract::HardwarePowerState::Active}; ///< Current simulated panel power mode.
    hardware::abstract::DisplayOrientation m_orientation{
        hardware::abstract::DisplayOrientation::Landscape0}; ///< Current scan orientation.
    hardware::abstract::DisplayRectangle m_lastDirtyRect{};  ///< Accumulated dirty region union.
    std::uint16_t m_backlightPermille{800U};                 ///< Backlight PWM duty in [0, 1000].
    std::uint16_t m_scrollOffset{0U};                        ///< Vertical scroll start row.
    std::uint32_t m_flushCount{0U};                          ///< Monotonic accepted flush count.
    bool m_inverted{false};                                  ///< True when pixel colors invert.
    bool m_blanked{false};                                   ///< True when display output is blank.
    std::array<std::uint16_t, kPixelCount> m_framebuffer{};  ///< Full RGB565 backing GRAM.
};

} // namespace gbx::devices::host_simulator
