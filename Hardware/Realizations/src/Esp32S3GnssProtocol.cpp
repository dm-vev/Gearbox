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

#include "gbx/Hardware/Realizations/Esp32S3GnssUartDriver.hpp"

namespace gbx::hardware::realizations
{
namespace
{

[[nodiscard]] int HexDigitValue(char ch) noexcept
{
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    if (ch >= 'A' && ch <= 'F')
        return 10 + (ch - 'A');
    if (ch >= 'a' && ch <= 'f')
        return 10 + (ch - 'a');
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
        return false;
    const std::size_t star = sentence.find('*');
    if (star == std::string_view::npos || star + 3U > sentence.size())
        return false;
    const int hi = HexDigitValue(sentence[star + 1U]);
    const int lo = HexDigitValue(sentence[star + 2U]);
    if (hi < 0 || lo < 0)
        return false;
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

void GnssProtocolParser::ResetState() noexcept
{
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
            m_state = (byte == '$') ? ParseState::NmeaBody : ParseState::Idle;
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
            m_state = ParseState::UbxCkA;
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
        return false;
    }
    return DispatchUbxNavPvt(outFix);
}

} // namespace gbx::hardware::realizations
