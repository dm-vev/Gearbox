/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3GnssSentences.cpp
 *
 * NMEA-0183 sentence decoders ($GNGGA/$GNRMC/$GNGSA/$GPGSV) and UBX-NAV-PVT
 * binary payload decoder for `GnssProtocolParser`.
 */

#include "gbx/Hardware/Realizations/Esp32S3GnssUartDriver.hpp"

#include "gbx/Foundation/ByteOrder.hpp"

#include "Esp32S3GnssFields.hpp"

namespace gbx::hardware::realizations
{
bool GnssProtocolParser::DispatchNmeaSentence(abstract::GnssRawFix& outFix) noexcept
{
    const std::string_view full{m_nmeaBuf.data(), m_nmeaLen};
    if (!VerifyNmeaChecksum(full))
    {
        m_stats.nmeaChecksumErrors += 1U;
        return false;
    }
    const std::size_t star = full.find('*');
    std::string_view body = full.substr(1U, star - 1U);
    const std::string_view type = NextCsvField(body);
    if (type.size() < 5U)
    {
        return false;
    }
    const std::string_view suffix = type.substr(2U);
    bool updated = false;
    if (suffix == "GGA")
    {
        updated = ParseGga(body, outFix);
    }
    else if (suffix == "RMC")
    {
        updated = ParseRmc(body, outFix);
    }
    else if (suffix == "GSA")
    {
        updated = ParseGsa(body, outFix);
    }
    else if (suffix == "GSV")
    {
        updated = ParseGsv(body, outFix);
    }
    if (updated)
    {
        m_stats.nmeaValidCount += 1U;
        if (suffix == "GGA" || suffix == "RMC")
            m_positionUpdated = true;
    }
    return updated;
}

bool GnssProtocolParser::ParseGga(std::string_view body, abstract::GnssRawFix& outFix) noexcept
{
    (void)NextCsvField(body);
    const auto lat = NextCsvField(body);
    const auto ns = NextCsvField(body);
    const auto lon = NextCsvField(body);
    const auto ew = NextCsvField(body);
    const auto qual = NextCsvField(body);
    const auto sats = NextCsvField(body);
    const auto hdop = NextCsvField(body);
    const auto alt = NextCsvField(body);
    std::uint32_t qualityVal = 0U, satsVal = 0U;
    std::int32_t latE7 = 0, lonE7 = 0, hdop100 = 9999, altMm = 0;
    if (!ParseUnsigned(qual, qualityVal) || qualityVal == 0U)
    {
        outFix.fix_valid = false;
        return true;
    }
    if (!ParseNmeaCoordE7(lat, ns, true, latE7) || !ParseNmeaCoordE7(lon, ew, false, lonE7))
    {
        return false;
    }
    outFix.latitude_e7 = latE7;
    outFix.longitude_e7 = lonE7;
    if (ParseUnsigned(sats, satsVal) && satsVal <= 255U)
    {
        outFix.satellites_used = static_cast<std::uint8_t>(satsVal);
    }
    if (ParseScaledDecimal(hdop, 100U, hdop100) && hdop100 >= 0 && hdop100 <= UINT16_MAX)
    {
        outFix.hdop_hundredths = static_cast<std::uint16_t>(hdop100);
    }
    if (ParseScaledDecimal(alt, 1000U, altMm))
    {
        outFix.altitude_mm = altMm;
    }
    outFix.fix_valid = true;
    if (outFix.fix_dimension < 2U)
    {
        outFix.fix_dimension = 2U;
    }
    return true;
}

bool GnssProtocolParser::ParseRmc(std::string_view body, abstract::GnssRawFix& outFix) noexcept
{
    const auto timeStr = NextCsvField(body);
    const auto status = NextCsvField(body);
    const auto lat = NextCsvField(body);
    const auto ns = NextCsvField(body);
    const auto lon = NextCsvField(body);
    const auto ew = NextCsvField(body);
    const auto speedKn = NextCsvField(body);
    const auto course = NextCsvField(body);
    const auto dateStr = NextCsvField(body);
    if (status.empty() || status[0] != 'A')
    {
        outFix.fix_valid = false;
        return true;
    }
    std::int32_t latE7 = 0, lonE7 = 0, speedKn100 = 0, courseDeci = 0;
    if (!ParseNmeaCoordE7(lat, ns, true, latE7) || !ParseNmeaCoordE7(lon, ew, false, lonE7))
    {
        return false;
    }
    outFix.latitude_e7 = latE7;
    outFix.longitude_e7 = lonE7;
    if (ParseScaledDecimal(speedKn, 100U, speedKn100) && speedKn100 >= 0)
    {
        outFix.ground_speed_mm_per_s = static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(speedKn100) * 5144ULL) / 1000ULL);
    }
    if (ParseScaledDecimal(course, 10U, courseDeci) && courseDeci >= 0)
    {
        outFix.heading_decidegrees = static_cast<std::uint16_t>(courseDeci % 3600);
    }
    outFix.utc_unix_seconds = 0;
    if (timeStr.size() >= 6U && dateStr.size() == 6U)
    {
        std::uint32_t hh = 0U, mm = 0U, ss = 0U, dd = 0U, mo = 0U, yy = 0U;
        if (ParseUnsigned(timeStr.substr(0U, 2U), hh) &&
            ParseUnsigned(timeStr.substr(2U, 2U), mm) &&
            ParseUnsigned(timeStr.substr(4U, 2U), ss) &&
            ParseUnsigned(dateStr.substr(0U, 2U), dd) &&
            ParseUnsigned(dateStr.substr(2U, 2U), mo) && ParseUnsigned(dateStr.substr(4U, 2U), yy))
        {
            outFix.utc_unix_seconds = CalendarToUnixSeconds(
                static_cast<std::uint16_t>(2000U + yy), static_cast<std::uint8_t>(mo),
                static_cast<std::uint8_t>(dd), static_cast<std::uint8_t>(hh),
                static_cast<std::uint8_t>(mm), static_cast<std::uint8_t>(ss));
        }
    }
    m_timeUpdated = outFix.utc_unix_seconds > 0;
    if (outFix.fix_dimension < 2)
        outFix.fix_dimension = 2;
    outFix.fix_valid = true;
    return true;
}

bool GnssProtocolParser::ParseGsa(std::string_view body, abstract::GnssRawFix& outFix) noexcept
{
    (void)NextCsvField(body);
    std::uint32_t dimVal = 0U;
    if (ParseUnsigned(NextCsvField(body), dimVal))
    {
        outFix.fix_dimension =
            (dimVal == 2U || dimVal == 3U) ? static_cast<std::uint8_t>(dimVal) : 0U;
    }
    for (int i = 0; i < 12; ++i)
    {
        (void)NextCsvField(body);
    }
    (void)NextCsvField(body);
    std::int32_t v = 0;
    if (ParseScaledDecimal(NextCsvField(body), 100U, v) && v >= 0 && v <= UINT16_MAX)
    {
        outFix.hdop_hundredths = static_cast<std::uint16_t>(v);
    }
    if (ParseScaledDecimal(NextCsvField(body), 100U, v) && v >= 0 && v <= UINT16_MAX)
    {
        outFix.vdop_hundredths = static_cast<std::uint16_t>(v);
    }
    return true;
}

bool GnssProtocolParser::ParseGsv(std::string_view body, abstract::GnssRawFix& outFix) noexcept
{
    (void)NextCsvField(body);
    std::uint32_t msgNum = 0U, totalSats = 0U;
    if (!ParseUnsigned(NextCsvField(body), msgNum) || !ParseUnsigned(NextCsvField(body), totalSats))
    {
        return false;
    }
    outFix.satellites_in_view = static_cast<std::uint8_t>(totalSats > 255U ? 255U : totalSats);
    if (msgNum == 1U)
    {
        m_satCount = 0U;
    }
    for (int i = 0; i < 4 && m_satCount < kMaxSatellites && !body.empty(); ++i)
    {
        std::uint32_t prn = 0U, el = 0U, az = 0U, snr = 0U;
        const auto prnF = NextCsvField(body);
        const auto elF = NextCsvField(body);
        const auto azF = NextCsvField(body);
        const auto snrF = NextCsvField(body);
        if (!ParseUnsigned(prnF, prn))
        {
            continue;
        }
        (void)ParseUnsigned(elF, el);
        (void)ParseUnsigned(azF, az);
        (void)ParseUnsigned(snrF, snr);
        m_sats[m_satCount++] = GnssSatelliteEntry{
            static_cast<std::uint8_t>(prn), static_cast<std::uint8_t>(el),
            static_cast<std::uint16_t>(az), static_cast<std::uint8_t>(snr), true};
    }
    return true;
}

bool GnssProtocolParser::DispatchUbxNavPvt(abstract::GnssRawFix& outFix) noexcept
{
    if (m_ubxHdr[0] != 0x01U || m_ubxHdr[1] != 0x07U || m_ubxExpectedLen != 92U)
    {
        return false;
    }
    const std::uint8_t* p = m_ubxPayload.data();
    const std::uint8_t fixType = p[20];
    const std::uint8_t flags = p[21];
    m_positionUpdated = true;
    m_timeUpdated = (p[11] & 3U) == 3U;
    outFix.utc_unix_seconds =
        m_timeUpdated ? CalendarToUnixSeconds(foundation::read_little_endian_u16(p + 4U), p[6],
                                              p[7], p[8], p[9], p[10])
                      : 0;
    outFix.satellites_used = p[23];
    outFix.longitude_e7 = static_cast<std::int32_t>(foundation::read_little_endian_u32(p + 24U));
    outFix.latitude_e7 = static_cast<std::int32_t>(foundation::read_little_endian_u32(p + 28U));
    outFix.altitude_mm = static_cast<std::int32_t>(foundation::read_little_endian_u32(p + 36U));
    outFix.horizontal_accuracy_mm = foundation::read_little_endian_u32(p + 40U);
    outFix.ground_speed_mm_per_s = foundation::read_little_endian_u32(p + 60U);
    std::int32_t headDeci =
        static_cast<std::int32_t>(foundation::read_little_endian_u32(p + 64U)) / 10000;
    if (headDeci < 0)
    {
        headDeci += 3600;
    }
    outFix.heading_decidegrees = static_cast<std::uint16_t>(headDeci % 3600);
    // NAV-PVT offset 76 is PDOP, not HDOP.
    outFix.hdop_hundredths = 9999;
    outFix.fix_valid = (fixType >= 2 && fixType <= 4) && (flags & 1U) &&
                       outFix.latitude_e7 >= -900000000 && outFix.latitude_e7 <= 900000000 &&
                       outFix.longitude_e7 >= -1800000000 && outFix.longitude_e7 <= 1800000000;
    outFix.fix_dimension = outFix.fix_valid ? (fixType == 2 ? 2 : 3) : 0;
    m_stats.ubxNavPvtCount += 1U;
    return true;
}

} // namespace gbx::hardware::realizations
