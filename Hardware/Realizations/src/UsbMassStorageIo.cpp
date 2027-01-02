/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   UsbMassStorageIo.cpp
 *
 * USB Mass Storage BOT data-phase sector streaming (`ReadDataIn`, `WriteDataOut`,
 * `READ(10)`, `WRITE(10)`, and CSW completion) decoupled from SCSI control commands.
 */

#include "gbx/Hardware/Realizations/UsbMassStorageBot.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::hardware::realizations
{
namespace
{

constexpr std::uint8_t kSenseNotReady = 0x02U;
constexpr std::uint8_t kSenseIllegalRequest = 0x05U;
constexpr std::uint8_t kSenseDataProtect = 0x07U;
constexpr std::uint8_t kAscLbaOutOfRange = 0x21U;
constexpr std::uint8_t kAscWriteProtected = 0x27U;
constexpr std::uint8_t kAscMediaNotPresent = 0x3AU;
constexpr std::size_t kSectorSize = 512U;

} // namespace

foundation::Status UsbMassStorageBot::SyncMedia(bool eject) noexcept
{
    if (!MediaReady() || !m_device->flush().is_ok())
    {
        SetSense(kSenseNotReady, kAscMediaNotPresent, 0U);
        FinishCommand(UsbBotConstants::kCswStatusFailed, m_expectedLen);
    }
    else
    {
        m_hostEjected = eject;
        FinishCommand(UsbBotConstants::kCswStatusPassed, 0U);
    }
    return foundation::Status::ok();
}

bool UsbMassStorageBot::CheckLbaRange(std::uint64_t lba, std::uint32_t count) const noexcept
{
    if (m_device == nullptr || count == 0U)
    {
        return false;
    }
    const auto geom = m_device->geometry();
    if (geom.block_size_bytes != kSectorSize || lba >= geom.total_blocks)
    {
        return false;
    }
    return static_cast<std::uint64_t>(count) <= (geom.total_blocks - lba);
}

foundation::Status UsbMassStorageBot::LoadNextReadSector() noexcept
{
    if (!MediaReady() || m_bounce.size() < kSectorSize)
    {
        return foundation::StatusCode::InvalidState;
    }
    const foundation::Status st = m_device->read_blocks(m_streamLba, 1U, m_bounce);
    if (!st.is_ok())
    {
        SetSense(kSenseNotReady, kAscMediaNotPresent, 0U);
        return st;
    }
    m_sectorOffset = 0U;
    return foundation::Status::ok();
}

foundation::Status UsbMassStorageBot::HandleRead10(const UsbBotCbw& cbw) noexcept
{
    const std::uint64_t lba = foundation::read_big_endian_u32(cbw.cb.data() + 2U);
    const std::uint32_t count = foundation::read_big_endian_u16(cbw.cb.data() + 7U);
    if (!MediaReady())
    {
        SetSense(kSenseNotReady, kAscMediaNotPresent, 0U);
        FinishCommand(UsbBotConstants::kCswStatusFailed, m_expectedLen);
        return foundation::Status::ok();
    }
    if (!CheckLbaRange(lba, count))
    {
        SetSense(kSenseIllegalRequest, kAscLbaOutOfRange, 0U);
        FinishCommand(UsbBotConstants::kCswStatusFailed, m_expectedLen);
        return foundation::Status::ok();
    }
    m_streamLba = lba;
    m_streamBlocksLeft = count;
    m_useBlockStream = true;
    if (!LoadNextReadSector().is_ok())
    {
        FinishCommand(UsbBotConstants::kCswStatusFailed, m_expectedLen);
        return foundation::Status::ok();
    }
    m_phase = UsbMscPhase::DataInPending;
    ClearSense();
    return foundation::Status::ok();
}

foundation::Status UsbMassStorageBot::HandleWrite10(const UsbBotCbw& cbw) noexcept
{
    const std::uint64_t lba = foundation::read_big_endian_u32(cbw.cb.data() + 2U);
    const std::uint32_t count = foundation::read_big_endian_u16(cbw.cb.data() + 7U);
    if (!MediaReady())
    {
        SetSense(kSenseNotReady, kAscMediaNotPresent, 0U);
        FinishCommand(UsbBotConstants::kCswStatusFailed, m_expectedLen);
        return foundation::Status::ok();
    }
    if (m_readOnly || (m_device != nullptr && m_device->is_write_protected()))
    {
        SetSense(kSenseDataProtect, kAscWriteProtected, 0U);
        FinishCommand(UsbBotConstants::kCswStatusFailed, m_expectedLen);
        return foundation::Status::ok();
    }
    if (!CheckLbaRange(lba, count))
    {
        SetSense(kSenseIllegalRequest, kAscLbaOutOfRange, 0U);
        FinishCommand(UsbBotConstants::kCswStatusFailed, m_expectedLen);
        return foundation::Status::ok();
    }
    m_streamLba = lba;
    m_streamBlocksLeft = count;
    m_sectorOffset = 0U;
    m_useBlockStream = true;
    m_phase = UsbMscPhase::DataOutPending;
    ClearSense();
    return foundation::Status::ok();
}

foundation::Expected<std::size_t>
UsbMassStorageBot::ReadDataIn(std::span<std::uint8_t> outBytes) noexcept
{
    if (m_phase != UsbMscPhase::DataInPending)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    if (!m_useBlockStream)
    {
        const std::size_t avail = m_smallInLen - m_smallInOffset;
        const std::size_t n = outBytes.size() < avail ? outBytes.size() : avail;
        std::memcpy(outBytes.data(), m_smallInBuf.data() + m_smallInOffset, n);
        m_smallInOffset += n;
        m_dataResidue = (m_dataResidue > n) ? static_cast<std::uint32_t>(m_dataResidue - n) : 0U;
        if (m_smallInOffset >= m_smallInLen)
        {
            FinishCommand(UsbBotConstants::kCswStatusPassed, m_dataResidue);
        }
        return n;
    }

    std::size_t copied = 0U;
    while (copied < outBytes.size() && m_streamBlocksLeft > 0U)
    {
        const std::size_t avail = kSectorSize - m_sectorOffset;
        const std::size_t chunk =
            (outBytes.size() - copied) < avail ? (outBytes.size() - copied) : avail;
        std::memcpy(outBytes.data() + copied, m_bounce.data() + m_sectorOffset, chunk);
        m_sectorOffset += chunk;
        copied += chunk;
        m_dataResidue =
            (m_dataResidue > chunk) ? static_cast<std::uint32_t>(m_dataResidue - chunk) : 0U;
        if (m_sectorOffset == kSectorSize)
        {
            m_blocksRead += 1ULL;
            m_streamLba += 1ULL;
            m_streamBlocksLeft -= 1U;
            if (m_streamBlocksLeft > 0U && !LoadNextReadSector().is_ok())
            {
                FinishCommand(UsbBotConstants::kCswStatusFailed, m_dataResidue);
                return copied;
            }
        }
    }
    if (m_streamBlocksLeft == 0U)
    {
        FinishCommand(UsbBotConstants::kCswStatusPassed, m_dataResidue);
    }
    return copied;
}

foundation::Expected<std::size_t>
UsbMassStorageBot::WriteDataOut(std::span<const std::uint8_t> inBytes) noexcept
{
    if (m_phase != UsbMscPhase::DataOutPending)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    std::size_t consumed = 0U;
    while (consumed < inBytes.size() && m_streamBlocksLeft > 0U)
    {
        const std::size_t need = kSectorSize - m_sectorOffset;
        const std::size_t chunk =
            (inBytes.size() - consumed) < need ? (inBytes.size() - consumed) : need;
        std::memcpy(m_bounce.data() + m_sectorOffset, inBytes.data() + consumed, chunk);
        m_sectorOffset += chunk;
        consumed += chunk;
        m_dataResidue =
            (m_dataResidue > chunk) ? static_cast<std::uint32_t>(m_dataResidue - chunk) : 0U;
        if (m_sectorOffset == kSectorSize)
        {
            if (!MediaReady() || !m_device->write_blocks(m_streamLba, 1U, m_bounce).is_ok())
            {
                SetSense(kSenseNotReady, kAscMediaNotPresent, 0U);
                FinishCommand(UsbBotConstants::kCswStatusFailed, m_dataResidue);
                return consumed;
            }
            m_blocksWritten += 1ULL;
            m_streamLba += 1ULL;
            m_streamBlocksLeft -= 1U;
            m_sectorOffset = 0U;
        }
    }
    if (m_streamBlocksLeft == 0U)
    {
        FinishCommand(UsbBotConstants::kCswStatusPassed, m_dataResidue);
    }
    return consumed;
}

foundation::Status
UsbMassStorageBot::BuildCsw(std::span<std::uint8_t, UsbBotConstants::kCswSize> out) noexcept
{
    if (m_phase != UsbMscPhase::StatusPending)
    {
        return foundation::StatusCode::InvalidState;
    }
    EncodeCsw(m_activeTag, m_dataResidue, m_cswStatus, out);
    m_phase = UsbMscPhase::CommandIdle;
    return foundation::Status::ok();
}

} // namespace gbx::hardware::realizations
