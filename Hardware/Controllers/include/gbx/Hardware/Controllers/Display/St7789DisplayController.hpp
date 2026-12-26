/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Controllers
 * Module: GbxHardwareControllers
 * File:   St7789DisplayController.hpp
 *
 * Sitronix ST7789V/V2 display controller over abstract IDisplayCommandBus.
 * Manages silicon initialization, porch/voltage tuning, MADCTL orientation,
 * gamma tables, TE VSync, GRAM scrolling, async window writes, and readback.
 * Zero heap allocation; board-pin independent.
 */
#pragma once

#include <array>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Hardware/Abstract/Buses.hpp"
#include "gbx/Hardware/Abstract/DisplayDevice.hpp"

namespace gbx::hardware::controllers
{

/// @brief Canonical Sitronix ST7789V / ST7789V2 silicon command opcodes.
enum class St7789Command : std::uint8_t
{
    Nop = 0x00,
    SoftwareReset = 0x01,
    ReadDisplayId = 0x04,
    ReadDisplayStatus = 0x09,
    ReadDisplayPowerMode = 0x0A,
    ReadDisplayMadctl = 0x0B,
    ReadDisplayPixelFormat = 0x0C,
    SleepIn = 0x10,
    SleepOut = 0x11,
    PartialModeOn = 0x12,
    NormalDisplayModeOn = 0x13,
    InversionOff = 0x20,
    InversionOn = 0x21,
    GammaSet = 0x26,
    DisplayOff = 0x28,
    DisplayOn = 0x29,
    ColumnAddressSet = 0x2A,
    RowAddressSet = 0x2B,
    MemoryWrite = 0x2C,
    MemoryRead = 0x2E,
    PartialArea = 0x30,
    VerticalScrollingDefinition = 0x33,
    TearingEffectLineOff = 0x34,
    TearingEffectLineOn = 0x35,
    MemoryDataAccessControl = 0x36,
    VerticalScrollingStartAddress = 0x37,
    IdleModeOff = 0x38,
    IdleModeOn = 0x39,
    InterfacePixelFormat = 0x3A,
    MemoryWriteContinue = 0x3C,
    SetTearScanline = 0x44,
    RamControl = 0xB0,
    PorchSetting = 0xB2,
    GateControl = 0xB7,
    VcomSetting = 0xBB,
    LcmControl = 0xC0,
    VdvVrhCommandEnable = 0xC2,
    VrhSet = 0xC3,
    VdvSet = 0xC4,
    FrameRateControlInNormalMode = 0xC6,
    PowerControl1 = 0xD0,
    PositiveVoltageGammaControl = 0xE0,
    NegativeVoltageGammaControl = 0xE1,
};

// MADCTL register bitmasks.
inline constexpr std::uint8_t kSt7789MadctlMy = 1U << 7;
inline constexpr std::uint8_t kSt7789MadctlMx = 1U << 6;
inline constexpr std::uint8_t kSt7789MadctlMv = 1U << 5;
inline constexpr std::uint8_t kSt7789MadctlMl = 1U << 4;
inline constexpr std::uint8_t kSt7789MadctlBgr = 1U << 3;
inline constexpr std::uint8_t kSt7789MadctlMh = 1U << 2;

struct St7789TimingVoltageTuning
{
    std::uint8_t back_porch_lines{0x0CU};
    std::uint8_t front_porch_lines{0x0CU};
    std::uint8_t gate_control_vgh_vgl{0x35U};
    std::uint8_t vcom_level{0x19U};
    std::uint8_t vrh_gvdd_level{0x12U};
    std::uint8_t vdv_offset_level{0x20U};
    std::uint8_t frame_rate_divider_code{0x0FU}; // 0x0F = 60 Hz nominal refresh
    bool hardware_little_endian_rgb565{false};
};

struct St7789GammaCurvePair
{
    std::array<std::uint8_t, 14> positive_curve{};
    std::array<std::uint8_t, 14> negative_curve{};
};

// Panel-specific electrical/geometry configuration injected by a Concrete Display Realization
// (e.g. Ips28_320x240_St7789Display vs a 240x240 round ST7789 panel).
struct St7789PanelCharacteristics
{
    std::uint16_t native_width{240};
    std::uint16_t native_height{320};
    std::uint16_t column_offset{0};
    std::uint16_t row_offset{0};
    bool invert_colors_ips{true};
    bool bgr_subpixel_order{false};
    std::uint8_t base_madctl{0};
    St7789TimingVoltageTuning timing_and_power{};
};

/// @brief Sitronix ST7789V/V2 register-level controller operating over IDisplayCommandBus.
class St7789DisplayController
{
public:
    static constexpr std::uint16_t kGramTotalLines = 320;

    St7789DisplayController(abstract::IDisplayCommandBus& bus,
                            const St7789PanelCharacteristics& panel) noexcept
        : bus_(bus)
        , panel_(panel)
        , active_inversion_(panel.invert_colors_ips)
    {
    }

    [[nodiscard]] foundation::Status initialize_silicon() noexcept;
    [[nodiscard]] foundation::Status
    configure_porch_and_voltages(const St7789TimingVoltageTuning& tuning) noexcept;

    [[nodiscard]] foundation::Status set_sleep_mode(bool sleep_enabled) noexcept;
    [[nodiscard]] foundation::Status set_idle_eight_color_mode(bool idle_enabled) noexcept;
    [[nodiscard]] foundation::Status set_display_on(bool display_on) noexcept;
    [[nodiscard]] foundation::Status set_color_inversion(bool invert_enabled) noexcept;

    [[nodiscard]] foundation::Status
    configure_madctl(abstract::DisplayOrientation orientation) noexcept;

    // Gamma curve selection (built-in preset curves + arbitrary 14-point PVGAMCTRL/NVGAMCTRL
    // tables).
    [[nodiscard]] foundation::Status
    apply_gamma_preset(abstract::DisplayGammaPreset preset) noexcept;
    [[nodiscard]] foundation::Status
    apply_custom_gamma(const St7789GammaCurvePair& gamma_curves) noexcept;

    // Tearing-Effect (TE) pin VSync emission & scanline trigger.
    [[nodiscard]] foundation::Status
    configure_tearing_effect(abstract::DisplayTearingEffectMode mode,
                             std::uint16_t tear_scanline = 0) noexcept;

    // Hardware 320-line GRAM vertical ring scrolling (`VSCRDEF` 0x33 + `VSCRSADD` 0x37).
    // Note: On landscape 320x240 (`MV=1`), ST7789's 320-line GRAM axis corresponds to horizontal X
    // columns; on portrait 240x320 (`MV=0`), it scrolls vertical Y rows at zero bus bandwidth!
    [[nodiscard]] foundation::Status
    configure_vertical_scroll_area(std::uint16_t top_fixed_lines, std::uint16_t scroll_area_lines,
                                   std::uint16_t bottom_fixed_lines) noexcept;
    [[nodiscard]] foundation::Status
    set_vertical_scroll_offset(std::uint16_t scroll_start_line) noexcept;

    // Synchronous & Asynchronous GDMA window presentation (`CASET` + `RASET` + `RAMWR`).
    [[nodiscard]] foundation::Status set_address_window(abstract::DisplayRectangle window) noexcept;
    [[nodiscard]] foundation::Status
    write_window(abstract::DisplayRectangle window,
                 std::span<const std::uint8_t> rgb565_bytes) noexcept;
    [[nodiscard]] foundation::Status write_window_async(abstract::DisplayRectangle window,
                                                        std::span<const std::uint8_t> rgb565_bytes,
                                                        abstract::DisplayBusAsyncCallback callback,
                                                        void* callback_context) noexcept;
    [[nodiscard]] foundation::Status
    wait_async_write_complete(foundation::Duration timeout) noexcept;

    // GRAM readback (`RAMRD` 0x2E returns 18-bit/24-bit RGB888 triples after 1 dummy byte) and
    // silicon register self-test (`RDDID` 0x04, `RDDPM` 0x0A, `RDDMADCTL` 0x0B, `RDDCOLMOD` 0x0C).
    [[nodiscard]] foundation::Status
    read_window_rgb888(abstract::DisplayRectangle window,
                       std::span<std::uint8_t> out_rgb888_bytes) noexcept;
    [[nodiscard]] foundation::Expected<abstract::DisplaySelfTestDiagnostics>
    query_self_test_diagnostics() noexcept;

    [[nodiscard]] abstract::DisplayOrientation current_orientation() const noexcept
    {
        return orientation_;
    }
    [[nodiscard]] std::uint8_t active_madctl_byte() const noexcept { return active_madctl_; }

private:
    abstract::IDisplayCommandBus& bus_;
    St7789PanelCharacteristics panel_{};
    abstract::DisplayOrientation orientation_{abstract::DisplayOrientation::Landscape0};
    std::uint8_t active_madctl_{0};
    bool sleeping_{true};
    bool display_on_{false};
    bool active_inversion_{true};
};

} // namespace gbx::hardware::controllers
