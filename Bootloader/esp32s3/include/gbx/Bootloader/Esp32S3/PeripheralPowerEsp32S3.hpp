/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   PeripheralPowerEsp32S3.hpp
 *
 * Low-power peripheral controller for GNSS (UART1 UBX backup), capacitive
 * touch (GT911 I2C sleep), and LoRa transceiver SPI power modes. Zero heap
 * allocation; single-threaded bootloader/power-management context assumed.
 */

#pragma once

#include <array>

#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

/// Power states supported by the attached LoRa radio front-end.
enum class LoraHardwarePowerMode : u8
{
    ColdSleep = 0U,
    WarmSleep = 1U,
    RxDutyCycle = 2U,
    PowerSaveRx = 3U,
    BoostedRx = 4U,
};

/// Coordinates sleep/backup transitions for auxiliary board peripherals.
class PeripheralPowerEsp32S3 final
{
public:
    constexpr PeripheralPowerEsp32S3() noexcept = default;

    /// Builds a checksummed UBX-RXM-PMREQ backup-mode command frame for GNSS.
    [[nodiscard]] static constexpr std::array<u8, 16> BuildUbxRxmPmreqBackup() noexcept
    {
        std::array<u8, 16> frame = {
            0xB5U, 0x62U, 0x02U, 0x41U, 0x08U, 0x00U, 0x00U, 0x00U,
            0x00U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
        };
        u8 ckA = 0;
        u8 ckB = 0;
        for (usize i = 2; i <= 13; ++i)
        {
            ckA = static_cast<u8>(ckA + frame[i]);
            ckB = static_cast<u8>(ckB + ckA);
        }
        frame[14] = ckA;
        frame[15] = ckB;
        return frame;
    }

    /// Returns the 3-byte GT911 register write sequence to enter sleep mode.
    [[nodiscard]] static constexpr std::array<u8, 3> BuildGt911SleepCommand() noexcept
    {
        return {0x80U, 0x40U, 0x05U};
    }

    /// Places the GNSS module into backup mode or wakes it via UART1 TX activity.
    [[nodiscard]] bool SetGpsBackupMode(bool backup) noexcept;
    /// Sends GT911 sleep over I2C0 or pulses the touch IRQ line to wake it.
    void SetTouchSleep(bool sleep) noexcept;
    /// Transitions the LoRa transceiver over SPI2 into the requested power mode.
    [[nodiscard]] bool ConfigureLoraPowerMode(LoraHardwarePowerMode mode) noexcept;

    [[nodiscard]] bool IsGpsInBackup() const noexcept { return m_gpsInBackup; }
    [[nodiscard]] bool IsTouchSleeping() const noexcept { return m_touchSleeping; }
    [[nodiscard]] LoraHardwarePowerMode LoraPowerMode() const noexcept { return m_loraMode; }

    /// Clears cached host-side power state tracking flags (used by host tests).
    void ResetHostState() noexcept
    {
        m_gpsInBackup = false;
        m_touchSleeping = false;
        m_loraMode = LoraHardwarePowerMode::ColdSleep;
    }

private:
    static bool InitUart1GnssTx() noexcept;
    static bool WriteUart1Bytes(const u8* data, usize len) noexcept;
    static bool WaitUart1TxIdle() noexcept;
    static bool WaitLoraBusy() noexcept;
    static bool SendLoraSpiCommand(const u8* data, usize len) noexcept;

    bool m_gpsInBackup{false};
    bool m_touchSleeping{false};
    LoraHardwarePowerMode m_loraMode{LoraHardwarePowerMode::ColdSleep};
};

} // namespace gbx::bootloader::esp32s3
