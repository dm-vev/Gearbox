/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   UsbMscBotProtocol.cpp
 *
 * Implementation of USB Mass Storage Class Bulk-Only Transport (BOT) and
 * minimal SCSI commands exposing a 512-byte-sector block device over USB.
 */

#include "gbx/Bootloader/UsbMscBotProtocol.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::bootloader
{
namespace
{

constexpr u8 kScsiTestUnitReady = 0x00U, kScsiRequestSense = 0x03U, kScsiInquiry = 0x12U;
constexpr u8 kScsiModeSense6 = 0x1AU, kScsiStartStopUnit = 0x1BU, kScsiPreventAllowRemoval = 0x1EU;
constexpr u8 kScsiReadCapacity10 = 0x25U, kScsiRead10 = 0x28U, kScsiWrite10 = 0x2AU;
constexpr u8 kCswPassed = 0x00U, kCswFailed = 0x01U;
constexpr u8 kSenseNotReady = 0x02U, kSenseMediumError = 0x03U, kSenseIllegalRequest = 0x05U;
constexpr u8 kAscInvalidCommand = 0x20U, kAscLbaOutOfRange = 0x21U, kAscMediumNotPresent = 0x3AU;

} // namespace

UsbMscBotEngine::UsbMscBotEngine(IMassStorageBlockDevice& device,
                                 std::span<u8, kMscSectorBytes> sectorBuffer) noexcept
    : m_dev(device)
    , m_sectorBuf(sectorBuffer)
{
}

void UsbMscBotEngine::Reset() noexcept
{
    m_phase = MscBotPhase::AwaitCbw;
    m_tag = m_dataTransferLength = m_currentLba = m_sectorsRemaining = m_sectorPos = m_residue = 0U;
    m_cswStatus = kCswPassed;
    m_respLen = m_respPos = 0U;
    m_isBlockTransfer = false;
    SetSense(0U, 0U, 0U);
}

void UsbMscBotEngine::SetSense(u8 key, u8 asc, u8 ascq) noexcept
{
    m_senseKey = key;
    m_asc = asc;
    m_ascq = ascq;
}

void UsbMscBotEngine::FinishCommand(u8 cswStatus, u32 residue) noexcept
{
    m_cswStatus = cswStatus;
    m_residue = residue;
    m_isBlockTransfer = false;
    m_phase = MscBotPhase::SendCsw;
}

void UsbMscBotEngine::HandleInquiry(const u8* cdb) noexcept
{
    m_respBuf.fill(0U);
    m_respBuf[1] = 0x80U; // Removable media
    m_respBuf[2] = 0x04U; // SPC-2
    m_respBuf[3] = 0x02U;
    m_respBuf[4] = 31U;
    std::memcpy(m_respBuf.data() + 8U, "Gearbox6", 8U);
    std::memcpy(m_respBuf.data() + 16U, "T-Deck microSD  ", 16U);
    std::memcpy(m_respBuf.data() + 32U, "1.0 ", 4U);
    const usize alloc = (cdb[4] > 0U && cdb[4] < 36U) ? static_cast<usize>(cdb[4]) : 36U;
    m_respLen = (alloc < m_dataTransferLength) ? alloc : m_dataTransferLength;
    m_respPos = 0U;
    m_residue = m_dataTransferLength - static_cast<u32>(m_respLen);
    m_cswStatus = kCswPassed;
    m_isBlockTransfer = false;
    m_phase = MscBotPhase::DataIn;
}

void UsbMscBotEngine::HandleRequestSense(const u8* cdb) noexcept
{
    m_respBuf.fill(0U);
    m_respBuf[0] = 0x70U;
    m_respBuf[2] = m_senseKey;
    m_respBuf[7] = 10U;
    m_respBuf[12] = m_asc;
    m_respBuf[13] = m_ascq;
    const usize alloc = (cdb[4] > 0U && cdb[4] < 18U) ? static_cast<usize>(cdb[4]) : 18U;
    m_respLen = (alloc < m_dataTransferLength) ? alloc : m_dataTransferLength;
    m_respPos = 0U;
    m_residue = m_dataTransferLength - static_cast<u32>(m_respLen);
    m_cswStatus = kCswPassed;
    m_isBlockTransfer = false;
    m_phase = MscBotPhase::DataIn;
}

void UsbMscBotEngine::HandleReadCapacity10() noexcept
{
    if (!m_dev.IsReady() || m_dev.SectorCount() == 0U)
    {
        SetSense(kSenseNotReady, kAscMediumNotPresent, 0U);
        FinishCommand(kCswFailed, m_dataTransferLength);
        return;
    }
    m_respBuf.fill(0U);
    foundation::write_big_endian_u32(m_respBuf.data(), m_dev.SectorCount() - 1U);
    foundation::write_big_endian_u32(m_respBuf.data() + 4U, kMscSectorBytes);
    m_respLen = (m_dataTransferLength < 8U) ? m_dataTransferLength : 8U;
    m_respPos = 0U;
    m_residue = m_dataTransferLength - static_cast<u32>(m_respLen);
    m_cswStatus = kCswPassed;
    m_isBlockTransfer = false;
    m_phase = MscBotPhase::DataIn;
}

void UsbMscBotEngine::HandleModeSense6(const u8*) noexcept
{
    m_respBuf.fill(0U);
    m_respBuf[0] = 0x03U;
    m_respLen = (m_dataTransferLength < 4U) ? m_dataTransferLength : 4U;
    m_respPos = 0U;
    m_residue = m_dataTransferLength - static_cast<u32>(m_respLen);
    m_cswStatus = kCswPassed;
    m_isBlockTransfer = false;
    m_phase = MscBotPhase::DataIn;
}

bool UsbMscBotEngine::LoadCurrentReadSector() noexcept
{
    if (!m_dev.ReadSectors(m_currentLba, 1U, m_sectorBuf.data()).is_ok())
    {
        SetSense(kSenseMediumError, 0x11U, 0U);
        FinishCommand(kCswFailed, m_sectorsRemaining * kMscSectorBytes);
        return false;
    }
    m_sectorPos = 0U;
    return true;
}

void UsbMscBotEngine::HandleRead10(const u8* cdb) noexcept
{
    if (!m_dev.IsReady())
    {
        SetSense(kSenseNotReady, kAscMediumNotPresent, 0U);
        FinishCommand(kCswFailed, m_dataTransferLength);
        return;
    }
    const u32 lba = foundation::read_big_endian_u32(cdb + 2U);
    const u32 blocks = foundation::read_big_endian_u16(cdb + 7U);
    const u32 total = m_dev.SectorCount();
    if (blocks == 0U)
    {
        FinishCommand(kCswPassed, 0U);
        return;
    }
    if (lba >= total || blocks > (total - lba))
    {
        SetSense(kSenseIllegalRequest, kAscLbaOutOfRange, 0U);
        FinishCommand(kCswFailed, m_dataTransferLength);
        return;
    }
    m_currentLba = lba;
    m_sectorsRemaining = blocks;
    m_isBlockTransfer = true;
    m_cswStatus = kCswPassed;
    m_residue = (m_dataTransferLength > blocks * kMscSectorBytes)
                    ? (m_dataTransferLength - blocks * kMscSectorBytes)
                    : 0U;
    if (LoadCurrentReadSector())
    {
        m_phase = MscBotPhase::DataIn;
    }
}

void UsbMscBotEngine::HandleWrite10(const u8* cdb) noexcept
{
    if (!m_dev.IsReady())
    {
        SetSense(kSenseNotReady, kAscMediumNotPresent, 0U);
        FinishCommand(kCswFailed, m_dataTransferLength);
        return;
    }
    const u32 lba = foundation::read_big_endian_u32(cdb + 2U);
    const u32 blocks = foundation::read_big_endian_u16(cdb + 7U);
    const u32 total = m_dev.SectorCount();
    if (blocks == 0U)
    {
        FinishCommand(kCswPassed, 0U);
        return;
    }
    if (lba >= total || blocks > (total - lba))
    {
        SetSense(kSenseIllegalRequest, kAscLbaOutOfRange, 0U);
        FinishCommand(kCswFailed, m_dataTransferLength);
        return;
    }
    m_currentLba = lba;
    m_sectorsRemaining = blocks;
    m_sectorPos = 0U;
    m_isBlockTransfer = true;
    m_cswStatus = kCswPassed;
    m_residue = 0U;
    m_phase = MscBotPhase::DataOut;
}

bool UsbMscBotEngine::HandleCbw(std::span<const u8> cbw) noexcept
{
    if (cbw.size() != kMscCbwBytes ||
        foundation::read_little_endian_u32(cbw.data()) != kMscCbwSignature)
    {
        return false;
    }
    m_tag = foundation::read_little_endian_u32(cbw.data() + 4U);
    m_dataTransferLength = foundation::read_little_endian_u32(cbw.data() + 8U);
    const u8* cdb = cbw.data() + 15U;
    switch (cdb[0])
    {
    case kScsiTestUnitReady:
        SetSense(m_dev.IsReady() ? 0U : kSenseNotReady, m_dev.IsReady() ? 0U : kAscMediumNotPresent,
                 0U);
        FinishCommand(m_dev.IsReady() ? kCswPassed : kCswFailed, 0U);
        return true;
    case kScsiInquiry:
        HandleInquiry(cdb);
        return true;
    case kScsiRequestSense:
        HandleRequestSense(cdb);
        return true;
    case kScsiReadCapacity10:
        HandleReadCapacity10();
        return true;
    case kScsiModeSense6:
        HandleModeSense6(cdb);
        return true;
    case kScsiRead10:
        HandleRead10(cdb);
        return true;
    case kScsiWrite10:
        HandleWrite10(cdb);
        return true;
    case kScsiStartStopUnit:
    case kScsiPreventAllowRemoval:
        FinishCommand(kCswPassed, 0U);
        return true;
    default:
        SetSense(kSenseIllegalRequest, kAscInvalidCommand, 0U);
        FinishCommand(kCswFailed, m_dataTransferLength);
        return true;
    }
}

usize UsbMscBotEngine::ReadDataIn(std::span<u8> dst) noexcept
{
    if (dst.empty())
    {
        return 0U;
    }
    if (m_phase == MscBotPhase::SendCsw)
    {
        if (dst.size() < kMscCswBytes)
        {
            return 0U;
        }
        foundation::write_little_endian_u32(dst.data(), kMscCswSignature);
        foundation::write_little_endian_u32(dst.data() + 4U, m_tag);
        foundation::write_little_endian_u32(dst.data() + 8U, m_residue);
        dst[12] = m_cswStatus;
        m_phase = MscBotPhase::AwaitCbw;
        return kMscCswBytes;
    }
    if (m_phase != MscBotPhase::DataIn)
    {
        return 0U;
    }
    if (!m_isBlockTransfer)
    {
        const usize rem = m_respLen - m_respPos;
        const usize n = (dst.size() < rem) ? dst.size() : rem;
        std::memcpy(dst.data(), m_respBuf.data() + m_respPos, n);
        m_respPos += n;
        if (m_respPos >= m_respLen)
        {
            m_phase = MscBotPhase::SendCsw;
        }
        return n;
    }
    const usize avail = kMscSectorBytes - m_sectorPos;
    const usize n = (dst.size() < avail) ? dst.size() : avail;
    std::memcpy(dst.data(), m_sectorBuf.data() + m_sectorPos, n);
    m_sectorPos += static_cast<u32>(n);
    if (m_sectorPos >= kMscSectorBytes)
    {
        ++m_currentLba;
        if (--m_sectorsRemaining == 0U)
        {
            m_isBlockTransfer = false;
            m_phase = MscBotPhase::SendCsw;
        }
        else
        {
            (void)LoadCurrentReadSector();
        }
    }
    return n;
}

usize UsbMscBotEngine::WriteDataOut(std::span<const u8> src) noexcept
{
    if (m_phase != MscBotPhase::DataOut || src.empty())
    {
        return 0U;
    }
    usize offset = 0U;
    while (offset < src.size() && m_phase == MscBotPhase::DataOut)
    {
        const usize need = kMscSectorBytes - m_sectorPos;
        const usize n = (src.size() - offset < need) ? (src.size() - offset) : need;
        std::memcpy(m_sectorBuf.data() + m_sectorPos, src.data() + offset, n);
        m_sectorPos += static_cast<u32>(n);
        offset += n;
        if (m_sectorPos >= kMscSectorBytes)
        {
            if (!m_dev.WriteSectors(m_currentLba, 1U, m_sectorBuf.data()).is_ok())
            {
                SetSense(kSenseMediumError, 0x0CU, 0U);
                FinishCommand(kCswFailed, m_sectorsRemaining * kMscSectorBytes);
                return offset;
            }
            m_sectorPos = 0U;
            ++m_currentLba;
            if (--m_sectorsRemaining == 0U)
            {
                FinishCommand(kCswPassed, 0U);
            }
        }
    }
    return offset;
}

} // namespace gbx::bootloader
