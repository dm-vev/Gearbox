/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   MapTileViewer.hpp
 *
 * Zero-heap offline slippy-tile map state with integer Mercator math, GPS fix
 * tracking, stale-expiring LoRa mesh node pins, waypoints, and sealed
 * CRC-32 checkpoint persistence.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::offline_maps
{

/// Web Mercator slippy-map tile coordinate and intra-tile pixel offset.
struct TileCoord
{
    std::uint8_t zoom{0U};    ///< Zoom level (`0..kMaxZoom`).
    std::uint32_t x{0U};      ///< Tile column index at `zoom`.
    std::uint32_t y{0U};      ///< Tile row index at `zoom`.
    std::uint16_t pixelX{0U}; ///< Intra-tile X offset in pixels (`0..255`).
    std::uint16_t pixelY{0U}; ///< Intra-tile Y offset in pixels (`0..255`).
};

/// Visible tile index bounds for the 320x204 map viewport.
struct ViewportBounds
{
    std::int32_t centerLatE7{0}; ///< Viewport center latitude (degrees * 1e7).
    std::int32_t centerLonE7{0}; ///< Viewport center longitude (degrees * 1e7).
    std::uint8_t zoom{0U};       ///< Active zoom level.
    std::uint32_t minTileX{0U};  ///< Westernmost visible tile column.
    std::uint32_t maxTileX{0U};  ///< Easternmost visible tile column.
    std::uint32_t minTileY{0U};  ///< Northernmost visible tile row.
    std::uint32_t maxTileY{0U};  ///< Southernmost visible tile row.
};

/// Cached GNSS position fix displayed on the map canvas.
struct GpsFix
{
    std::int32_t latE7{0};            ///< Latitude in degrees * 1e7.
    std::int32_t lonE7{0};            ///< Longitude in degrees * 1e7.
    std::int32_t altitudeMeters{0};   ///< Altitude above MSL in meters.
    std::uint16_t accuracyMeters{0U}; ///< Horizontal accuracy estimate in meters.
    std::uint64_t timestampSec{0U};   ///< Fix timestamp (epoch seconds).
    bool valid{false};                ///< True when fix coordinates are valid.
};

/// Geotagged LoRa mesh node marker overlaid on the map.
struct MeshNodePin
{
    std::uint32_t nodeId{0U};              ///< Mesh node identifier.
    foundation::StaticString<15U> label{}; ///< Short display label.
    std::int32_t latE7{0};                 ///< Node latitude (degrees * 1e7).
    std::int32_t lonE7{0};                 ///< Node longitude (degrees * 1e7).
    std::int16_t rssiDbm{-120};            ///< Last observed RSSI in dBm.
    std::uint64_t lastSeenSec{0U};         ///< Last packet timestamp (seconds).
};

/// User-saved geographic waypoint bookmark.
struct Waypoint
{
    std::uint32_t id{0U};                 ///< Monotonic non-zero waypoint ID.
    foundation::StaticString<23U> name{}; ///< User-assigned waypoint name.
    std::int32_t latE7{0};                ///< Waypoint latitude (degrees * 1e7).
    std::int32_t lonE7{0};                ///< Waypoint longitude (degrees * 1e7).
    std::uint8_t zoom{12U};               ///< Preferred zoom when centering.
};

/// Zero-heap offline slippy-tile map state with integer Mercator math, GPS fix tracking,
/// stale-expiring LoRa mesh node pins, waypoints, and CRC-32 checkpoint persistence.
class MapTileViewer
{
public:
    static constexpr std::uint32_t kCheckpointMagic = 0x4D415053U; // "MAPS"
    static constexpr std::uint32_t kSchemaVersion = 1U;
    static constexpr std::uint8_t kMinZoom = 0U;
    static constexpr std::uint8_t kMaxZoom = 18U;
    static constexpr std::int32_t kMaxLatE7 = 850511287;
    static constexpr std::int32_t kMaxLonE7 = 1800000000;
    static constexpr std::int32_t kTileSizePx = 256;
    static constexpr std::int32_t kViewportWidthPx = 320;
    static constexpr std::int32_t kViewportHeightPx = 204;
    static constexpr std::size_t kMaxMeshPins = 32U;
    static constexpr std::size_t kMaxWaypoints = 24U;

    MapTileViewer() noexcept = default;

    /// Clamps latitude to the Web Mercator domain (`+-85.0511287` degrees).
    [[nodiscard]] static std::int32_t ClampLatitudeE7(std::int32_t latE7) noexcept
    {
        return std::clamp(latE7, -kMaxLatE7, kMaxLatE7);
    }
    /// Wraps longitude into `[-180, +180)` degrees in `1e-7` degree units.
    [[nodiscard]] static std::int32_t WrapLongitudeE7(std::int32_t lonE7) noexcept
    {
        constexpr std::int64_t kSpan = 3600000000LL;
        const std::int64_t v = (static_cast<std::int64_t>(lonE7) + kMaxLonE7) % kSpan;
        return static_cast<std::int32_t>((v < 0LL ? v + kSpan : v) - kMaxLonE7);
    }
    [[nodiscard]] static std::uint8_t ClampZoom(std::uint8_t z) noexcept
    {
        return std::clamp(z, kMinZoom, kMaxZoom);
    }
    /// Projects fixed-point lat/lon to Web Mercator tile index and pixel offset.
    [[nodiscard]] static TileCoord LonLatToTile(std::int32_t latE7, std::int32_t lonE7,
                                                std::uint8_t zoom) noexcept;

    void SetCenter(std::int32_t latE7, std::int32_t lonE7) noexcept
    {
        m_centerLatE7 = ClampLatitudeE7(latE7);
        m_centerLonE7 = WrapLongitudeE7(lonE7);
    }
    void SetZoom(std::uint8_t zoom) noexcept { m_zoom = ClampZoom(zoom); }
    [[nodiscard]] bool ZoomIn() noexcept { return m_zoom < kMaxZoom ? (++m_zoom, true) : false; }
    [[nodiscard]] bool ZoomOut() noexcept { return m_zoom > kMinZoom ? (--m_zoom, true) : false; }
    /// Translates the map center by `(deltaX, deltaY)` screen pixels at the current zoom.
    void PanPixels(std::int32_t deltaX, std::int32_t deltaY) noexcept;

    [[nodiscard]] std::int32_t GetCenterLatE7() const noexcept { return m_centerLatE7; }
    [[nodiscard]] std::int32_t GetCenterLonE7() const noexcept { return m_centerLonE7; }
    [[nodiscard]] std::uint8_t GetZoom() const noexcept { return m_zoom; }
    [[nodiscard]] TileCoord GetCenterTile() const noexcept
    {
        return LonLatToTile(m_centerLatE7, m_centerLonE7, m_zoom);
    }
    [[nodiscard]] ViewportBounds GetViewportBounds() const noexcept;

    void UpdateGpsFix(const GpsFix& fix) noexcept
    {
        m_gpsFix = fix;
        m_gpsFix.latE7 = ClampLatitudeE7(fix.latE7);
        m_gpsFix.lonE7 = WrapLongitudeE7(fix.lonE7);
    }
    void ClearGpsFix() noexcept { m_gpsFix = GpsFix{}; }
    [[nodiscard]] const GpsFix& GetGpsFix() const noexcept { return m_gpsFix; }
    [[nodiscard]] foundation::Status CenterOnGps() noexcept
    {
        if (!m_gpsFix.valid)
        {
            return foundation::Status{foundation::StatusCode::NotFound};
        }
        SetCenter(m_gpsFix.latE7, m_gpsFix.lonE7);
        return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Status UpsertMeshPin(std::uint32_t id, std::string_view label,
                                                   std::int32_t lat, std::int32_t lon,
                                                   std::int16_t rssi, std::uint64_t seen) noexcept;
    [[nodiscard]] foundation::Status RemoveMeshPin(std::uint32_t id) noexcept
    {
        for (std::size_t i = 0U; i < m_meshPinCount; ++i)
        {
            if (m_meshPins[i].nodeId == id)
            {
                m_meshPins[i] = m_meshPins[--m_meshPinCount];
                m_meshPins[m_meshPinCount] = MeshNodePin{};
                return foundation::Status::ok();
            }
        }
        return foundation::Status{foundation::StatusCode::NotFound};
    }
    std::size_t ExpireStalePins(std::uint64_t nowSec, std::uint64_t maxAgeSec) noexcept
    {
        std::size_t removed = 0U;
        for (std::size_t i = 0U; i < m_meshPinCount;)
        {
            if (nowSec >= m_meshPins[i].lastSeenSec &&
                (nowSec - m_meshPins[i].lastSeenSec) > maxAgeSec)
            {
                m_meshPins[i] = m_meshPins[--m_meshPinCount];
                m_meshPins[m_meshPinCount] = MeshNodePin{};
                ++removed;
            }
            else
            {
                ++i;
            }
        }
        return removed;
    }
    [[nodiscard]] std::size_t GetMeshPinCount() const noexcept { return m_meshPinCount; }
    [[nodiscard]] foundation::Expected<MeshNodePin> GetMeshPinAt(std::size_t i) const noexcept
    {
        return i < m_meshPinCount
                   ? foundation::Expected<MeshNodePin>{m_meshPins[i]}
                   : foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }

    [[nodiscard]] foundation::Expected<std::uint32_t> SaveWaypoint(std::string_view name,
                                                                   std::int32_t latE7,
                                                                   std::int32_t lonE7,
                                                                   std::uint8_t zoom) noexcept;
    [[nodiscard]] foundation::Status UpdateWaypoint(std::uint32_t id, std::string_view name,
                                                    std::int32_t lat, std::int32_t lon,
                                                    std::uint8_t zoom) noexcept;
    [[nodiscard]] std::uint32_t NextWaypointId() const noexcept { return m_nextWaypointId; }
    [[nodiscard]] const Waypoint& WaypointAt(std::size_t index) const noexcept
    {
        return m_waypoints[index];
    }
    [[nodiscard]] const MeshNodePin& MeshPinAt(std::size_t index) const noexcept
    {
        return m_meshPins[index];
    }
    [[nodiscard]] foundation::Status DeleteWaypoint(std::uint32_t id) noexcept
    {
        for (std::size_t i = 0U; i < m_waypointCount; ++i)
        {
            if (m_waypoints[i].id == id)
            {
                for (std::size_t j = i + 1U; j < m_waypointCount; ++j)
                {
                    m_waypoints[j - 1U] = m_waypoints[j];
                }
                m_waypoints[--m_waypointCount] = Waypoint{};
                return foundation::Status::ok();
            }
        }
        return foundation::Status{foundation::StatusCode::NotFound};
    }
    [[nodiscard]] foundation::Status CenterOnWaypoint(std::uint32_t id) noexcept
    {
        for (std::size_t i = 0U; i < m_waypointCount; ++i)
        {
            if (m_waypoints[i].id == id)
            {
                SetCenter(m_waypoints[i].latE7, m_waypoints[i].lonE7);
                SetZoom(m_waypoints[i].zoom);
                return foundation::Status::ok();
            }
        }
        return foundation::Status{foundation::StatusCode::NotFound};
    }
    [[nodiscard]] std::size_t GetWaypointCount() const noexcept { return m_waypointCount; }
    [[nodiscard]] foundation::Expected<Waypoint> GetWaypointAt(std::size_t i) const noexcept
    {
        return i < m_waypointCount
                   ? foundation::Expected<Waypoint>{m_waypoints[i]}
                   : foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }

    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept;

private:
    friend class MapPinStorage;
    static constexpr std::int64_t kQ24Scale = 16777216LL;
    [[nodiscard]] static std::int64_t LatE7ToMercatorQ24(std::int32_t latE7) noexcept;
    [[nodiscard]] static std::int32_t MercatorQ24ToLatE7(std::int64_t mercQ24) noexcept;
    [[nodiscard]] static std::int64_t WorldPixelsAtZoom(std::uint8_t zoom) noexcept
    {
        return static_cast<std::int64_t>(kTileSizePx) << ClampZoom(zoom);
    }

    std::int32_t m_centerLatE7{0};
    std::int32_t m_centerLonE7{0};
    std::uint8_t m_zoom{12U};
    GpsFix m_gpsFix{};
    std::array<MeshNodePin, kMaxMeshPins> m_meshPins{};
    std::size_t m_meshPinCount{0U};
    std::array<Waypoint, kMaxWaypoints> m_waypoints{};
    std::size_t m_waypointCount{0U};
    std::uint32_t m_nextWaypointId{1U};
};

} // namespace gbx::apps::offline_maps
