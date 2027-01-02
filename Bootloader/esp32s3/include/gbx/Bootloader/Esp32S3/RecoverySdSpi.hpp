/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0, ESP32-S3)
 * Module: GbxBootloaderEsp32S3Drivers
 * File:   RecoverySdSpi.hpp
 *
 * Self-contained bare-metal SPI2 microSD SDHC/SDXC block driver for standalone
 * Recovery (`InstallSdUpdate` and `RescueMassStorage`). Zero dependency on
 * `GbxHardwareRealizations` so `gbx_recovery.elf` stays completely isolated.
 *
 * Invariants:
 *   - Deasserts ST7789 (`CS=12`) and SX1262 (`CS=9`) before asserting SD (`CS=39`).
 *   - Clocks one dummy `0xFF` byte after releasing SD CS to tristate `MISO=38`.
 */

#pragma once

#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/UsbMscBotProtocol.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::bootloader::esp32s3
{

/// @brief Minimal standalone SPI2 microSD block driver implementing `IMassStorageBlockDevice`.
class RecoverySdSpi final : public IMassStorageBlockDevice
{
public:
    RecoverySdSpi() noexcept = default;

    /// @brief Initializes microSD in SPI mode (400 kHz CMD0/CMD8/ACMD41/CMD58 -> 20 MHz data).
    [[nodiscard]] foundation::Status Init() noexcept;

    [[nodiscard]] bool IsReady() const noexcept override { return m_ready; }
    [[nodiscard]] u32 SectorCount() const noexcept override { return m_sectorCount; }
    [[nodiscard]] foundation::Status ReadSectors(u32 lba, u32 count, u8* dst) noexcept override;
    [[nodiscard]] foundation::Status WriteSectors(u32 lba, u32 count,
                                                  const u8* src) noexcept override;

private:
    void SetClockSlow(bool slow) noexcept;
    void Select(bool active) noexcept;
    [[nodiscard]] u8 TransferByte(u8 txByte) noexcept;
    [[nodiscard]] u8 SendCmd(u8 cmd, u32 arg, u8 crc) noexcept;
    [[nodiscard]] bool WaitToken(u8 expected, u32 timeoutLoops) noexcept;
    [[nodiscard]] u32 ReadSectorCount() noexcept;

    u32 m_sectorCount{0U};
    bool m_sdhc{false};
    bool m_ready{false};
    bool m_timedOut{false};
};

} // namespace gbx::bootloader::esp32s3
