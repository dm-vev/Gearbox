/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3GnssProtocol.cpp
 *
 * Zero-heap NMEA-0183 / UBX streaming state machine and UTC epoch conversion.
 */

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Hardware/Realizations/Esp32S3GnssUartDriver.hpp"

namespace gbx::hardware::realizations
{
namespace
{

[[nodiscard]] int HexDigitValue(char ch) noexcept
{
    if (ch >= '0' && ch <= '9')
    {
        return ch - '0';
    }
    if (ch >= 'A' && ch <= 'F')
    {
        return 10 + (ch - 'A');
    }
    if (ch >= 'a' && ch <= 'f')
    {
        return 10 + (ch - 'a');
    }
    return -1;
}

} // namespace

std::int64_t GnssProtocolParser::CalendarToUnixSeconds(std::uint16_t year, std::uint8_t month,
                                                       std::uint8_t day, std::uint8_t hour,
                                                       std::uint8_t minute,
                                                       std::uint8_t second) noexcept
{
    if (month < 1U || month > 12U || day < 1U || day > 31U || hour > 23U || minute > 59U ||
        second > 60U)
    {
        return 0LL;
    }
    constexpr std::uint8_t daysInMonth[]{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
    if (day > daysInMonth[month - 1] + (month == 2 && leap))
        return 0;
    const std::int64_t y = static_cast<std::int64_t>(year) - (month <= 2U ? 1LL : 0LL);
    const std::int64_t era = (y >= 0LL ? y : y - 399LL) / 400LL;
    const auto yoe = static_cast<std::uint64_t>(y - era * 400LL);
    const std::uint64_t mp = (month > 2U) ? (month - 3U) : (month + 9U);
    const std::uint64_t doy = ((153ULL * mp + 2ULL) / 5ULL) + day - 1ULL;
    const std::uint64_t doe = yoe * 365ULL + yoe / 4ULL - yoe / 100ULL + doy;
    const std::int64_t days = era * 146097LL + static_cast<std::int64_t>(doe) - 719468LL;
    return (days * 86400LL) + (static_cast<std::int64_t>(hour) * 3600LL) +
           (static_cast<std::int64_t>(minute) * 60LL) + static_cast<std::int64_t>(second);
}

bool GnssProtocolParser::VerifyNmeaChecksum(std::string_view sentence) noexcept
{
    if (sentence.size() < 4U || sentence[0] != '$')
    {
        return false;
    }
    const std::size_t star = sentence.find('*');
    if (star == std::string_view::npos || star + 3U != sentence.size())
    {
        return false;
    }
    const int hi = HexDigitValue(sentence[star + 1U]);
    const int lo = HexDigitValue(sentence[star + 2U]);
    if (hi < 0 || lo < 0)
    {
        return false;
    }
    std::uint8_t calc = 0U;
    for (std::size_t i = 1U; i < star; ++i)
    {
        calc ^= static_cast<std::uint8_t>(sentence[i]);
    }
    return calc == static_cast<std::uint8_t>((hi << 4) | lo);
}

void GnssProtocolParser::ComputeUbxChecksum(std::span<const std::uint8_t> data, std::uint8_t& outA,
                                            std::uint8_t& outB) noexcept
{
    std::uint8_t a = 0U;
    std::uint8_t b = 0U;
    for (const std::uint8_t byte : data)
    {
        a = static_cast<std::uint8_t>(a + byte);
        b = static_cast<std::uint8_t>(b + a);
    }
    outA = a;
    outB = b;
}

std::size_t
Esp32S3GnssUartDriver::BuildUbxRestartCommand(abstract::GnssRestartMode mode,
                                              std::span<std::uint8_t, 12U> outFrame) noexcept
{
    outFrame[0] = 0xB5U;
    outFrame[1] = 0x62U;
    outFrame[2] = 0x06U;
    outFrame[3] = 0x04U;
    outFrame[4] = 0x04U;
    outFrame[5] = 0x00U;
    const std::uint16_t bbrMask =
        (mode == abstract::GnssRestartMode::HotStartRetainAll)
            ? 0x0000U
            : ((mode == abstract::GnssRestartMode::WarmStartClearEphemeris) ? 0x0001U : 0xFFFFU);
    foundation::write_little_endian_u16(outFrame.data() + 6U, bbrMask);
    outFrame[8] = 0x02U;
    outFrame[9] = 0x00U;
    std::uint8_t ckA = 0U;
    std::uint8_t ckB = 0U;
    GnssProtocolParser::ComputeUbxChecksum({outFrame.data() + 2U, 8U}, ckA, ckB);
    outFrame[10] = ckA;
    outFrame[11] = ckB;
    return outFrame.size();
}

std::size_t
Esp32S3GnssUartDriver::BuildUbxBackupCommand(std::uint32_t durationMs,
                                             std::span<std::uint8_t, 16U> outFrame) noexcept
{
    outFrame[0] = 0xB5U;
    outFrame[1] = 0x62U;
    outFrame[2] = 0x02U;
    outFrame[3] = 0x41U;
    outFrame[4] = 0x08U;
    outFrame[5] = 0x00U;
    foundation::write_little_endian_u32(outFrame.data() + 6U, durationMs);
    foundation::write_little_endian_u32(outFrame.data() + 10U, 0x02U);
    std::uint8_t ckA = 0U;
    std::uint8_t ckB = 0U;
    GnssProtocolParser::ComputeUbxChecksum({outFrame.data() + 2U, 12U}, ckA, ckB);
    outFrame[14] = ckA;
    outFrame[15] = ckB;
    return outFrame.size();
}

void GnssProtocolParser::ResetState() noexcept
{
    BeginBatch();
    m_state = ParseState::Idle;
    m_nmeaLen = 0U;
    m_ubxHdrLen = 0U;
    m_ubxPayloadLen = 0U;
    m_ubxExpectedLen = 0U;
}

bool GnssProtocolParser::FeedByte(std::uint8_t byte, abstract::GnssRawFix& outFix) noexcept
{
    if (m_state == ParseState::Idle)
    {
        if (byte == '$')
        {
            m_nmeaBuf[0] = '$';
            m_nmeaLen = 1U;
            m_state = ParseState::NmeaBody;
        }
        else if (byte == 0xB5U)
        {
            m_state = ParseState::UbxSync2;
        }
        return false;
    }
    if (m_state == ParseState::NmeaBody)
    {
        if (byte == '\r' || byte == '\n')
        {
            m_state = ParseState::Idle;
            return DispatchNmeaSentence(outFix);
        }
        if (byte == '$')
        {
            m_nmeaBuf[0] = '$';
            m_nmeaLen = 1U;
            return false;
        }
        if (byte == 0xB5U)
        {
            m_state = ParseState::UbxSync2;
            return false;
        }
        if (m_nmeaLen >= kMaxNmeaLength)
        {
            m_state = ParseState::Idle;
            return false;
        }
        m_nmeaBuf[m_nmeaLen++] = static_cast<char>(byte);
        return false;
    }
    if (m_state == ParseState::UbxSync2)
    {
        if (byte == 0x62U)
        {
            m_ubxHdrLen = 0U;
            m_ubxCkA = 0U;
            m_ubxCkB = 0U;
            m_state = ParseState::UbxHeader;
        }
        else
        {
            m_state = byte == 0xB5U   ? ParseState::UbxSync2
                      : (byte == '$') ? ParseState::NmeaBody
                                      : ParseState::Idle;
            if (byte == '$')
            {
                m_nmeaBuf[0] = '$';
                m_nmeaLen = 1U;
            }
        }
        return false;
    }
    return FeedUbxByte(byte, outFix);
}

bool GnssProtocolParser::FeedUbxByte(std::uint8_t byte, abstract::GnssRawFix& outFix) noexcept
{
    if (m_state == ParseState::UbxHeader)
    {
        m_ubxHdr[m_ubxHdrLen++] = byte;
        m_ubxCkA = static_cast<std::uint8_t>(m_ubxCkA + byte);
        m_ubxCkB = static_cast<std::uint8_t>(m_ubxCkB + m_ubxCkA);
        if (m_ubxHdrLen == 4U)
        {
            m_ubxExpectedLen = static_cast<std::uint16_t>(m_ubxHdr[2] | (m_ubxHdr[3] << 8U));
            m_ubxPayloadLen = 0U;
            m_state =
                (m_ubxExpectedLen > kMaxUbxPayload)
                    ? ParseState::Idle
                    : ((m_ubxExpectedLen == 0U) ? ParseState::UbxCkA : ParseState::UbxPayload);
        }
        return false;
    }
    if (m_state == ParseState::UbxPayload)
    {
        m_ubxPayload[m_ubxPayloadLen++] = byte;
        m_ubxCkA = static_cast<std::uint8_t>(m_ubxCkA + byte);
        m_ubxCkB = static_cast<std::uint8_t>(m_ubxCkB + m_ubxCkA);
        if (m_ubxPayloadLen == m_ubxExpectedLen)
        {
            m_state = ParseState::UbxCkA;
        }
        return false;
    }
    if (m_state == ParseState::UbxCkA)
    {
        m_ubxRxCkA = byte;
        m_state = ParseState::UbxCkB;
        return false;
    }
    m_state = ParseState::Idle;
    if (m_ubxRxCkA != m_ubxCkA || byte != m_ubxCkB)
    {
        m_stats.ubxChecksumErrors += 1U;
        if (byte == 0xB5U || byte == '$')
            return FeedByte(byte, outFix);
        return false;
    }
    return DispatchUbxNavPvt(outFix);
}

} // namespace gbx::hardware::realizations
