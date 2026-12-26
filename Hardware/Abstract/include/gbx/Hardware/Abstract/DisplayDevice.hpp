/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Abstract
 * Module: GbxHardwareAbstract
 * File:   DisplayDevice.hpp
 *
 * Abstract framebuffer/panel display interface supporting partial dirty-rectangle
 * presentation, async DMA completion callbacks, hardware vertical scrolling,
 * tearing-effect sync, gamma presets, backlight PWM, and self-test readback.
 * Zero heap allocation; non-ISR context (async callbacks may run from ISR).
 */
#pragma once

#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract
{

/// @brief Pixel encoding expected by the display controller.
enum class DisplayPixelFormat : std::uint8_t
{
    Rgb565LittleEndian = 0,
    Rgb565BigEndianSpi = 1,
    Monochrome1Bit = 2,
    Rgb888Packed = 3,
};

/// @brief Multi-byte pixel endianness expected over the display transport bus.
enum class DisplayPixelByteOrder : std::uint8_t
{
    LittleEndianCpuNative = 0,
    BigEndianMostSignificantByteFirst = 1,
};

/// @brief Logical display rotation relative to the native panel scan direction.
enum class DisplayOrientation : std::uint8_t
{
    Landscape0 = 0,
    Portrait90 = 1,
    Landscape180 = 2,
    Portrait270 = 3,
};

/// @brief Tearing-effect (TE) VSync output pin mode.
enum class DisplayTearingEffectMode : std::uint8_t
{
    Disabled = 0,
    VerticalBlankingOnly = 1,
    BothBlankingIntervals = 2,
};

/// @brief Predefined gamma and color-response presets.
enum class DisplayGammaPreset : std::uint8_t
{
    StandardSrgb2p2 = 0,
    OutdoorHighContrast = 1,
    NightWarmLowGlare = 2,
    Linear1p0 = 3,
};

/// @brief Pixel-coordinate rectangle for partial window updates and readbacks.
struct DisplayRectangle
{
    std::uint16_t x{0};
    std::uint16_t y{0};
    std::uint16_t width{0};
    std::uint16_t height{0};
};

/// @brief Static panel resolution, pixel format, and optional feature flags.
struct DisplayCapabilities
{
    std::uint16_t width_pixels{320};
    std::uint16_t height_pixels{240};
    DisplayPixelFormat native_pixel_format{DisplayPixelFormat::Rgb565BigEndianSpi};
    bool supports_partial_window_update{true};
    bool supports_variable_backlight{true};
    DisplayPixelByteOrder pixel_byte_order{
        DisplayPixelByteOrder::BigEndianMostSignificantByteFirst};
    bool supports_async_dma_present{true};
    bool supports_hardware_vertical_scroll{true};
    bool supports_tearing_effect_vsync{false};
    bool supports_gram_readback{false};
    std::uint16_t total_gram_scroll_lines{320};
    std::uint8_t nominal_refresh_hz{60};
};

/// @brief Silicon register snapshot returned by display self-test diagnostics.
struct DisplaySelfTestDiagnostics
{
    std::uint8_t manufacturer_id{0};
    std::uint8_t driver_version_id{0};
    std::uint8_t driver_module_id{0};
    std::uint8_t power_mode_register{0};
    std::uint8_t madctl_register{0};
    std::uint8_t pixel_format_register{0};
    bool sleep_out_active{false};
    bool display_output_on{false};
    bool bus_communication_healthy{false};
};

/// @brief Completion callback invoked when an async DMA present finishes.
using DisplayPresentAsyncCallback = void (*)(void* context, foundation::Status status) noexcept;

/// @brief Abstract hardware contract for pixel-addressed display devices.
class IDisplayDevice : public IHardwareComponent
{
public:
    [[nodiscard]] HardwareClass hardware_class() const noexcept final
    {
        return HardwareClass::Display;
    }

    /// @brief Returns static panel geometry, format, and supported features.
    [[nodiscard]] virtual DisplayCapabilities capabilities() const noexcept = 0;

    /// @brief Sets the active display scan orientation.
    [[nodiscard]] virtual foundation::Status
    set_orientation(DisplayOrientation orientation) noexcept = 0;

    /// @brief Synchronously writes pixel_bytes into the specified display rectangle.
    [[nodiscard]] virtual foundation::Status
    present_rectangle(DisplayRectangle region,
                      std::span<const std::uint8_t> pixel_bytes) noexcept = 0;

    /// @brief Submits a non-blocking DMA write into region and invokes callback on completion.
    [[nodiscard]] virtual foundation::Status
    present_rectangle_async(DisplayRectangle region, std::span<const std::uint8_t> pixel_bytes,
                            DisplayPresentAsyncCallback callback,
                            void* callback_context) noexcept = 0;

    /// @brief Blocks until any in-flight async present completes or timeout expires.
    [[nodiscard]] virtual foundation::Status
    wait_present_complete(foundation::Duration timeout) noexcept = 0;

    /// @brief Configures hardware GRAM vertical ring-scroll bands.
    [[nodiscard]] virtual foundation::Status
    set_vertical_scroll_area(std::uint16_t top_fixed_lines, std::uint16_t scroll_area_lines,
                             std::uint16_t bottom_fixed_lines) noexcept = 0;

    /// @brief Sets the starting GRAM line for hardware vertical ring scrolling.
    [[nodiscard]] virtual foundation::Status
    set_vertical_scroll_offset(std::uint16_t scroll_start_line) noexcept = 0;

    /// @brief Configures the tearing-effect (TE) VSync signaling mode.
    [[nodiscard]] virtual foundation::Status
    configure_tearing_effect(DisplayTearingEffectMode mode) noexcept = 0;

    /// @brief Waits for the next vertical blanking / TE edge up to timeout.
    [[nodiscard]] virtual foundation::Status
    wait_for_vsync(foundation::Duration timeout) noexcept = 0;

    /// @brief Selects a gamma curve preset for optical tuning.
    [[nodiscard]] virtual foundation::Status
    set_gamma_preset(DisplayGammaPreset preset) noexcept = 0;

    /// @brief Enables or disables panel color inversion.
    [[nodiscard]] virtual foundation::Status set_color_inversion(bool inverted) noexcept = 0;

    /// @brief Sets backlight brightness in parts per thousand (0 = off, 1000 = full).
    [[nodiscard]] virtual foundation::Status
    set_backlight_permille(std::uint16_t permille) noexcept = 0;

    /// @brief Returns the active backlight brightness in parts per thousand.
    [[nodiscard]] virtual std::uint16_t backlight_permille() const noexcept = 0;

    /// @brief Blanks or unblanks display output without altering framebuffer contents.
    [[nodiscard]] virtual foundation::Status set_blanked(bool blanked) noexcept = 0;

    /// @brief Reads back GRAM pixels as packed RGB888 triples (3 bytes per pixel).
    [[nodiscard]] virtual foundation::Status
    read_gram_rectangle(DisplayRectangle region,
                        std::span<std::uint8_t> out_rgb888_bytes) noexcept = 0;

    /// @brief Queries panel ID and status registers to verify bus communication health.
    [[nodiscard]] virtual foundation::Expected<DisplaySelfTestDiagnostics>
    run_self_test() noexcept = 0;
};

} // namespace gbx::hardware::abstract
