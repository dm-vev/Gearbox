/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   UsbMassStorageBot.cpp
 *
 * USB Mass Storage Bulk-Only Transport (BOT) CBW parser and SCSI control commands
 * (`TEST UNIT READY`, `INQUIRY`, `REQUEST SENSE`, `READ CAPACITY`, `MODE SENSE`,
 * `START STOP UNIT`, `SYNC CACHE`).
 */

#include "gbx/Hardware/Realizations/UsbMassStorageBot.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::hardware::realizations
{
namespace
{

constexpr std::uint8_t kScsiTestUnitReady = 0x00U;
constexpr std::uint8_t kScsiRequestSense = 0x03U;
constexpr std::uint8_t kScsiInquiry = 0x12U;
constexpr std::uint8_t kScsiModeSense6 = 0x1AU;
constexpr std::uint8_t kScsiStartStopUnit = 0x1BU;
constexpr std::uint8_t kScsiPreventAllowRemoval = 0x1EU;
constexpr std::uint8_t kScsiReadFormatCapacities = 0x23U;
constexpr std::uint8_t kScsiReadCapacity10 = 0x25U;
constexpr std::uint8_t kScsiRead10 = 0x28U;
constexpr std::uint8_t kScsiWrite10 = 0x2AU;
constexpr std::uint8_t kScsiSyncCache10 = 0x35U;

constexpr std::uint8_t kSenseNotReady = 0x02U;
constexpr std::uint8_t kSenseIllegalRequest = 0x05U;
constexpr std::uint8_t kSenseUnitAttention = 0x06U;
constexpr std::uint8_t kAscInvalidCmdOpcode = 0x20U;
constexpr std::uint8_t kAscMediaNotPresent = 0x3AU;
constexpr std::uint8_t kAscMediaChanged = 0x28U;
constexpr std::size_t kSectorSize = 512U;

} // namespace

foundation::Status UsbMassStorageBot::AttachLun(abstract::IBlockStorageDevice* device,
                                                bool readOnly,
                                                std::span<std::uint8_t> bounceBuffer) noexcept
{
    if (device == nullptr || bounceBuffer.size() < kSectorSize)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_device = device;
    m_readOnly = readOnly || device->is_write_protected();
    m_bounce = bounceBuffer.first(kSectorSize);
    m_hostEjected = false;
    m_mediaChanged = false;
    m_phase = UsbMscPhase::CommandIdle;
    ClearSense();
    return foundation::Status::ok();
}

void UsbMassStorageBot::DetachLun() noexcept
{
    m_device = nullptr;
    m_bounce = {};
    m_phase = UsbMscPhase::CommandIdle;
    m_useBlockStream = false;
    m_streamBlocksLeft = 0U;
    m_smallInLen = 0U;
    m_smallInOffset = 0U;
}

void UsbMassStorageBot::SetSense(std::uint8_t senseKey, std::uint8_t asc,
                                 std::uint8_t ascq) noexcept
{
    m_senseKey = senseKey;
    m_asc = asc;
    m_ascq = ascq;
}

void UsbMassStorageBot::ClearSense() noexcept
{
    m_senseKey = 0U;
    m_asc = 0U;
    m_ascq = 0U;
}

void UsbMassStorageBot::FinishCommand(std::uint8_t status, std::uint32_t residue) noexcept
{
    m_cswStatus = status;
    m_dataResidue = residue;
    m_phase = UsbMscPhase::StatusPending;
    m_useBlockStream = false;
    if (status != UsbBotConstants::kCswStatusPassed)
    {
        m_errorCount += 1U;
    }
}

void UsbMassStorageBot::EncodeCsw(std::uint32_t tag, std::uint32_t residue, std::uint8_t status,
                                  std::span<std::uint8_t, UsbBotConstants::kCswSize> out) noexcept
{
    foundation::write_little_endian_u32(out.data() + 0U, UsbBotConstants::kCswSignature);
    foundation::write_little_endian_u32(out.data() + 4U, tag);
    foundation::write_little_endian_u32(out.data() + 8U, residue);
    out[12] = status;
}

foundation::Status UsbMassStorageBot::HandleInquiry() noexcept
{
    m_smallInBuf.fill(0U);
    m_smallInBuf[0] = 0x00U;
    m_smallInBuf[1] = 0x80U;
    m_smallInBuf[2] = 0x02U;
    m_smallInBuf[3] = 0x02U;
    m_smallInBuf[4] = 31U;
    std::memcpy(m_smallInBuf.data() + 8U, "GBXOS   ", 8U);
    std::memcpy(m_smallInBuf.data() + 16U, "ESP32S3 SD LUN  ", 16U);
    std::memcpy(m_smallInBuf.data() + 32U, "0100", 4U);
    m_smallInLen = m_expectedLen < 36U ? m_expectedLen : 36U;
    m_smallInOffset = 0U;
    m_useBlockStream = false;
    m_phase = UsbMscPhase::DataInPending;
    ClearSense();
    return foundation::Status::ok();
}

foundation::Status UsbMassStorageBot::HandleRequestSense(std::uint8_t allocLen) noexcept
{
    m_smallInBuf.fill(0U);
    m_smallInBuf[0] = 0x70U;
    m_smallInBuf[2] = m_senseKey;
    m_smallInBuf[7] = 10U;
    m_smallInBuf[12] = m_asc;
    m_smallInBuf[13] = m_ascq;
    const std::size_t maxLen = allocLen < 18U ? allocLen : 18U;
    m_smallInLen = m_expectedLen < maxLen ? m_expectedLen : maxLen;
    m_smallInOffset = 0U;
    m_useBlockStream = false;
    m_phase = UsbMscPhase::DataInPending;
    ClearSense();
    return foundation::Status::ok();
}

foundation::Status UsbMassStorageBot::HandleReadCapacity10() noexcept
{
    if (m_device == nullptr || !m_device->is_media_present() || m_hostEjected)
    {
        SetSense(kSenseNotReady, kAscMediaNotPresent, 0U);
        FinishCommand(UsbBotConstants::kCswStatusFailed, m_expectedLen);
        return foundation::Status::ok();
    }
    const auto geom = m_device->geometry();
    const std::uint32_t lastLba =
        (geom.total_blocks > 0ULL) ? static_cast<std::uint32_t>(geom.total_blocks - 1ULL) : 0U;
    foundation::write_big_endian_u32(m_smallInBuf.data() + 0U, lastLba);
    foundation::write_big_endian_u32(m_smallInBuf.data() + 4U, geom.block_size_bytes);
    m_smallInLen = m_expectedLen < 8U ? m_expectedLen : 8U;
    m_smallInOffset = 0U;
    m_useBlockStream = false;
    m_phase = UsbMscPhase::DataInPending;
    ClearSense();
    return foundation::Status::ok();
}

foundation::Status UsbMassStorageBot::HandleReadFormatCapacities() noexcept
{
    m_smallInBuf.fill(0U);
    m_smallInBuf[3] = 8U;
    const auto geom =
        (m_device != nullptr) ? m_device->geometry() : abstract::BlockStorageGeometry{};
    foundation::write_big_endian_u32(m_smallInBuf.data() + 4U,
                                     static_cast<std::uint32_t>(geom.total_blocks));
    m_smallInBuf[8] = 0x02U;
    m_smallInBuf[10] = static_cast<std::uint8_t>((geom.block_size_bytes >> 8U) & 0xFFU);
    m_smallInBuf[11] = static_cast<std::uint8_t>(geom.block_size_bytes & 0xFFU);
    m_smallInLen = m_expectedLen < 12U ? m_expectedLen : 12U;
    m_smallInOffset = 0U;
    m_useBlockStream = false;
    m_phase = UsbMscPhase::DataInPending;
    return foundation::Status::ok();
}

foundation::Status UsbMassStorageBot::HandleModeSense6(std::uint8_t allocLen) noexcept
{
    m_smallInBuf.fill(0U);
    m_smallInBuf[0] = 3U;
    m_smallInBuf[2] =
        (m_readOnly || (m_device != nullptr && m_device->is_write_protected())) ? 0x80U : 0x00U;
    const std::size_t maxLen = allocLen < 4U ? allocLen : 4U;
    m_smallInLen = m_expectedLen < maxLen ? m_expectedLen : maxLen;
    m_smallInOffset = 0U;
    m_useBlockStream = false;
    m_phase = UsbMscPhase::DataInPending;
    ClearSense();
    return foundation::Status::ok();
}

foundation::Status UsbMassStorageBot::HandleStartStopUnit(const UsbBotCbw& cbw) noexcept
{
    const bool loej = (cbw.cb[4] & 0x02U) != 0U;
    const bool start = (cbw.cb[4] & 0x01U) != 0U;
    if (loej && !start)
    {
        if (m_device != nullptr)
        {
            (void)m_device->flush();
        }
        m_hostEjected = true;
    }
    else if (loej && start)
    {
        m_hostEjected = false;
    }
    FinishCommand(UsbBotConstants::kCswStatusPassed, 0U);
    return foundation::Status::ok();
}

foundation::Status UsbMassStorageBot::ProcessCbw(std::span<const std::uint8_t> cbwBytes) noexcept
{
    if (cbwBytes.size() != UsbBotConstants::kCbwSize ||
        foundation::read_little_endian_u32(cbwBytes.data()) != UsbBotConstants::kCbwSignature)
    {
        m_errorCount += 1U;
        return foundation::StatusCode::MalformedPayload;
    }
    UsbBotCbw cbw{};
    cbw.tag = foundation::read_little_endian_u32(cbwBytes.data() + 4U);
    cbw.dataTransferLength = foundation::read_little_endian_u32(cbwBytes.data() + 8U);
    cbw.flags = cbwBytes[12];
    cbw.lun = cbwBytes[13] & 0x0FU;
    cbw.cbLength = cbwBytes[14] & 0x1FU;
    if (cbw.cbLength == 0U || cbw.cbLength > 16U || cbw.lun != 0U)
    {
        m_activeTag = cbw.tag;
        SetSense(kSenseIllegalRequest, kAscInvalidCmdOpcode, 0U);
        FinishCommand(UsbBotConstants::kCswStatusFailed, cbw.dataTransferLength);
        return foundation::Status::ok();
    }
    std::memcpy(cbw.cb.data(), cbwBytes.data() + 15U, cbw.cbLength);
    m_activeTag = cbw.tag;
    m_expectedLen = cbw.dataTransferLength;
    m_dataResidue = cbw.dataTransferLength;
    m_cswStatus = UsbBotConstants::kCswStatusPassed;

    switch (cbw.cb[0])
    {
    case kScsiTestUnitReady:
        if (m_mediaChanged)
        {
            m_mediaChanged = false;
            SetSense(kSenseUnitAttention, kAscMediaChanged, 0U);
            FinishCommand(UsbBotConstants::kCswStatusFailed, 0U);
        }
        else if (m_device == nullptr || !m_device->is_media_present() || m_hostEjected)
        {
            SetSense(kSenseNotReady, kAscMediaNotPresent, 0U);
            FinishCommand(UsbBotConstants::kCswStatusFailed, 0U);
        }
        else
        {
            ClearSense();
            FinishCommand(UsbBotConstants::kCswStatusPassed, 0U);
        }
        return foundation::Status::ok();
    case kScsiInquiry:
        return HandleInquiry();
    case kScsiRequestSense:
        return HandleRequestSense(cbw.cb[4]);
    case kScsiReadCapacity10:
        return HandleReadCapacity10();
    case kScsiReadFormatCapacities:
        return HandleReadFormatCapacities();
    case kScsiModeSense6:
        return HandleModeSense6(cbw.cb[4]);
    case kScsiRead10:
        return HandleRead10(cbw);
    case kScsiWrite10:
        return HandleWrite10(cbw);
    case kScsiStartStopUnit:
        return HandleStartStopUnit(cbw);
    case kScsiPreventAllowRemoval:
        FinishCommand(UsbBotConstants::kCswStatusPassed, 0U);
        return foundation::Status::ok();
    case kScsiSyncCache10:
        if (m_device != nullptr)
        {
            (void)m_device->flush();
        }
        FinishCommand(UsbBotConstants::kCswStatusPassed, 0U);
        return foundation::Status::ok();
    default:
        SetSense(kSenseIllegalRequest, kAscInvalidCmdOpcode, 0U);
        FinishCommand(UsbBotConstants::kCswStatusFailed, m_expectedLen);
        return foundation::Status::ok();
    }
}

} // namespace gbx::hardware::realizations
