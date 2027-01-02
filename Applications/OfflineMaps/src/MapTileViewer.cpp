/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   MapTileViewer.cpp
 *
 * Integer Q24 Web Mercator projection, slippy-tile viewport math, pin/waypoint
 * management, and atomic CRC-32 checkpoint codec for `MapTileViewer`.
 */

#include "gbx/Applications/OfflineMaps/MapTileViewer.hpp"

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::apps::offline_maps
{
namespace
{
// Exact Q24 normalized Web Mercator: round(2^24 * ln(tan(pi/4 + lat/2)) / pi), step 5 deg.
constexpr std::array<std::int32_t, 18U> kMercQ24 = {
    0,       466626,  936836,  1414351, 1903187, 2407834, 2933489,  3486378,  4074207,
    4706847, 5397406, 6164021, 7033021, 8044998, 9267731, 10828045, 13010416, 16722257,
};
constexpr std::int32_t kStepE7 = 50000000;
constexpr std::int32_t kLat85E7 = 850000000;
constexpr std::int64_t kLonSpanE7 = 3600000000LL;
constexpr std::size_t kHdrBytes = foundation::CheckpointHeader::kEncodedBytes;
using foundation::Status;
using foundation::StatusCode;

[[nodiscard]] bool ReadGps(foundation::BinaryReader& r, GpsFix& f) noexcept
{
    const auto lat = r.ReadU32(), lon = r.ReadU32(), alt = r.ReadU32();
    const auto acc = r.ReadU16();
    const auto ts = r.ReadU64();
    const auto v = r.ReadU8();
    if (!lat || !lon || !alt || !acc || !ts || !v || *v > 1U)
    {
        return false;
    }
    f = {static_cast<std::int32_t>(*lat),
         static_cast<std::int32_t>(*lon),
         static_cast<std::int32_t>(*alt),
         *acc,
         *ts,
         *v != 0U};
    return true;
}

[[nodiscard]] bool ReadPins(foundation::BinaryReader& r, MapTileViewer& c, std::size_t np) noexcept
{
    for (std::size_t i = 0U; i < np; ++i)
    {
        const auto id = r.ReadU32();
        const auto lbl = r.ReadLengthPrefixedString();
        const auto pLat = r.ReadU32();
        const auto pLon = r.ReadU32();
        const auto rssi = r.ReadU16();
        const auto seen = r.ReadU64();
        if (!id || !lbl || !pLat || !pLon || !rssi || !seen)
        {
            return false;
        }
        const auto st = c.UpsertMeshPin(*id, *lbl, static_cast<std::int32_t>(*pLat),
                                        static_cast<std::int32_t>(*pLon),
                                        static_cast<std::int16_t>(*rssi), *seen);
        if (!st.is_ok())
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool WriteState(foundation::BinaryWriter& w, std::int32_t cLat, std::int32_t cLon,
                              std::uint8_t zoom, std::uint32_t nextWp, const GpsFix& g,
                              std::size_t np, std::size_t nw) noexcept
{
    return w.WriteU32(static_cast<std::uint32_t>(cLat)).is_ok() &&
           w.WriteU32(static_cast<std::uint32_t>(cLon)).is_ok() && w.WriteU8(zoom).is_ok() &&
           w.WriteU32(nextWp).is_ok() && w.WriteU32(static_cast<std::uint32_t>(g.latE7)).is_ok() &&
           w.WriteU32(static_cast<std::uint32_t>(g.lonE7)).is_ok() &&
           w.WriteU32(static_cast<std::uint32_t>(g.altitudeMeters)).is_ok() &&
           w.WriteU16(g.accuracyMeters).is_ok() && w.WriteU64(g.timestampSec).is_ok() &&
           w.WriteU8(g.valid ? 1U : 0U).is_ok() &&
           w.WriteU8(static_cast<std::uint8_t>(np)).is_ok() &&
           w.WriteU8(static_cast<std::uint8_t>(nw)).is_ok();
}
} // namespace

std::int64_t MapTileViewer::LatE7ToMercatorQ24(std::int32_t latE7) noexcept
{
    const std::int32_t c = ClampLatitudeE7(latE7), a = (c < 0) ? -c : c;
    std::int64_t q = kQ24Scale;
    if (a < kLat85E7)
    {
        const auto i = static_cast<std::size_t>(a / kStepE7);
        q = kMercQ24[i] +
            (static_cast<std::int64_t>(kMercQ24[i + 1U] - kMercQ24[i]) * (a % kStepE7)) / kStepE7;
    }
    else
    {
        q = kMercQ24[17U] +
            (static_cast<std::int64_t>(kQ24Scale - kMercQ24[17U]) * (a - kLat85E7)) /
                (kMaxLatE7 - kLat85E7);
    }
    return (c < 0) ? -q : q;
}

std::int32_t MapTileViewer::MercatorQ24ToLatE7(std::int64_t mercQ24) noexcept
{
    const std::int64_t c = std::clamp(mercQ24, -kQ24Scale, kQ24Scale), a = (c < 0LL) ? -c : c;
    std::int32_t lat = kMaxLatE7;
    if (a < kMercQ24[17U])
    {
        for (std::size_t i = 0U; i < 17U; ++i)
        {
            if (a <= kMercQ24[i + 1U])
            {
                const std::int64_t d = kMercQ24[i + 1U] - kMercQ24[i];
                lat = static_cast<std::int32_t>(static_cast<std::int64_t>(i) * kStepE7 +
                                                ((a - kMercQ24[i]) * kStepE7) / d);
                break;
            }
        }
    }
    else
    {
        lat = kLat85E7 + static_cast<std::int32_t>(((a - kMercQ24[17U]) * (kMaxLatE7 - kLat85E7)) /
                                                   (kQ24Scale - kMercQ24[17U]));
    }
    return (c < 0LL) ? -lat : lat;
}

TileCoord MapTileViewer::LonLatToTile(std::int32_t latE7, std::int32_t lonE7,
                                      std::uint8_t zoom) noexcept
{
    const std::uint8_t z = ClampZoom(zoom);
    const std::int64_t wp = WorldPixelsAtZoom(z), mp = wp - 1LL;
    const std::int64_t wx = std::clamp(
        ((static_cast<std::int64_t>(WrapLongitudeE7(lonE7)) + kMaxLonE7) * wp) / kLonSpanE7,
        std::int64_t{0}, mp);
    const std::int64_t wy =
        std::clamp(((kQ24Scale - LatE7ToMercatorQ24(latE7)) * wp) / (std::int64_t{2} * kQ24Scale),
                   std::int64_t{0}, mp);
    return {z, static_cast<std::uint32_t>(wx / kTileSizePx),
            static_cast<std::uint32_t>(wy / kTileSizePx),
            static_cast<std::uint16_t>(wx % kTileSizePx),
            static_cast<std::uint16_t>(wy % kTileSizePx)};
}

void MapTileViewer::PanPixels(std::int32_t deltaX, std::int32_t deltaY) noexcept
{
    const std::int64_t w = WorldPixelsAtZoom(m_zoom);
    const std::int64_t cx =
        ((static_cast<std::int64_t>(m_centerLonE7) + kMaxLonE7) * w) / kLonSpanE7;
    // Wrap longitude across the antimeridian while clamping vertical Mercator projection.
    const std::int64_t nx = ((cx + deltaX) % w + w) % w;
    const std::int64_t dm = (static_cast<std::int64_t>(deltaY) * 2LL * kQ24Scale) / w;
    m_centerLonE7 = WrapLongitudeE7(static_cast<std::int32_t>((nx * kLonSpanE7) / w - kMaxLonE7));
    m_centerLatE7 = MercatorQ24ToLatE7(LatE7ToMercatorQ24(m_centerLatE7) - dm);
}

ViewportBounds MapTileViewer::GetViewportBounds() const noexcept
{
    const TileCoord c = GetCenterTile();
    const std::int64_t cx = static_cast<std::int64_t>(c.x) * kTileSizePx + c.pixelX;
    const std::int64_t cy = static_cast<std::int64_t>(c.y) * kTileSizePx + c.pixelY;
    const std::int64_t mt = (1LL << m_zoom) - 1LL;
    auto clampT = [mt](std::int64_t px)
    { return static_cast<std::uint32_t>(std::clamp(px / kTileSizePx, std::int64_t{0}, mt)); };
    return {m_centerLatE7,
            m_centerLonE7,
            m_zoom,
            clampT(cx - kViewportWidthPx / 2),
            clampT(cx + kViewportWidthPx / 2),
            clampT(cy - kViewportHeightPx / 2),
            clampT(cy + kViewportHeightPx / 2)};
}

Status MapTileViewer::UpsertMeshPin(std::uint32_t id, std::string_view label, std::int32_t lat,
                                    std::int32_t lon, std::int16_t rssi,
                                    std::uint64_t seen) noexcept
{
    std::size_t slot = m_meshPinCount;
    for (std::size_t i = 0U; i < m_meshPinCount; ++i)
    {
        if (m_meshPins[i].nodeId == id)
        {
            slot = i;
            break;
        }
    }
    if (slot >= kMaxMeshPins)
    {
        return Status{StatusCode::OutOfMemory};
    }
    MeshNodePin& p = m_meshPins[slot];
    p.nodeId = id;
    (void)p.label.assign(label);
    p.latE7 = ClampLatitudeE7(lat);
    p.lonE7 = WrapLongitudeE7(lon);
    p.rssiDbm = rssi;
    p.lastSeenSec = seen;
    m_meshPinCount += (slot == m_meshPinCount) ? 1U : 0U;
    return Status::ok();
}

foundation::Expected<std::uint32_t> MapTileViewer::SaveWaypoint(std::string_view name,
                                                                std::int32_t lat, std::int32_t lon,
                                                                std::uint8_t zoom) noexcept
{
    if (name.size() > 23 || !m_nextWaypointId || m_nextWaypointId == UINT32_MAX)
        return foundation::unexpected(Status{StatusCode::OutOfRange});
    if (name.empty() || m_waypointCount >= kMaxWaypoints)
    {
        return foundation::unexpected(
            Status{name.empty() ? StatusCode::InvalidArgument : StatusCode::OutOfMemory});
    }
    Waypoint& wp = m_waypoints[m_waypointCount++];
    wp.id = m_nextWaypointId++;
    (void)wp.name.assign(name);
    wp.latE7 = ClampLatitudeE7(lat);
    wp.lonE7 = WrapLongitudeE7(lon);
    wp.zoom = ClampZoom(zoom);
    return wp.id;
}

foundation::Expected<std::size_t>
MapTileViewer::SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    if (destination.size() < kHdrBytes)
    {
        return foundation::unexpected(Status{StatusCode::BufferTooSmall});
    }
    foundation::BinaryWriter w{destination.subspan(kHdrBytes)};
    bool ok = WriteState(w, m_centerLatE7, m_centerLonE7, m_zoom, m_nextWaypointId, m_gpsFix,
                         m_meshPinCount, m_waypointCount);
    for (std::size_t i = 0U; ok && i < m_meshPinCount; ++i)
    {
        const auto& p = m_meshPins[i];
        ok = w.WriteU32(p.nodeId).is_ok() && w.WriteLengthPrefixedString(p.label.view()).is_ok() &&
             w.WriteU32(static_cast<std::uint32_t>(p.latE7)).is_ok() &&
             w.WriteU32(static_cast<std::uint32_t>(p.lonE7)).is_ok() &&
             w.WriteU16(static_cast<std::uint16_t>(p.rssiDbm)).is_ok() &&
             w.WriteU64(p.lastSeenSec).is_ok();
    }
    for (std::size_t i = 0U; ok && i < m_waypointCount; ++i)
    {
        const auto& wp = m_waypoints[i];
        ok = w.WriteU32(wp.id).is_ok() && w.WriteLengthPrefixedString(wp.name.view()).is_ok() &&
             w.WriteU32(static_cast<std::uint32_t>(wp.latE7)).is_ok() &&
             w.WriteU32(static_cast<std::uint32_t>(wp.lonE7)).is_ok() && w.WriteU8(wp.zoom).is_ok();
    }
    const auto crc =
        ok ? foundation::Crc32::Compute(destination.subspan(kHdrBytes, w.BytesWritten())) : 0U;
    foundation::BinaryWriter h{destination.subspan(0U, kHdrBytes)};
    if (!ok || !h.WriteU32(kCheckpointMagic).is_ok() || !h.WriteU32(kSchemaVersion).is_ok() ||
        !h.WriteU32(static_cast<std::uint32_t>(w.BytesWritten())).is_ok() ||
        !h.WriteU32(crc).is_ok())
    {
        return foundation::unexpected(ok ? h.GetStatus() : w.GetStatus());
    }
    return kHdrBytes + w.BytesWritten();
}

Status MapTileViewer::RestoreCheckpoint(std::span<const std::uint8_t> env) noexcept
{
    const auto pl = foundation::CheckpointEnvelope::Verify(kCheckpointMagic, kSchemaVersion, env);
    if (!pl.has_value())
    {
        return pl.error();
    }
    foundation::BinaryReader r{pl.value()};
    MapTileViewer cand{};
    const auto lat = r.ReadU32();
    const auto lon = r.ReadU32();
    const auto zoom = r.ReadU8();
    const auto nextWp = r.ReadU32();
    const bool fixOk = (lat && lon && zoom && nextWp) && ReadGps(r, cand.m_gpsFix);
    const auto np = r.ReadU8(), nw = r.ReadU8();
    if (!fixOk || !np || !nw || *np > kMaxMeshPins || *nw > kMaxWaypoints ||
        !ReadPins(r, cand, *np))
    {
        return Status{StatusCode::CheckpointCorrupt};
    }
    cand.SetCenter(static_cast<std::int32_t>(*lat), static_cast<std::int32_t>(*lon));
    cand.SetZoom(*zoom);
    cand.m_nextWaypointId = *nextWp;
    for (std::size_t i = 0U; i < *nw; ++i)
    {
        const auto id = r.ReadU32();
        const auto nm = r.ReadLengthPrefixedString();
        const auto wl = r.ReadU32();
        const auto wo = r.ReadU32();
        const auto wz = r.ReadU8();
        if (!id || !nm || !wl || !wo || !wz)
        {
            return Status{StatusCode::CheckpointCorrupt};
        }
        Waypoint& wp = cand.m_waypoints[cand.m_waypointCount++];
        wp.id = *id;
        (void)wp.name.assign(*nm);
        wp.latE7 = ClampLatitudeE7(static_cast<std::int32_t>(*wl));
        wp.lonE7 = WrapLongitudeE7(static_cast<std::int32_t>(*wo));
        wp.zoom = ClampZoom(*wz);
    }
    if (!r.IsAtEnd())
    {
        return Status{StatusCode::CheckpointCorrupt};
    }
    // Commit decoded state only after verifying the entire payload is consumed cleanly.
    *this = cand;
    return Status::ok();
}
} // namespace gbx::apps::offline_maps
