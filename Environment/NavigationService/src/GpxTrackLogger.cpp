/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   GpxTrackLogger.cpp
 *
 * Streaming GPX 1.1 XML track writer with XML escaping, cumulative Haversine
 * distance tracking, multi-segment pause/resume, and periodic checkpoint sync.
 */

#include "gbx/Environment/NavigationService/GpxTrackLogger.hpp"

namespace gbx::environment::navigation_service
{

foundation::Status GpxTrackLogger::WriteText(std::string_view text) noexcept
{
    if (m_sink.append == nullptr)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (text.empty())
    {
        return foundation::Status::ok();
    }
    return m_sink.append(m_sink.context,
                         std::span<const std::uint8_t>{
                             reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
}

foundation::Status GpxTrackLogger::WriteXmlEscaped(std::string_view text) noexcept
{
    std::size_t start = 0U;
    for (std::size_t i = 0U; i < text.size(); ++i)
    {
        std::string_view ent{};
        switch (text[i])
        {
        case '&':
            ent = "&amp;";
            break;
        case '<':
            ent = "&lt;";
            break;
        case '>':
            ent = "&gt;";
            break;
        case '"':
            ent = "&quot;";
            break;
        case '\'':
            ent = "&apos;";
            break;
        default:
            continue;
        }
        if (i > start)
        {
            const foundation::Status st = WriteText(text.substr(start, i - start));
            if (!st.is_ok())
            {
                return st;
            }
        }
        const foundation::Status entSt = WriteText(ent);
        if (!entSt.is_ok())
        {
            return entSt;
        }
        start = i + 1U;
    }
    return (start < text.size()) ? WriteText(text.substr(start)) : foundation::Status::ok();
}

foundation::Status GpxTrackLogger::WriteScaledInt(std::int32_t value,
                                                  std::uint8_t fracDigits) noexcept
{
    foundation::StaticString<24U> buf{};
    std::int64_t mag = value;
    if (mag < 0)
    {
        (void)buf.append_char('-');
        mag = -mag;
    }
    std::uint64_t scale = 1ULL;
    for (std::uint8_t i = 0U; i < fracDigits; ++i)
    {
        scale *= 10ULL;
    }
    (void)buf.append_unsigned(static_cast<std::uint64_t>(mag) / scale);
    (void)buf.append_char('.');
    const std::uint64_t rem = static_cast<std::uint64_t>(mag) % scale;
    std::uint64_t div = scale / 10ULL;
    while (div > 0ULL)
    {
        (void)buf.append_char(static_cast<char>('0' + ((rem / div) % 10ULL)));
        div /= 10ULL;
    }
    return WriteText(buf.view());
}

foundation::Status GpxTrackLogger::WriteIso8601Utc(std::int64_t unixSec) noexcept
{
    if (unixSec < 0LL)
    {
        unixSec = 0LL;
    }
    const std::int64_t z = (unixSec / 86400LL) + 719468LL;
    const auto sod = static_cast<std::uint32_t>(unixSec % 86400LL);
    const std::int64_t era = (z >= 0LL ? z : z - 146096LL) / 146097LL;
    const auto doe = static_cast<std::uint32_t>(z - era * 146097LL);
    const std::uint32_t yoe = (doe - doe / 1460U + doe / 36524U - doe / 146096U) / 365U;
    const std::int64_t y = static_cast<std::int64_t>(yoe) + era * 400LL;
    const std::uint32_t doy = doe - (365U * yoe + yoe / 4U - yoe / 100U);
    const std::uint32_t mp = (5U * doy + 2U) / 153U;
    const std::uint32_t d = doy - (153U * mp + 2U) / 5U + 1U;
    const std::uint32_t m = (mp < 10U) ? (mp + 3U) : (mp - 9U);
    const auto yr = static_cast<std::uint32_t>(y + (m <= 2U ? 1LL : 0LL));
    const std::uint32_t hh = sod / 3600U;
    const std::uint32_t mm = (sod % 3600U) / 60U;
    const std::uint32_t ss = sod % 60U;

    foundation::StaticString<24U> out{};
    auto put2 = [&out](std::uint32_t v) noexcept
    {
        (void)out.append_char(static_cast<char>('0' + ((v / 10U) % 10U)));
        (void)out.append_char(static_cast<char>('0' + (v % 10U)));
    };
    put2(yr / 100U);
    put2(yr % 100U);
    (void)out.append_char('-');
    put2(m);
    (void)out.append_char('-');
    put2(d);
    (void)out.append_char('T');
    put2(hh);
    (void)out.append_char(':');
    put2(mm);
    (void)out.append_char(':');
    put2(ss);
    (void)out.append_char('Z');
    return WriteText(out.view());
}

foundation::Status GpxTrackLogger::StartTrack(std::string_view filePath, std::string_view trackName,
                                              const GpxOutputSink& sink,
                                              std::uint32_t checkpointEveryPoints) noexcept
{
    if (m_active)
    {
        return foundation::StatusCode::AlreadyExists;
    }
    if (filePath.empty() || sink.append == nullptr)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_sink = sink;
    m_activePath.clear();
    (void)m_activePath.assign(filePath);
    m_checkpointInterval = checkpointEveryPoints;
    m_pointsSinceCheckpoint = 0U;
    m_hasLastPoint = false;
    m_stats = GpxTrackStats{};

    foundation::Status st = WriteText("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    if (!st.is_ok())
    {
        return st;
    }
    st = WriteText("<gpx version=\"1.1\" creator=\"Gearbox6\">\n  <trk>\n    <name>");
    if (!st.is_ok())
    {
        return st;
    }
    st = WriteXmlEscaped(trackName);
    if (!st.is_ok())
    {
        return st;
    }
    st = WriteText("</name>\n    <trkseg>\n");
    if (!st.is_ok())
    {
        return st;
    }

    m_active = true;
    m_segmentOpen = true;
    m_stats.segmentCount = 1U;
    m_stats.recording = true;
    m_stats.paused = false;
    return foundation::Status::ok();
}

foundation::Status GpxTrackLogger::RecordPointStats(const GeoPointE7& point) noexcept
{
    if (m_hasLastPoint)
    {
        const auto dist = NavigationBroker::HaversineDistanceMeters(m_lastPoint, point);
        if (dist.has_value())
        {
            m_stats.totalDistanceMeters += dist.value();
        }
        if (m_lastPoint.hasAltitude && point.hasAltitude && point.altMm > m_lastPoint.altMm)
        {
            m_stats.totalAscentMeters +=
                static_cast<double>(point.altMm - m_lastPoint.altMm) / 1000.0;
        }
    }
    m_lastPoint = point;
    m_hasLastPoint = true;
    m_stats.pointCount += 1U;
    m_pointsSinceCheckpoint += 1U;
    if (m_checkpointInterval > 0U && m_pointsSinceCheckpoint >= m_checkpointInterval)
    {
        m_pointsSinceCheckpoint = 0U;
        if (m_sink.sync != nullptr)
        {
            return m_sink.sync(m_sink.context);
        }
    }
    return foundation::Status::ok();
}

foundation::Status GpxTrackLogger::WritePointTag(std::string_view tag, std::int32_t scaled,
                                                 std::uint8_t fracDigits) noexcept
{
    foundation::Status st = WriteText("        <");
    if (st.is_ok()) { st = WriteText(tag); }
    if (st.is_ok()) { st = WriteText(">"); }
    if (st.is_ok()) { st = WriteScaledInt(scaled, fracDigits); }
    if (st.is_ok()) { st = WriteText("</"); }
    if (st.is_ok()) { st = WriteText(tag); }
    return st.is_ok() ? WriteText(">\n") : st;
}

foundation::Status GpxTrackLogger::AppendPoint(const GeoPointE7& point, std::int64_t utcUnixSeconds,
                                               std::uint16_t hdopHundredths) noexcept
{
    if (!m_active || !m_segmentOpen)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (!point.IsValid())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    foundation::Status st = WriteText("      <trkpt lat=\"");
    if (st.is_ok()) { st = WriteScaledInt(point.latE7, 7U); }
    if (st.is_ok()) { st = WriteText("\" lon=\""); }
    if (st.is_ok()) { st = WriteScaledInt(point.lonE7, 7U); }
    if (st.is_ok()) { st = WriteText("\">\n"); }
    if (st.is_ok() && point.hasAltitude) { st = WritePointTag("ele", point.altMm, 3U); }
    if (st.is_ok() && utcUnixSeconds > 0LL)
    {
        st = WriteText("        <time>");
        if (st.is_ok()) { st = WriteIso8601Utc(utcUnixSeconds); }
        if (st.is_ok()) { st = WriteText("</time>\n"); }
    }
    if (st.is_ok() && hdopHundredths > 0U && hdopHundredths < 9999U)
    {
        st = WritePointTag("hdop", static_cast<std::int32_t>(hdopHundredths), 2U);
    }
    if (st.is_ok()) { st = WriteText("      </trkpt>\n"); }
    return st.is_ok() ? RecordPointStats(point) : st;
}

foundation::Status GpxTrackLogger::PauseSegment() noexcept
{
    if (!m_active || !m_segmentOpen)
    {
        return foundation::StatusCode::InvalidState;
    }
    const foundation::Status st = WriteText("    </trkseg>\n");
    if (!st.is_ok())
    {
        return st;
    }
    m_segmentOpen = false;
    m_stats.paused = true;
    m_hasLastPoint = false;
    return (m_sink.sync != nullptr) ? m_sink.sync(m_sink.context) : foundation::Status::ok();
}

foundation::Status GpxTrackLogger::ResumeNewSegment() noexcept
{
    if (!m_active || m_segmentOpen)
    {
        return foundation::StatusCode::InvalidState;
    }
    const foundation::Status st = WriteText("    <trkseg>\n");
    if (!st.is_ok())
    {
        return st;
    }
    m_segmentOpen = true;
    m_stats.paused = false;
    m_stats.segmentCount += 1U;
    return foundation::Status::ok();
}

foundation::Expected<GpxTrackStats> GpxTrackLogger::Finalize() noexcept
{
    if (!m_active)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    if (m_segmentOpen)
    {
        const foundation::Status st = WriteText("    </trkseg>\n");
        if (!st.is_ok())
        {
            return foundation::unexpected(st);
        }
        m_segmentOpen = false;
    }
    const foundation::Status endSt = WriteText("  </trk>\n</gpx>\n");
    if (!endSt.is_ok())
    {
        return foundation::unexpected(endSt);
    }
    if (m_sink.sync != nullptr)
    {
        const foundation::Status syncSt = m_sink.sync(m_sink.context);
        if (!syncSt.is_ok())
        {
            return foundation::unexpected(syncSt);
        }
    }
    m_active = false;
    m_stats.recording = false;
    m_stats.paused = false;
    return m_stats;
}

} // namespace gbx::environment::navigation_service
