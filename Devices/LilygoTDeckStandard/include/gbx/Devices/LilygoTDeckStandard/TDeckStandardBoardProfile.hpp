/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Devices (Board Profile)
 * Module: GbxDeviceLilygoTDeckStandard
 * File:   TDeckStandardBoardProfile.hpp
 *
 * Immutable GPIO pin table, peripheral capability flags, wake-pin mapping, and
 * CRC-protected binary summary encoder for the LilyGO T-Deck (Standard) board
 * revision (no onboard GNSS receiver or factory-fitted battery).
 *
 * Invariants:
 *   - All pin/capability descriptors are `constexpr`/static with zero heap usage.
 *   - `kUnmappedGpio` (`0xFF`) marks signals absent on the Standard revision.
 *
 * Concurrency:
 *   - Pure read-only static accessors; inherently reentrant and ISR-safe.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Hardware/Controllers/WakeSourceCoordinator.hpp"

namespace gbx::devices::lilygo_tdeck_standard
{

/// @brief Static GPIO wiring table for LilyGO T-Deck (Standard) without onboard GNSS.
struct TDeckStandardPinTable
{
    std::uint8_t peripheralPowerOnGpio{10U}; ///< Shared peripheral 3.3V rail enable latch.
    std::uint8_t spiSckGpio{40U};            ///< Shared SPI2 clock (Display/SD/LoRa).
    std::uint8_t spiMosiGpio{41U};           ///< Shared SPI2 MOSI.
    std::uint8_t spiMisoGpio{38U};           ///< Shared SPI2 MISO.
    std::uint8_t displayCsGpio{12U};         ///< ST7789 chip select (active low).
    std::uint8_t displayDcGpio{11U};         ///< ST7789 data/command select.
    std::uint8_t displayBacklightGpio{42U};  ///< Display backlight PWM output.
    std::uint8_t microSdCsGpio{39U};         ///< MicroSD card SPI chip select.
    std::uint8_t loraCsGpio{9U};             ///< SX1262 LoRa SPI chip select.
    std::uint8_t loraBusyGpio{13U};          ///< SX1262 BUSY handshake input.
    std::uint8_t loraResetGpio{17U};         ///< SX1262 hardware reset output.
    std::uint8_t loraDio1IrqGpio{45U};       ///< SX1262 DIO1 interrupt / wake input.
    std::uint8_t i2cSdaGpio{18U};            ///< Shared I2C0 data (keyboard/touch).
    std::uint8_t i2cSclGpio{8U};             ///< Shared I2C0 clock.
    std::uint8_t touchIrqGpio{16U};          ///< GT911 capacitive touch interrupt.
    std::uint8_t trackballUpGpio{3U};        ///< Trackball Hall pulse: Up.
    std::uint8_t trackballDownGpio{15U};     ///< Trackball Hall pulse: Down.
    std::uint8_t trackballLeftGpio{1U};      ///< Trackball Hall pulse: Left.
    std::uint8_t trackballRightGpio{2U};     ///< Trackball Hall pulse: Right.
    std::uint8_t trackballClickGpio{0U};     ///< Trackball center click / boot strap.
    std::uint8_t gnssUartRxGpio{0xFFU};      ///< Unmapped (no onboard GNSS module).
    std::uint8_t gnssUartTxGpio{0xFFU};      ///< Unmapped (no onboard GNSS module).
    std::uint8_t i2sBclkGpio{7U};            ///< I2S audio bit clock output.
    std::uint8_t i2sLrclkGpio{5U};           ///< I2S audio word select / LRCLK.
    std::uint8_t i2sDoutGpio{6U};            ///< I2S audio serial data output.
    std::uint8_t batteryAdcGpio{4U};         ///< Battery voltage divider ADC input.
};

/// @brief Hardware peripheral capability descriptor for LilyGO T-Deck (Standard).
struct TDeckStandardCapabilities
{
    std::uint16_t displayWidthPx{320U};       ///< Native horizontal resolution in pixels.
    std::uint16_t displayHeightPx{240U};      ///< Native vertical resolution in pixels.
    std::uint8_t internalFlashMegabytes{16U}; ///< On-module SPI Flash size in MiB.
    std::uint8_t externalPsramMegabytes{8U};  ///< On-module OPI PSRAM size in MiB.
    std::uint8_t keyboardKeyCount{35U};       ///< Physical QWERTY matrix key count.
    std::uint8_t maxTouchContacts{5U};        ///< Max simultaneous touch contacts.
    std::uint16_t nominalBatteryMah{0U};      ///< No factory-installed internal battery.
    bool hasSt7789Display{true};              ///< Panel is ST7789 IPS RGB565.
    bool hasGt911Touch{true};                 ///< Capacitive touch controller present.
    bool hasQwertyKeyboard{true};             ///< Integrated I2C keyboard present.
    bool hasHallTrackball{true};              ///< 4-way Hall trackball + click present.
    bool hasSx1262Lora{true};                 ///< SX1262 sub-GHz LoRa radio present.
    bool hasMicroSdSlot{true};                ///< MicroSD card slot present.
    bool hasI2sAudio{true};                   ///< I2S speaker amplifier present.
    bool hasGnssReceiver{false};              ///< No onboard GNSS receiver fitted.
    bool hasIntegratedBattery{false};         ///< No integrated LiPo fitted at factory.
    bool hasBatteryAdcMonitor{true};          ///< Battery divider wired to ADC GPIO.
};

/// @brief Zero-heap static board profile provider for LilyGO T-Deck (Standard).
class TDeckStandardBoardProfile
{
public:
    static constexpr std::uint32_t kProfileSchemaVersion = 1U;
    static constexpr std::uint8_t kUnmappedGpio = 0xFFU;
    static constexpr std::uint8_t kKeyboardI2cAddress = 0x55U;
    static constexpr std::uint8_t kTouchI2cAddress = 0x5DU;
    static constexpr std::size_t kEncodedSummaryBytes = 40U;

    /// @brief Returns the human-readable board marketing name.
    [[nodiscard]] static std::string_view BoardName() noexcept;

    /// @brief Returns the compact board revision tag.
    [[nodiscard]] static std::string_view BoardRevision() noexcept;

    /// @brief Returns the immutable GPIO pin table for this board.
    [[nodiscard]] static const TDeckStandardPinTable& Pins() noexcept;

    /// @brief Returns the immutable peripheral capability flags for this board.
    [[nodiscard]] static const TDeckStandardCapabilities& Capabilities() noexcept;

    /// @brief Builds the GPIO wake-source polarity mapping for `WakeSourceCoordinator`.
    [[nodiscard]] static hardware::controllers::WakePinMapping BuildWakePinMapping() noexcept;

    /// @brief Serializes a compact little-endian hardware summary into `destination`.
    /// @return Number of bytes written, or `StatusCode::BufferTooSmall`.
    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeSummary(std::span<std::uint8_t> destination) noexcept;

    /// @brief Computes IEEE CRC-32 over the encoded board summary for boot diagnostics.
    [[nodiscard]] static foundation::Expected<std::uint32_t> ComputeSummaryCrc32() noexcept;
};

} // namespace gbx::devices::lilygo_tdeck_standard
