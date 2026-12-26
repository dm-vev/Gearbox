/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0, ESP32-S3)
 * Module: GbxBootloaderEsp32S3Drivers
 * File:   UsbMscBotDevice.hpp
 *
 * Self-contained USB Mass Storage Class Bulk-Only Transport device reusing
 * ESP32-S3 ROM DWC2 `usb_dc_*` APIs (`RomApi.hpp`) to expose microSD over USB
 * in Recovery rescue mode. Zero dependency on `GbxHardwareRealizations`.
 */

#pragma once

#include <span>

#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/UsbMscBotProtocol.hpp"

namespace gbx::bootloader::esp32s3
{

/// @brief ROM DWC2 (`usb_dc_*`) USB Mass Storage BOT transport bound to `IMassStorageBlockDevice`.
class UsbMscBotDevice
{
public:
    static constexpr u8 kEpOutAddr = 0x01U;
    static constexpr u8 kEpInAddr = 0x81U;
    static constexpr u16 kBulkMps = 64U;

    /// @brief Constructs the MSC device over `blockDev` and caller-owned 512-byte sector buffer.
    UsbMscBotDevice(IMassStorageBlockDevice& blockDev,
                    std::span<u8, kMscSectorBytes> sectorBuffer) noexcept;

    /// @brief Configures ROM `usb_dc_*` callbacks, attaches USB-OTG PHY, and starts MSC mode.
    [[nodiscard]] bool Start() noexcept;

    /// @brief Polls ROM DWC2 interrupts and pumps `UsbMscBotEngine` IN/OUT transfers.
    void Poll() noexcept;

    /// @brief Detaches the USB-OTG MSC device cleanly.
    void Stop() noexcept;

    [[nodiscard]] bool IsActive() const noexcept { return m_active; }

private:
    UsbMscBotEngine m_engine;
    bool m_active{false};
};

} // namespace gbx::bootloader::esp32s3
