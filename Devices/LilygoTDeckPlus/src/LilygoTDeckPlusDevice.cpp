/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Devices (Board Assembly)
 * Module: GbxDeviceLilygoTDeckPlus
 * File:   LilygoTDeckPlusDevice.cpp
 *
 * Implements `LilygoTDeckPlusDevice::initialize_board()`, validating the
 * immutable board profile CRC-32, wake-pin map, and ESP32-S3 SoC realization
 * descriptor without pulling bootloader code or allocating heap memory.
 */

#include "gbx/Devices/LilygoTDeckPlus/LilygoTDeckPlusDevice.hpp"

#include "gbx/Devices/LilygoTDeckPlus/TDeckPlusBoardProfile.hpp"

namespace gbx::devices::lilygo_tdeck_plus
{

foundation::Status LilygoTDeckPlusDevice::initialize_board() noexcept
{
    const auto crc = TDeckPlusBoardProfile::ComputeSummaryCrc32();
    if (!crc.has_value())
    {
        return crc.error();
    }
    const auto wakePins = TDeckPlusBoardProfile::BuildWakePinMapping();
    if (wakePins.radioDio1Gpio != TDeckPlusPinAssignment::kLoraDio1IrqGpio ||
        wakePins.trackballClickGpio != TDeckPlusPinAssignment::kTrackballClickGpio ||
        wakePins.touchIrqGpio != TDeckPlusPinAssignment::kTouchIrqGpio)
    {
        return foundation::StatusCode::HardwareFault;
    }
    if (soc_.soc_name().empty() || soc_.descriptor().core_count != 2U)
    {
        return foundation::StatusCode::HardwareFault;
    }
    return foundation::Status::ok();
}

} // namespace gbx::devices::lilygo_tdeck_plus
