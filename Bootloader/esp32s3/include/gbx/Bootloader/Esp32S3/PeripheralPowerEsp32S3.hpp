#pragma once

#include <array>

#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

enum class LoraHardwarePowerMode : u8
{
    ColdSleep = 0U,
    WarmSleep = 1U,
    RxDutyCycle = 2U,
    PowerSaveRx = 3U,
    BoostedRx = 4U,
};

class PeripheralPowerEsp32S3 final
{
public:
    constexpr PeripheralPowerEsp32S3() noexcept = default;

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

    [[nodiscard]] static constexpr std::array<u8, 3> BuildGt911SleepCommand() noexcept
    {
        return {0x80U, 0x40U, 0x05U};
    }

    void SetGpsBackupMode(bool backup) noexcept;
    void SetTouchSleep(bool sleep) noexcept;
    void ConfigureLoraPowerMode(LoraHardwarePowerMode mode) noexcept;

    [[nodiscard]] bool IsGpsInBackup() const noexcept { return m_gpsInBackup; }
    [[nodiscard]] bool IsTouchSleeping() const noexcept { return m_touchSleeping; }
    [[nodiscard]] LoraHardwarePowerMode LoraPowerMode() const noexcept { return m_loraMode; }

    void ResetHostState() noexcept
    {
        m_gpsInBackup = false;
        m_touchSleeping = false;
        m_loraMode = LoraHardwarePowerMode::ColdSleep;
    }

private:
    static void InitUart1GnssTx() noexcept;
    static void WriteUart1Bytes(const u8* data, usize len) noexcept;
    static void WaitUart1TxIdle() noexcept;
    static void WaitLoraBusy() noexcept;
    static void SendLoraSpiCommand(const u8* data, usize len) noexcept;

    bool m_gpsInBackup{false};
    bool m_touchSleeping{false};
    LoraHardwarePowerMode m_loraMode{LoraHardwarePowerMode::ColdSleep};
};

} // namespace gbx::bootloader::esp32s3
