/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Devices
 * Module: GbxDeviceLilygoTDeckPlus
 * File:   LilygoTDeckPlusDevice.hpp
 *
 * Board assembly for the LilyGO T-Deck Plus variant, combining
 * EspressifEsp32S3Realization with the board-localized GPIO map and full
 * peripheral inventory including GNSS. Zero heap allocation.
 */
#pragma once

#include <cstdint>

#include "gbx/Devices/DeviceVariant.hpp"
#include "gbx/Hardware/Controllers/Buses/Spi4WireDisplayBus.hpp"
#include "gbx/Hardware/Controllers/Navigation/UbloxGnssController.hpp"
#include "gbx/Hardware/Controllers/Storage/SdSpiBlockController.hpp"
#include "gbx/Hardware/Realizations/Display/Ips28_320x240_St7789Display.hpp"
#include "gbx/Hardware/Realizations/Input/TDeckInputRealizations.hpp"
#include "gbx/Hardware/Realizations/Radio/Sx1262TcxoRfModule.hpp"
#include "gbx/Kernel/Architecture/Realizations/EspressifEsp32S3/EspressifEsp32S3Realization.hpp"

namespace gbx::devices::lilygo_tdeck_plus
{

/// @brief Localized GPIO pin assignment for the LilyGO T-Deck Plus PCB.
struct TDeckPlusPinAssignment
{
    static constexpr std::uint8_t kPeripheralPowerOnGpio = 10;
    static constexpr std::uint8_t kSpiSckGpio = 40;
    static constexpr std::uint8_t kSpiMosiGpio = 41;
    static constexpr std::uint8_t kSpiMisoGpio = 38;
    static constexpr std::uint8_t kDisplayCsGpio = 12;
    static constexpr std::uint8_t kDisplayDcGpio = 11;
    static constexpr std::uint8_t kDisplayBacklightGpio = 42;
    static constexpr std::uint8_t kMicroSdCsGpio = 39;
    static constexpr std::uint8_t kLoraCsGpio = 9;
    static constexpr std::uint8_t kLoraBusyGpio = 13;
    static constexpr std::uint8_t kLoraResetGpio = 17;
    static constexpr std::uint8_t kLoraDio1IrqGpio = 45;
    static constexpr std::uint8_t kI2cSdaGpio = 18;
    static constexpr std::uint8_t kI2cSclGpio = 8;
    static constexpr std::uint8_t kTouchIrqGpio = 16;
    static constexpr std::uint8_t kTrackballUpGpio = 3;
    static constexpr std::uint8_t kTrackballDownGpio = 15;
    static constexpr std::uint8_t kTrackballLeftGpio = 1;
    static constexpr std::uint8_t kTrackballRightGpio = 2;
    static constexpr std::uint8_t kTrackballClickGpio = 0;
    static constexpr std::uint8_t kGnssUartRxGpio = 44;
    static constexpr std::uint8_t kGnssUartTxGpio = 43;
    static constexpr std::uint8_t kI2sBclkGpio = 7;
    static constexpr std::uint8_t kI2sLrclkGpio = 5;
    static constexpr std::uint8_t kI2sDoutGpio = 6;
    static constexpr std::uint8_t kBatteryAdcGpio = 4;
};

/// @brief LilyGO T-Deck Plus device variant with ESP32-S3 SoC and GNSS receiver.
class LilygoTDeckPlusDevice final : public IDeviceVariant
{
public:
    /// @brief Returns the human-readable board name.
    [[nodiscard]] std::string_view device_name() const noexcept override
    {
        return "LilyGO T-Deck Plus";
    }

    /// @brief Returns the board revision identifier.
    [[nodiscard]] std::string_view device_revision() const noexcept override { return "Plus-v1"; }

    /// @brief Returns the ESP32-S3 architecture realization.
    [[nodiscard]] kernel::architecture::IArchitectureRealization&
    architecture_realization() noexcept override
    {
        return soc_;
    }

    /// @brief Returns the mutable hardware inventory populated by initialize_board().
    [[nodiscard]] HardwareInventory& hardware_inventory() noexcept override { return inventory_; }

    /// @brief Returns the read-only hardware inventory.
    [[nodiscard]] const HardwareInventory& hardware_inventory() const noexcept override
    {
        return inventory_;
    }

    /// @brief Latches peripheral power, configures buses, and populates the inventory.
    [[nodiscard]] foundation::Status initialize_board() noexcept override;

private:
    kernel::architecture::realizations::esp32s3::EspressifEsp32S3Realization soc_{};
    HardwareInventory inventory_{};
};

} // namespace gbx::devices::lilygo_tdeck_plus
