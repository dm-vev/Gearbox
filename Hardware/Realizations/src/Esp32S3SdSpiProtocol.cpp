/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3SdSpiProtocol.cpp
 *
 * SD SPI command framing, CSD/CID parsing, and initialization state machine.
 */

#include "gbx/Hardware/Realizations/Esp32S3SdSpiDevice.hpp"

#include <array>

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Hardware/Controllers/Storage/SdSpiBlockController.hpp"

namespace gbx::hardware::realizations
{
namespace
{

using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;

constexpr std::uint8_t kCmdGoIdleState = 0U;
constexpr std::uint8_t kCmdSendIfCond = 8U;
constexpr std::uint8_t kCmdSendCsd = 9U;
constexpr std::uint8_t kCmdSendCid = 10U;
constexpr std::uint8_t kCmdStopTransmission = 12U;
constexpr std::uint8_t kCmdSetBlockLen = 16U;
constexpr std::uint8_t kCmdAppCmd = 55U;
constexpr std::uint8_t kCmdReadOcr = 58U;
constexpr std::uint8_t kAcmdSdSendOpCond = 41U;

constexpr std::uint8_t kTokenSingleBlock = 0xFEU;
constexpr std::uint8_t kDataRespMask = 0x1FU;
constexpr std::uint8_t kDataRespAccepted = 0x05U;

} // namespace

Status Esp32S3SdSpiDevice::WaitCardReady(std::uint32_t ticketId) noexcept
{
    std::array<std::uint8_t, 1U> rx{};
    for (std::uint32_t i = 0U; i < m_config.busyPollLimit; ++i)
    {
        const Status st = m_arbiter.Transfer(ticketId, {}, rx, 0xFFU);
        if (!st.is_ok())
        {
            return st;
        }
        if (rx[0] == 0xFFU)
        {
            return Status::ok();
        }
    }
    return StatusCode::TimedOut;
}

Expected<std::uint8_t> Esp32S3SdSpiDevice::SendCommand(std::uint32_t ticketId, std::uint8_t cmd,
                                                       std::uint32_t arg,
                                                       std::uint8_t crcByte) noexcept
{
    if (cmd != kCmdGoIdleState && cmd != kCmdStopTransmission)
    {
        if (const Status readySt = WaitCardReady(ticketId); !readySt.is_ok())
        {
            return foundation::unexpected(readySt);
        }
    }
    std::array<std::uint8_t, 6U> frame{};
    frame[0] = static_cast<std::uint8_t>(0x40U | (cmd & 0x3FU));
    foundation::write_big_endian_u32(frame.data() + 1U, arg);
    frame[5] = (crcByte == 0xFFU) ? controllers::SdSpiBlockController::compute_sd_crc7(
                                        std::span<const std::uint8_t>{frame.data(), 5U})
                                  : crcByte;
    if (const Status txSt = m_arbiter.Transfer(ticketId, frame, {}); !txSt.is_ok())
    {
        return foundation::unexpected(txSt);
    }
    if (cmd == kCmdStopTransmission)
    {
        std::array<std::uint8_t, 1U> stuff{};
        if (const auto st = m_arbiter.Transfer(ticketId, {}, stuff, 0xFFU); !st.is_ok())
        {
            return foundation::unexpected(st);
        }
    }
    std::array<std::uint8_t, 1U> rx{};
    for (std::uint8_t i = 0U; i < 16U; ++i)
    {
        if (const Status rxSt = m_arbiter.Transfer(ticketId, {}, rx, 0xFFU); !rxSt.is_ok())
        {
            return foundation::unexpected(rxSt);
        }
        if ((rx[0] & 0x80U) == 0U)
        {
            return rx[0];
        }
    }
    return foundation::unexpected(Status{StatusCode::TimedOut});
}

Expected<std::uint8_t> Esp32S3SdSpiDevice::SendAppCommand(std::uint32_t ticketId, std::uint8_t acmd,
                                                          std::uint32_t arg) noexcept
{
    const auto r55 = SendCommand(ticketId, kCmdAppCmd, 0U, 0xFFU);
    if (!r55.has_value())
    {
        return foundation::unexpected(r55.error());
    }
    if (r55.value() > 0x01U)
    {
        return foundation::unexpected(Status{StatusCode::ProtocolError});
    }
    return SendCommand(ticketId, acmd, arg, 0xFFU);
}

Status Esp32S3SdSpiDevice::ReceiveDataBlock(std::uint32_t ticketId,
                                            std::span<std::uint8_t> outBlock) noexcept
{
    std::array<std::uint8_t, 1U> tok{};
    bool gotToken = false;
    for (std::uint32_t i = 0U; i < m_config.busyPollLimit; ++i)
    {
        if (const Status st = m_arbiter.Transfer(ticketId, {}, tok, 0xFFU); !st.is_ok())
        {
            return st;
        }
        if (tok[0] == kTokenSingleBlock)
        {
            gotToken = true;
            break;
        }
        if (tok[0] != 0xFFU)
        {
            ++m_stats.crc_or_protocol_errors;
            return StatusCode::InputOutputError;
        }
    }
    if (!gotToken)
    {
        return StatusCode::TimedOut;
    }
    if (const Status dataSt = m_arbiter.Transfer(ticketId, {}, outBlock, 0xFFU); !dataSt.is_ok())
    {
        return dataSt;
    }
    std::array<std::uint8_t, 2U> crcBytes{};
    return m_arbiter.Transfer(ticketId, {}, crcBytes, 0xFFU);
}

Status Esp32S3SdSpiDevice::SendDataBlock(std::uint32_t ticketId, std::uint8_t token,
                                         std::span<const std::uint8_t> block) noexcept
{
    if (const Status readySt = WaitCardReady(ticketId); !readySt.is_ok())
    {
        return readySt;
    }
    const std::array<std::uint8_t, 1U> tokArr{token};
    if (const Status tokSt = m_arbiter.Transfer(ticketId, tokArr, {}); !tokSt.is_ok())
    {
        return tokSt;
    }
    if (const Status dataSt = m_arbiter.Transfer(ticketId, block, {}); !dataSt.is_ok())
    {
        return dataSt;
    }
    const std::uint16_t crc = controllers::SdSpiBlockController::compute_sd_crc16_ccitt(block);
    std::array<std::uint8_t, 2U> crcBytes{};
    foundation::write_big_endian_u16(crcBytes.data(), crc);
    if (const Status crcSt = m_arbiter.Transfer(ticketId, crcBytes, {}); !crcSt.is_ok())
    {
        return crcSt;
    }
    std::array<std::uint8_t, 1U> resp{};
    if (const Status respSt = m_arbiter.Transfer(ticketId, {}, resp, 0xFFU); !respSt.is_ok())
    {
        return respSt;
    }
    if ((resp[0] & kDataRespMask) != kDataRespAccepted)
    {
        ++m_stats.crc_or_protocol_errors;
        return StatusCode::InputOutputError;
    }
    return WaitCardReady(ticketId);
}

Status Esp32S3SdSpiDevice::ReadCsdMetadata(std::uint32_t ticketId) noexcept
{
    const auto r1 = SendCommand(ticketId, kCmdSendCsd, 0U, 0xFFU);
    if (!r1.has_value() || r1.value() != 0U)
    {
        return StatusCode::InputOutputError;
    }
    std::array<std::uint8_t, 16U> csd{};
    if (const Status rxSt = ReceiveDataBlock(ticketId, csd); !rxSt.is_ok())
    {
        return rxSt;
    }
    const std::uint8_t csdVer = static_cast<std::uint8_t>((csd[0] >> 6U) & 0x03U);
    m_cardId.csd_structure_version = csdVer;
    if (csdVer == 1U)
    {
        const std::uint64_t cSize = (static_cast<std::uint64_t>(csd[7] & 0x3FU) << 16U) |
                                    (static_cast<std::uint64_t>(csd[8]) << 8U) |
                                    static_cast<std::uint64_t>(csd[9]);
        m_geometry.total_blocks = (cSize + 1ULL) * 1024ULL;
    }
    else
    {
        const std::uint32_t cSize = (static_cast<std::uint32_t>(csd[6] & 0x03U) << 10U) |
                                    (static_cast<std::uint32_t>(csd[7]) << 2U) |
                                    static_cast<std::uint32_t>((csd[8] >> 6U) & 0x03U);
        const std::uint32_t cSizeMult =
            static_cast<std::uint32_t>(((csd[9] & 0x03U) << 1U) | ((csd[10] >> 7U) & 0x01U));
        const std::uint32_t readBlLen = csd[5] & 0x0FU;
        m_geometry.total_blocks =
            (static_cast<std::uint64_t>(cSize + 1U) << (cSizeMult + 2U + readBlLen)) / kSectorBytes;
    }
    return (m_geometry.total_blocks > 0ULL) ? Status::ok() : Status{StatusCode::MalformedPayload};
}

Status Esp32S3SdSpiDevice::ReadCidMetadata(std::uint32_t ticketId) noexcept
{
    const auto r1 = SendCommand(ticketId, kCmdSendCid, 0U, 0xFFU);
    if (!r1.has_value() || r1.value() != 0U)
    {
        return StatusCode::InputOutputError;
    }
    std::array<std::uint8_t, 16U> cid{};
    if (const Status rxSt = ReceiveDataBlock(ticketId, cid); !rxSt.is_ok())
    {
        return rxSt;
    }
    m_cardId.manufacturer_id = cid[0];
    m_cardId.oem_application_id = {static_cast<char>(cid[1]), static_cast<char>(cid[2]), '\0'};
    for (std::size_t i = 0U; i < 5U; ++i)
    {
        m_cardId.product_name[i] = static_cast<char>(cid[3U + i]);
    }
    m_cardId.product_name[5] = '\0';
    m_cardId.product_revision_bcd = cid[8];
    m_cardId.serial_number = foundation::read_big_endian_u32(cid.data() + 9U);
    const std::uint16_t mdt =
        static_cast<std::uint16_t>(((cid[13] & 0x0FU) << 8U) | static_cast<std::uint16_t>(cid[14]));
    m_cardId.manufacturing_year = static_cast<std::uint16_t>(2000U + ((mdt >> 4U) & 0xFFU));
    m_cardId.manufacturing_month = static_cast<std::uint8_t>(mdt & 0x0FU);
    return Status::ok();
}

Status Esp32S3SdSpiDevice::RunIdentificationSequence(std::uint32_t ticketId) noexcept
{
    if (const Status clkSt =
            m_arbiter.PulseUnselectedDummyBytes(ticketId, 10U, m_config.initClockHz);
        !clkSt.is_ok())
    {
        return clkSt;
    }
    const auto r0 = SendCommand(ticketId, kCmdGoIdleState, 0U, 0x95U);
    if (!r0.has_value() || r0.value() != 0x01U)
    {
        return StatusCode::DeviceOffline;
    }
    const auto r8 = SendCommand(ticketId, kCmdSendIfCond, 0x000001AAU, 0x87U);
    if (!r8.has_value())
    {
        return r8.error();
    }
    bool isSdV2 = false;
    if (r8.value() == 0x01U)
    {
        std::array<std::uint8_t, 4U> r7{};
        if (!m_arbiter.Transfer(ticketId, {}, r7, 0xFFU).is_ok() || (r7[2] & 0x0FU) != 0x01U ||
            r7[3] != 0xAAU)
        {
            return StatusCode::ProtocolError;
        }
        isSdV2 = true;
    }
    bool ready = false;
    for (std::uint32_t i = 0U; i < m_config.initRetryLimit; ++i)
    {
        const auto r41 = SendAppCommand(ticketId, kAcmdSdSendOpCond, isSdV2 ? 0x40000000U : 0U);
        if (r41.has_value() && r41.value() == 0x00U)
        {
            ready = true;
            break;
        }
    }
    if (!ready)
    {
        return StatusCode::TimedOut;
    }
    const auto r58 = SendCommand(ticketId, kCmdReadOcr, 0U, 0xFFU);
    std::array<std::uint8_t, 4U> ocr{};
    if (!r58.has_value() || r58.value() != 0U ||
        !m_arbiter.Transfer(ticketId, {}, ocr, 0xFFU).is_ok())
    {
        return StatusCode::ProtocolError;
    }
    m_highCapacity = isSdV2 && ((ocr[0] & 0x40U) != 0U);
    m_cardId.media_kind = m_highCapacity
                              ? abstract::BlockMediaKind::SdhcOrSdxcBlockAddressed
                              : (isSdV2 ? abstract::BlockMediaKind::SdStandardCapacityV2
                                        : abstract::BlockMediaKind::SdStandardCapacityV1);
    if (!m_highCapacity)
    {
        const auto r16 = SendCommand(ticketId, kCmdSetBlockLen, kSectorBytes, 0xFFU);
        if (!r16.has_value() || r16.value() != 0U)
        {
            return StatusCode::ProtocolError;
        }
    }
    if (const Status csdSt = ReadCsdMetadata(ticketId); !csdSt.is_ok())
    {
        return csdSt;
    }
    if (const Status cidSt = ReadCidMetadata(ticketId); !cidSt.is_ok())
    {
        return cidSt;
    }
    const bool wasPresent = m_mediaPresent.exchange(true, std::memory_order_acq_rel);
    if (!wasPresent || m_cardId.serial_number != m_lastSerialNumber)
    {
        m_lastSerialNumber = m_cardId.serial_number;
        m_mediaGeneration.fetch_add(1U, std::memory_order_acq_rel);
        ++m_stats.media_insertion_count;
    }
    return Status::ok();
}

} // namespace gbx::hardware::realizations
