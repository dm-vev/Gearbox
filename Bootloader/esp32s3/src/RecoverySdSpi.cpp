/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0, ESP32-S3)
 * Module: GbxBootloaderEsp32S3Drivers
 * File:   RecoverySdSpi.cpp
 *
 * Implementation of standalone SPI2 SDHC/SDXC block read/write for Recovery.
 */

#include "gbx/Bootloader/Esp32S3/RecoverySdSpi.hpp"

#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

[[nodiscard]] constexpr u32 MakeSpiClockDiv(u32 divPre, u32 cntN) noexcept
{
    const u32 h = (cntN + 1U) / 2U - 1U;
    return (divPre << regs::kSpiClkDivPreShift) | (cntN << regs::kSpiClkCntNShift) |
           (h << regs::kSpiClkCntHShift) | (cntN << regs::kSpiClkCntLShift);
}

} // namespace

void RecoverySdSpi::SetClockSlow(bool slow) noexcept
{
#if defined(__XTENSA__)
    // 400 kHz during card init (divPre=4, cntN=49 from 80 MHz) vs 20 MHz for data (divPre=0,
    // cntN=3).
    regs::WriteReg(regs::kSpi2ClockReg, slow ? MakeSpiClockDiv(4U, 49U) : MakeSpiClockDiv(0U, 3U));
    regs::WriteReg(regs::kSpi2ClkGateReg, regs::kSpiClkGateEn | regs::kSpiClkGateMstActive |
                                              regs::kSpiClkGateMstSelPll80M);
    regs::WriteReg(regs::kSpi2UserReg,
                   regs::kSpiUserUsrMosi | regs::kSpiUserUsrMiso | regs::kSpiUserDoutDin);
    regs::WriteReg(regs::kSpi2MiscReg, regs::kSpiMiscAllCsDis);
    regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUpdate);
    for (u32 i = 0U; i < 10000U && (regs::ReadReg(regs::kSpi2CmdReg) & regs::kSpiCmdUpdate) != 0U;
         ++i)
    {
    }
    m_timedOut |= (regs::ReadReg(regs::kSpi2CmdReg) & regs::kSpiCmdUpdate) != 0;
#else
    (void)slow;
#endif
}

u8 RecoverySdSpi::TransferByte(u8 txByte) noexcept
{
#if defined(__XTENSA__)
    if (m_timedOut)
        return 0xFF;
    regs::WriteReg(regs::kSpi2W0Reg, static_cast<u32>(txByte));
    regs::WriteReg(regs::kSpi2MsDlenReg, 7U);
    regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUpdate);
    for (u32 i = 0U; i < 10000U && (regs::ReadReg(regs::kSpi2CmdReg) & regs::kSpiCmdUpdate) != 0U;
         ++i)
    {
    }
    if ((regs::ReadReg(regs::kSpi2CmdReg) & regs::kSpiCmdUpdate) != 0)
    {
        m_timedOut = true;
        return 0xFF;
    }
    regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUsr);
    for (u32 i = 0U; i < 50000U && (regs::ReadReg(regs::kSpi2CmdReg) & regs::kSpiCmdUsr) != 0U; ++i)
    {
    }
    m_timedOut = (regs::ReadReg(regs::kSpi2CmdReg) & regs::kSpiCmdUsr) != 0;
    return static_cast<u8>(regs::ReadReg(regs::kSpi2W0Reg) & 0xFFU);
#else
    (void)txByte;
    return 0xFFU;
#endif
}

void RecoverySdSpi::Select(bool active) noexcept
{
    HardwareBringup& hw = HardwareBringup::Instance();
    if (active)
    {
        hw.WriteGpio(regs::kPinDisplayCs, true);
        hw.WriteGpio(regs::kPinLoraCs, true);
        hw.WriteGpio(regs::kPinMicroSdCs, false);
        (void)TransferByte(0xFFU);
    }
    else
    {
        hw.WriteGpio(regs::kPinMicroSdCs, true);
        // SD cards hold MISO driven until 8 extra clocks arrive after CS rises.
        (void)TransferByte(0xFFU);
    }
}

u8 RecoverySdSpi::SendCmd(u8 cmd, u32 arg, u8 crc) noexcept
{
    (void)TransferByte(static_cast<u8>(0x40U | cmd));
    (void)TransferByte(static_cast<u8>((arg >> 24U) & 0xFFU));
    (void)TransferByte(static_cast<u8>((arg >> 16U) & 0xFFU));
    (void)TransferByte(static_cast<u8>((arg >> 8U) & 0xFFU));
    (void)TransferByte(static_cast<u8>(arg & 0xFFU));
    (void)TransferByte(crc);
    for (int i = 0; i < 16; ++i)
    {
        const u8 r = TransferByte(0xFFU);
        if ((r & 0x80U) == 0U)
        {
            return r;
        }
    }
    return 0xFFU;
}

bool RecoverySdSpi::WaitToken(u8 expected, u32 timeoutLoops) noexcept
{
    for (u32 i = 0U; i < timeoutLoops; ++i)
    {
        const u8 b = TransferByte(0xFFU);
        if (b == expected)
        {
            return true;
        }
        if (b != 0xFFU)
        {
            return false;
        }
    }
    return false;
}

u32 RecoverySdSpi::ReadSectorCount() noexcept
{
    u8 csd[16]{};
    if (SendCmd(9U, 0U, 0xFFU) != 0x00U || !WaitToken(0xFEU, 50000U))
    {
        return 0U;
    }
    for (u8& byte : csd)
    {
        byte = TransferByte(0xFFU);
    }
    (void)TransferByte(0xFFU);
    (void)TransferByte(0xFFU);
    if ((csd[0] >> 6U) == 1U)
    {
        const u32 cSize = (static_cast<u32>(csd[7] & 0x3FU) << 16U) |
                          (static_cast<u32>(csd[8]) << 8U) | static_cast<u32>(csd[9]);
        return (cSize + 1U) * 1024U;
    }
    return 0U;
}

foundation::Status RecoverySdSpi::Init() noexcept
{
    m_timedOut = false;
    m_ready = false;
    m_sdhc = false;
    m_sectorCount = 0U;
    SetClockSlow(true);
    HardwareBringup& hw = HardwareBringup::Instance();
    hw.WriteGpio(regs::kPinDisplayCs, true);
    hw.WriteGpio(regs::kPinLoraCs, true);
    hw.WriteGpio(regs::kPinMicroSdCs, true);
    for (int i = 0; i < 10; ++i)
    {
        (void)TransferByte(0xFFU);
    }

    Select(true);
    const u8 r0 = SendCmd(0U, 0U, 0x95U);
    if (r0 != 0x01U)
    {
        Select(false);
        return foundation::StatusCode::NotFound;
    }

    const bool v2 = (SendCmd(8U, 0x000001AAU, 0x87U) == 0x01U);
    if (v2)
    {
        for (int i = 0; i < 4; ++i)
        {
            (void)TransferByte(0xFFU);
        }
    }

    bool ready = false;
    for (int tries = 0; tries < 200; ++tries)
    {
        hw.FeedWatchdog();
        (void)SendCmd(55U, 0U, 0x65U);
        if (SendCmd(41U, v2 ? 0x40000000U : 0U, 0x77U) == 0x00U)
        {
            ready = true;
            break;
        }
        hw.DelayUs(5000U);
    }
    if (!ready)
    {
        Select(false);
        return foundation::StatusCode::TimedOut;
    }

    if (v2 && SendCmd(58U, 0U, 0xFFU) == 0x00U)
    {
        const u8 ocr0 = TransferByte(0xFFU);
        (void)TransferByte(0xFFU);
        (void)TransferByte(0xFFU);
        (void)TransferByte(0xFFU);
        m_sdhc = (ocr0 & 0x40U) != 0U;
    }
    m_sectorCount = ReadSectorCount();
    Select(false);
    SetClockSlow(false);
    m_ready = !m_timedOut && m_sdhc && (m_sectorCount > 0U);
    return m_ready ? foundation::Status::ok()
                   : foundation::Status{foundation::StatusCode::HardwareFault};
}

foundation::Status RecoverySdSpi::ReadSectors(u32 lba, u32 count, u8* dst) noexcept
{
    if (!m_ready || dst == nullptr || lba >= m_sectorCount || count > (m_sectorCount - lba))
    {
        return foundation::StatusCode::InvalidArgument;
    }
    Select(true);
    for (u32 s = 0U; s < count; ++s)
    {
        const u32 addr = m_sdhc ? (lba + s) : ((lba + s) * kMscSectorBytes);
        if (SendCmd(17U, addr, 0xFFU) != 0x00U || !WaitToken(0xFEU, 50000U))
        {
            Select(false);
            return foundation::StatusCode::InputOutputError;
        }
        u8* out = dst + (static_cast<usize>(s) * kMscSectorBytes);
        for (u32 i = 0U; i < kMscSectorBytes; ++i)
        {
            out[i] = TransferByte(0xFFU);
        }
        (void)TransferByte(0xFFU);
        (void)TransferByte(0xFFU);
    }
    Select(false);
    if (m_timedOut)
        return foundation::StatusCode::TimedOut;
    return foundation::Status::ok();
}

foundation::Status RecoverySdSpi::WriteSectors(u32 lba, u32 count, const u8* src) noexcept
{
    if (!m_ready || src == nullptr || lba >= m_sectorCount || count > (m_sectorCount - lba))
    {
        return foundation::StatusCode::InvalidArgument;
    }
    Select(true);
    for (u32 s = 0U; s < count; ++s)
    {
        const u32 addr = m_sdhc ? (lba + s) : ((lba + s) * kMscSectorBytes);
        if (SendCmd(24U, addr, 0xFFU) != 0x00U)
        {
            Select(false);
            return foundation::StatusCode::InputOutputError;
        }
        (void)TransferByte(0xFEU);
        const u8* in = src + (static_cast<usize>(s) * kMscSectorBytes);
        for (u32 i = 0U; i < kMscSectorBytes; ++i)
        {
            (void)TransferByte(in[i]);
        }
        (void)TransferByte(0xFFU);
        (void)TransferByte(0xFFU);
        const u8 resp = TransferByte(0xFFU) & 0x1FU;
        if (resp != 0x05U)
        {
            Select(false);
            return foundation::StatusCode::InputOutputError;
        }
        u32 polls = 0;
        while (polls < 200000U && TransferByte(0xFFU) != 0xFFU)
        {
            if ((++polls & 1023U) == 0)
                HardwareBringup::Instance().FeedWatchdog();
        }
        if (polls == 200000U || m_timedOut)
        {
            Select(false);
            return foundation::StatusCode::TimedOut;
        }
    }
    Select(false);
    if (m_timedOut)
        return foundation::StatusCode::TimedOut;
    return foundation::Status::ok();
}

} // namespace gbx::bootloader::esp32s3
