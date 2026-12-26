/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Devices (Board Profile)
 * Module: GbxDeviceLilygoTDeckStandard
 * File:   TDeckStandardBoardProfile.cpp
 *
 * Implementation of the immutable LilyGO T-Deck (Standard) board profile,
 * wake-pin polarity descriptor, and CRC-32-checked binary hardware summary.
 */

#include "gbx/Devices/LilygoTDeckStandard/TDeckStandardBoardProfile.hpp"

#include <array>

#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::devices::lilygo_tdeck_standard
{

namespace
{

constexpr TDeckStandardPinTable kPins{};
constexpr TDeckStandardCapabilities kCapabilities{};
constexpr std::uint32_t kBoardMagic = 0x54444B53U; // ASCII "TDKS" magic tag.

} // namespace

std::string_view TDeckStandardBoardProfile::BoardName() noexcept
{
    return "LilyGO T-Deck (Standard)";
}

std::string_view TDeckStandardBoardProfile::BoardRevision() noexcept
{
    return "Std-v1";
}

const TDeckStandardPinTable& TDeckStandardBoardProfile::Pins() noexcept
{
    return kPins;
}

const TDeckStandardCapabilities& TDeckStandardBoardProfile::Capabilities() noexcept
{
    return kCapabilities;
}

hardware::controllers::WakePinMapping TDeckStandardBoardProfile::BuildWakePinMapping() noexcept
{
    hardware::controllers::WakePinMapping map{};
    map.radioDio1Gpio = kPins.loraDio1IrqGpio;
    map.keyboardIrqGpio = kUnmappedGpio; // I2C keyboard has no dedicated wake IRQ line.
    map.trackballClickGpio = kPins.trackballClickGpio;
    map.touchIrqGpio = kPins.touchIrqGpio;
    // SX1262 DIO1 asserts active-high; button and GT911 INT assert active-low.
    map.radioDio1ActiveHigh = true;
    map.keyboardIrqActiveHigh = false;
    map.trackballClickActiveHigh = false;
    map.touchIrqActiveHigh = false;
    return map;
}

foundation::Expected<std::size_t>
TDeckStandardBoardProfile::EncodeSummary(std::span<std::uint8_t> destination) noexcept
{
    if (destination.size() < kEncodedSummaryBytes)
    {
        return foundation::Status{foundation::StatusCode::BufferTooSmall};
    }

    // Encode deterministic little-endian summary fields for boot telemetry and CRC checks.
    foundation::BinaryWriter writer{destination};
    const bool ok = writer.WriteU32(kBoardMagic).is_ok() &&
                    writer.WriteU32(kProfileSchemaVersion).is_ok() &&
                    writer.WriteU16(kCapabilities.displayWidthPx).is_ok() &&
                    writer.WriteU16(kCapabilities.displayHeightPx).is_ok() &&
                    writer.WriteU8(kCapabilities.internalFlashMegabytes).is_ok() &&
                    writer.WriteU8(kCapabilities.externalPsramMegabytes).is_ok() &&
                    writer.WriteU16(kCapabilities.nominalBatteryMah).is_ok() &&
                    writer.WriteU8(kCapabilities.hasGnssReceiver ? 1U : 0U).is_ok() &&
                    writer.WriteU8(kCapabilities.hasIntegratedBattery ? 1U : 0U).is_ok() &&
                    writer.WriteU8(kPins.loraDio1IrqGpio).is_ok() &&
                    writer.WriteU8(kPins.trackballClickGpio).is_ok() &&
                    writer.WriteU8(kPins.gnssUartRxGpio).is_ok() &&
                    writer.WriteU8(kPins.gnssUartTxGpio).is_ok() &&
                    writer.WriteU8(kPins.batteryAdcGpio).is_ok() &&
                    writer.WriteU8(kCapabilities.keyboardKeyCount).is_ok();
    if (!ok)
    {
        return writer.GetStatus();
    }
    return writer.BytesWritten();
}

foundation::Expected<std::uint32_t> TDeckStandardBoardProfile::ComputeSummaryCrc32() noexcept
{
    std::array<std::uint8_t, kEncodedSummaryBytes> buffer{};
    const auto bytesOrErr = EncodeSummary(buffer);
    if (!bytesOrErr.has_value())
    {
        return bytesOrErr.error();
    }
    return foundation::Crc32::Compute(std::span<const std::uint8_t>{buffer.data(), *bytesOrErr});
}

} // namespace gbx::devices::lilygo_tdeck_standard
