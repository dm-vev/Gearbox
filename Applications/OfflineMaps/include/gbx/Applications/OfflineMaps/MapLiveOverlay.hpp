/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: OfflineMaps
 * File:   MapLiveOverlay.hpp
 *
 * Live wiring adapter for OfflineMaps connecting `MapTileViewer` to live
 * `api::navigation::GnssFix` telemetry, GPX track recording state, SD-card
 * OSM `.gbt` tile-row callbacks (`ReadTileRow`) with graceful procedural grid
 * fallback when no tiles exist on SD, and live LoRa Mesh node pins.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Zero hardcoded Moscow-only coordinates; gracefully renders grid fallback
 *     tiles when `IGbtTileReader` is absent or reports a tile miss.
 *   - Zero static mutable `.bss`/`.data`.
 *
 * Concurrency:
 *   - Single-threaded app-loop ownership per session.
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Navigation/GnssFix.hpp"
#include "gbx/Applications/OfflineMaps/MapStorage.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::offline_maps
{

/// @brief Callback interface reading one RGB565 scanline from an SD-card OSM `.gbt` tile.
class IGbtTileReader
{
public:
    virtual ~IGbtTileReader() noexcept = default;

    /// @brief Reads `outRow.size()` RGB565 pixels for tile `(zoom, tileX, tileY)` at row `rowY`.
    [[nodiscard]] virtual bool ReadTileRow(std::uint8_t zoom, std::uint32_t tileX,
                                           std::uint32_t tileY, std::uint16_t rowY,
                                           std::span<std::uint16_t> outRow) noexcept = 0;

    /// @brief Returns true if `/sd/maps/osm` holds an indexed tile archive.
    [[nodiscard]] virtual bool HasTileArchive() const noexcept = 0;
};

/// @brief Sink persisting GPX track points to `/sd/maps/gpx/*.gpx`.
class IGpxTrackSink
{
public:
    virtual ~IGpxTrackSink() noexcept = default;

    [[nodiscard]] virtual foundation::Status BeginTrack(std::string_view trackName) noexcept = 0;
    [[nodiscard]] virtual foundation::Status AppendTrackPoint(const GpsFix& fix) noexcept = 0;
    [[nodiscard]] virtual foundation::Status EndTrack() noexcept = 0;
};

/// @brief Live GPX expedition recorder state shown in the Maps GPS telemetry tab.
enum class TrackRecordMode : std::uint8_t
{
    Idle = 0U,
    Recording = 1U,
    Paused = 2U,
};

/// @brief Live telemetry snapshot accompanying `MapTileViewer`.
struct LiveGnssTelemetry
{
    std::uint8_t satellitesUsed{0U};
    std::uint8_t satellitesInView{0U};
    std::uint16_t hdopHundredths{9999U};
    std::uint16_t headingDeg{0U};
    std::uint32_t groundSpeedMmPerSec{0U};
    bool hasFix{false};
};

/// @brief Connects `MapTileViewer` to live GNSS fixes, GPX recording, `.gbt` tiles & mesh pins.
class MapLiveOverlay
{
public:
    explicit MapLiveOverlay(MapTileViewer& viewer, IGbtTileReader* tiles = nullptr,
                            IGpxTrackSink* gpxSink = nullptr,
                            IMapStorage* storage = nullptr) noexcept
        : m_viewer(viewer)
        , m_tiles(tiles)
        , m_gpxSink(gpxSink)
        , m_storage(storage)
    {
    }

    [[nodiscard]] MapTileViewer& Viewer() noexcept { return m_viewer; }
    [[nodiscard]] IMapStorage* Storage() const noexcept { return m_storage; }
    /// @brief Replaces or detaches the live `.gbt` SD tile reader callback.
    void SetTileReader(IGbtTileReader* tiles) noexcept { m_tiles = tiles; }

    /// @brief Replaces or detaches the GPX recording file sink.
    void SetGpxSink(IGpxTrackSink* gpxSink) noexcept { m_gpxSink = gpxSink; }

    /// @brief Ingests a live Layer-2 `GnssFix` from `NavigationBroker` / GPS daemon.
    void IngestGnssFix(const api::navigation::GnssFix& fix, std::uint64_t nowSec,
                       bool autoFollow) noexcept
    {
        m_telemetry.satellitesUsed = fix.satellites_used;
        m_telemetry.satellitesInView = fix.satellites_in_view;
        m_telemetry.hdopHundredths = fix.hdop_hundredths;
        m_telemetry.headingDeg = static_cast<std::uint16_t>(fix.heading_decidegrees / 10U);
        m_telemetry.groundSpeedMmPerSec = fix.ground_speed_mm_s;
        m_telemetry.hasFix = fix.has_position_fix();
        if (!fix.has_position_fix())
        {
            m_viewer.ClearGpsFix();
            return;
        }
        GpsFix local{};
        local.latE7 = fix.coordinate.latitude_e7;
        local.lonE7 = fix.coordinate.longitude_e7;
        local.altitudeMeters = fix.coordinate.altitude_mm / 1000;
        local.accuracyMeters = static_cast<std::uint16_t>(
            std::min<std::uint32_t>(fix.horizontal_accuracy_mm / 1000U, 65535U));
        local.timestampSec = nowSec;
        local.valid = true;
        m_viewer.UpdateGpsFix(local);
        if (autoFollow)
        {
            m_viewer.SetCenter(local.latE7, local.lonE7);
        }
        if (m_trackMode == TrackRecordMode::Recording && m_gpxSink != nullptr &&
            fix.is_track_recording_grade())
        {
            if (m_gpxSink->AppendTrackPoint(local).is_ok())
            {
                ++m_recordedPoints;
            }
        }
    }

    /// @brief Starts GPX recording on the attached sink.
    [[nodiscard]] foundation::Status StartGpxRecording(std::string_view trackName) noexcept
    {
        if (m_gpxSink == nullptr)
        {
            return foundation::Status{foundation::StatusCode::NotSupported};
        }
        if (const auto st = m_gpxSink->BeginTrack(trackName); !st.is_ok())
        {
            return st;
        }
        (void)m_trackName.assign(trackName);
        m_trackMode = TrackRecordMode::Recording;
        m_recordedPoints = 0U;
        return foundation::Status::ok();
    }

    void PauseGpxRecording() noexcept
    {
        if (m_trackMode == TrackRecordMode::Recording)
        {
            m_trackMode = TrackRecordMode::Paused;
        }
    }

    void ResumeGpxRecording() noexcept
    {
        if (m_trackMode == TrackRecordMode::Paused)
        {
            m_trackMode = TrackRecordMode::Recording;
        }
    }

    /// @brief Finalizes and closes the active GPX track file.
    [[nodiscard]] foundation::Status StopGpxRecording() noexcept
    {
        if (m_trackMode == TrackRecordMode::Idle)
        {
            return foundation::Status{foundation::StatusCode::InvalidState};
        }
        m_trackMode = TrackRecordMode::Idle;
        return (m_gpxSink != nullptr) ? m_gpxSink->EndTrack() : foundation::Status::ok();
    }

    /// @brief Reads one scanline from SD `.gbt` tiles, falling back to a crisp vector grid.
    /// @return True if served from a real SD `.gbt` tile; false if procedural fallback was drawn.
    [[nodiscard]] bool ReadOrFallbackTileRow(std::uint8_t zoom, std::uint32_t tileX,
                                             std::uint32_t tileY, std::uint16_t rowY,
                                             std::span<std::uint16_t> outRow) const noexcept
    {
        if (m_tiles != nullptr && m_tiles->HasTileArchive() &&
            m_tiles->ReadTileRow(zoom, tileX, tileY, rowY, outRow))
        {
            return true;
        }
        // Graceful offline fallback: subtle light cartographic grid with tile-border accents.
        constexpr std::uint16_t kPaperBg = 0xF79EU;
        constexpr std::uint16_t kGridLine = 0xDEFB;
        constexpr std::uint16_t kBorderLine = 0xBDD7U;
        const bool isRowBorder = (rowY == 0U || rowY == 255U);
        const bool isRowGrid = ((rowY & 31U) == 0U);
        for (std::size_t x = 0U; x < outRow.size(); ++x)
        {
            const bool isColBorder = (x == 0U || x == 255U);
            const bool isColGrid = ((x & 31U) == 0U);
            outRow[x] = (isRowBorder || isColBorder)
                            ? kBorderLine
                            : ((isRowGrid || isColGrid) ? kGridLine : kPaperBg);
        }
        return false;
    }

    /// @brief Ingests a live LoRa Mesh node position packet and expires stale pins.
    [[nodiscard]] foundation::Status
    IngestMeshNodePosition(std::uint32_t nodeId, std::string_view label, std::int32_t latE7,
                           std::int32_t lonE7, std::int16_t rssiDbm, std::uint64_t nowSec,
                           std::uint64_t maxAgeSec = 1800U) noexcept
    {
        (void)m_viewer.ExpireStalePins(nowSec, maxAgeSec);
        return m_viewer.UpsertMeshPin(nodeId, label, latE7, lonE7, rssiDbm, nowSec);
    }

    /// @brief Scrolls the combined pins/waypoints list cursor safely.
    void MovePinCursor(std::int32_t delta) noexcept
    {
        const std::size_t total = m_viewer.GetMeshPinCount() + m_viewer.GetWaypointCount();
        if (total == 0U)
        {
            m_pinCursor = 0U;
            return;
        }
        const std::int64_t next =
            std::clamp<std::int64_t>(static_cast<std::int64_t>(m_pinCursor) + delta, 0,
                                     static_cast<std::int64_t>(total - 1U));
        m_pinCursor = static_cast<std::size_t>(next);
    }

    [[nodiscard]] const LiveGnssTelemetry& Telemetry() const noexcept { return m_telemetry; }
    [[nodiscard]] TrackRecordMode RecordingMode() const noexcept { return m_trackMode; }
    [[nodiscard]] std::uint32_t RecordedPointCount() const noexcept { return m_recordedPoints; }
    [[nodiscard]] std::string_view ActiveTrackName() const noexcept { return m_trackName.view(); }
    [[nodiscard]] std::size_t PinCursor() const noexcept { return m_pinCursor; }

private:
    MapTileViewer& m_viewer;
    IGbtTileReader* m_tiles{nullptr};
    IGpxTrackSink* m_gpxSink{nullptr};
    IMapStorage* m_storage{};
    LiveGnssTelemetry m_telemetry{};
    TrackRecordMode m_trackMode{TrackRecordMode::Idle};
    foundation::StaticString<40U> m_trackName{};
    std::uint32_t m_recordedPoints{0U};
    std::size_t m_pinCursor{0U};
};

} // namespace gbx::apps::offline_maps
