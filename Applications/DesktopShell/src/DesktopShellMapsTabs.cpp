/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellMapsTabs.cpp
 * Offline Maps viewport, route overlay, pins list with scrollbar, and GPS tab.
 */
#include "DesktopShellMapsState.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include "gbx/Applications/OfflineMaps/MapLiveOverlay.hpp"

namespace gbx::apps::desktop_shell::views::maps_detail
{
namespace
{

[[nodiscard]] std::string_view ScaleLabelForZoom(std::uint8_t z) noexcept
{
    static constexpr std::array<std::string_view, 8U> kScales{"5 km",  "2 km",  "1 km", "400 m",
                                                              "200 m", "100 m", "50 m", "25 m"};
    return kScales[(z <= 10U) ? 0U : std::min<std::size_t>(z - 10U, kScales.size() - 1U)];
}

[[nodiscard]] std::string_view FormatSdBadge(const MapsViewState& st, ViewScratch& sc) noexcept
{
    std::array<char, 32U> buf{};
    foundation::BufferWriter bw{buf};
    bw.write(st.topoLayer ? "SD:/maps/topo z" : "SD:/maps/osm z").write_u64(st.Viewer().GetZoom());
    (void)sc.labels[7U].assign(bw.view());
    return sc.labels[7U].view();
}

void PopulateMapPins(const MapsViewState& st, MapOverlayData& ov) noexcept
{
    const std::size_t livePins = st.Viewer().GetMeshPinCount();
    const bool seedPins =
        !st.liveMode &&
        (livePins == 2U && st.Viewer().GetMeshPinAt(0U).has_value() &&
         st.Viewer().GetMeshPinAt(0U)->nodeId == 101U && st.Viewer().GetMeshPinAt(1U).has_value() &&
         st.Viewer().GetMeshPinAt(1U)->nodeId == 102U);
    ov.pinCount = 0U;
    if (seedPins)
    {
        ov.pins[0U] = {static_cast<std::int16_t>(50 - st.panX),
                       static_cast<std::int16_t>(-34 - st.panY), 0U, "K3PL"};
        ov.pins[1U] = {static_cast<std::int16_t>(-104 - st.panX),
                       static_cast<std::int16_t>(24 - st.panY), 1U, "R4MX"};
        ov.pinCount = 2U;
    }
    if (st.liveMode)
    {
        const auto& view = st.Viewer();
        for (std::size_t i = 0; i < view.GetWaypointCount() && ov.pinCount < ov.pins.size(); ++i)
        {
            const auto& pin = view.WaypointAt(i);
            ProjectPin(view, ov, pin.latE7, pin.lonE7, 1, pin.name.view());
        }
        for (std::size_t i = 0; i < livePins && ov.pinCount < ov.pins.size(); ++i)
        {
            const auto& pin = view.MeshPinAt(i);
            ProjectPin(view, ov, pin.latE7, pin.lonE7, 0, pin.label.view());
        }
        const auto& gps = view.GetGpsFix();
        if (gps.valid && ov.pinCount < ov.pins.size())
            ProjectPin(view, ov, gps.latE7, gps.lonE7, 2, {});
        return;
    }
    if (st.panX || st.panY)
        ov.pins[ov.pinCount++] = {static_cast<std::int16_t>(-st.panX),
                                  static_cast<std::int16_t>(-st.panY), 2, ""};
    for (std::size_t i = 0; i < st.Viewer().GetWaypointCount() && ov.pinCount < ov.pins.size(); ++i)
    {
        const auto& pin = st.Viewer().WaypointAt(i);
        ProjectPin(st.Viewer(), ov, pin.latE7, pin.lonE7, 1, pin.name.view());
    }
}

} // namespace

void BuildMapOrRouteNodes(const MapsViewState& st, UiBuilder& b, NodeId body) noexcept
{
    const bool routeMode = (st.tab == kTabRoute);
    const NodeId vp = b.AddNode(body, UiNodeKind::MapViewport, 0, UiSizeMode::Fill);
    if (vp == kInvalidNode)
    {
        return;
    }
    auto& sc = SharedScratch();
    sc.mapOverlay = {};
    sc.mapOverlay.mode = routeMode ? 1U : 0U;
    sc.mapOverlay.gpsLocked = st.Viewer().GetGpsFix().valid;
    sc.mapOverlay.sats = st.liveMode ? 0U : 9U;
    sc.mapOverlay.headingDeg = st.headingDeg;
    sc.mapOverlay.sdBadge = FormatSdBadge(st, sc);
    sc.mapOverlay.cacheSize = st.liveMode ? st.cache.view() : "148 MB";
    if (routeMode)
    {
        if (st.liveMode)
        {
            PopulateLiveRoute(st, sc);
        }
        else
        {
            static constexpr std::array<std::array<std::int16_t, 2U>, 5U> kPts{
                {{148, 152}, {142, 118}, {152, 96}, {176, 62}, {184, 52}}};
            sc.mapOverlay.routeCount = st.routeActive ? 5U : 0U;
            for (std::size_t i = 0U; i < sc.mapOverlay.routeCount; ++i)
            {
                sc.mapOverlay.route[i] = {static_cast<std::int16_t>(kPts[i][0U] - st.panX),
                                          static_cast<std::int16_t>(kPts[i][1U] - st.panY)};
            }
            sc.mapOverlay.routeBanner =
                st.routeActive ? "240 m · Turn right · Danilovsky" : "No active route";
            sc.mapOverlay.routeEta =
                st.routeActive ? "Drive, 1.8 km, 6 min · 10:19" : "Options -> Toggle route";
        }
    }
    else
    {
        PopulateMapPins(st, sc.mapOverlay);
    }
    if (st.liveMode && st.track.count && st.routeActive)
        PopulateTrack(st, sc.mapOverlay);
    auto& vn = b.Tree().Node(vp);
    vn.i0 = st.panX, vn.i1 = st.panY, vn.i2 = static_cast<std::int32_t>(st.Viewer().GetZoom());
    if (st.liveMode)
    {
        auto c = st.Viewer().GetCenterTile();
        vn.i0 = static_cast<std::int32_t>(c.x * 256 + c.pixelX) - 160;
        vn.i1 = static_cast<std::int32_t>(c.y * 256 + c.pixelY) - 96;
    }
    vn.userData = &sc.mapOverlay;
    b.SetTexts(vp,
               st.liveMode ? (st.notice.empty() ? "Offline Maps" : st.notice)
                           : "Derbenevskaya Embankment",
               st.liveMode ? st.cache.view() : "148 MB", ScaleLabelForZoom(st.Viewer().GetZoom()));
}

std::int32_t FloorDiv256(std::int32_t v) noexcept
{
    return (v >= 0) ? (v / 256) : ((v - 255) / 256);
}

bool ReadLiveTileRow(const void* ctx, std::uint8_t zoom, std::int32_t worldX, std::int32_t worldY,
                     std::uint16_t* dst, std::int32_t w) noexcept
{
    const auto* ov = static_cast<const offline_maps::MapLiveOverlay*>(ctx);
    if (!dst || w <= 0)
    {
        return false;
    }
    const std::int32_t tyS = FloorDiv256(worldY);
    const auto rowY = static_cast<std::uint16_t>(worldY - tyS * 256);
    const auto tileY = static_cast<std::uint32_t>(std::max<std::int32_t>(tyS, 0));
    std::array<std::uint16_t, 256U> tileRow{};

    for (std::int32_t outX = 0; outX < w;)
    {
        const std::int32_t wx = worldX + outX, txS = FloorDiv256(wx);
        const auto col = static_cast<std::size_t>(wx - txS * 256);
        const auto tileX = static_cast<std::uint32_t>(std::max<std::int32_t>(txS, 0));
        const std::size_t take =
            std::min<std::size_t>(256U - col, static_cast<std::size_t>(w - outX));
        if (ov)
        {
            (void)ov->ReadOrFallbackTileRow(zoom, tileX, tileY, rowY, tileRow);
            std::copy_n(tileRow.data() + col, take, dst + outX);
        }
        else
            std::fill_n(dst + outX, take, std::uint16_t{0xF79E});
        outX += static_cast<std::int32_t>(take);
    }
    return true;
}

void PatchLiveTelemetryLabels(const LiveGnssSnapshot& g, const offline_maps::MapLiveOverlay* maps,
                              ViewScratch& sc, MapOverlayData& ov) noexcept
{
    std::array<char, 32U> tb{};
    (void)sc.labels[0U].assign(
        foundation::BufferWriter{tb}.write("Fix: 3D · ").write_u64(g.satellites).view());
    tb.fill('\0');
    foundation::BufferWriter latW{tb};
    WriteCoordPart(latW, g.latMicroDeg * 10, 'N', 'S');
    (void)sc.labels[1U].assign(latW.view());
    tb.fill('\0');
    foundation::BufferWriter lonW{tb};
    WriteCoordPart(lonW, g.lonMicroDeg * 10, 'E', 'W');
    (void)sc.labels[2U].assign(lonW.view());
    tb.fill('\0');
    (void)sc.labels[3U].assign(
        foundation::BufferWriter{tb}.write("Alt: ").write_i64(g.altMm / 1000).write(" m").view());
    tb.fill('\0');
    (void)sc.labels[4U].assign(foundation::BufferWriter{tb}
                                   .write("Speed: ")
                                   .write_u64(ov.speedTenths / 10U)
                                   .write(".")
                                   .write_u64(ov.speedTenths % 10U)
                                   .write(" km/h")
                                   .view());
    tb.fill('\0');
    const bool rec = maps && maps->RecordingMode() == offline_maps::TrackRecordMode::Recording;
    (void)sc.labels[5U].assign(rec ? foundation::BufferWriter{tb}
                                         .write("GPX: REC ")
                                         .write_u64(maps->RecordedPointCount())
                                         .view()
                                   : std::string_view{"GPX: Idle"});
    for (std::size_t i = 0U; i < 6U; ++i)
    {
        ov.telemetry[i] = sc.labels[i].view();
    }
}

void PatchLiveMapOverlay(const DesktopShell& shell) noexcept
{
    const auto* ctx = shell.LiveContext();
    const bool hasLiveGnss = shell.LiveGnss().hasFix;
    const auto* maps = (ctx != nullptr) ? ctx->maps : nullptr;
    if (!hasLiveGnss && ctx == nullptr)
    {
        return;
    }
    auto& sc = SharedScratch();
    auto& ov = sc.mapOverlay;
    ov.readTileRow = &ReadLiveTileRow;
    ov.tileCtx = maps;
    if (maps != nullptr)
    {
        if (maps->RecordingMode() == offline_maps::TrackRecordMode::Recording)
        {
            std::array<char, 32U> bb{};
            (void)sc.labels[7U].assign(foundation::BufferWriter{bb}
                                           .write("GPX REC ")
                                           .write_u64(maps->RecordedPointCount())
                                           .view());
            ov.sdBadge = sc.labels[7U].view();
        }
    }
    if (hasLiveGnss)
    {
        const auto& g = shell.LiveGnss();
        ov.gpsLocked = true;
        ov.sats = g.satellites;
        ov.altM = static_cast<std::int16_t>(std::clamp<std::int32_t>(g.altMm / 1000, -500, 12000));
        ov.speedTenths =
            static_cast<std::uint16_t>((static_cast<std::uint32_t>(g.speedCmPerSec) * 36U) / 100U);
        if (maps != nullptr && maps->Telemetry().hasFix)
        {
            ov.headingDeg = maps->Telemetry().headingDeg;
        }
        if (ov.mode == 2U)
        {
            PatchLiveTelemetryLabels(g, maps, sc, ov);
        }
    }
    else if (maps != nullptr && ov.mode == 2U)
    {
        ov.gpsLocked = false;
        ov.sats = maps->Telemetry().satellitesInView;
        ov.telemetry = {"Fix: Searching", "Lat: --",   "Lon: --",
                        "Alt: --",        "Speed: --", "GPX: Idle"};
    }
}

void BuildGpsTabNodes(const MapsViewState& st, UiBuilder& b, NodeId body) noexcept
{
    const NodeId vp = b.AddNode(body, UiNodeKind::MapViewport, 0, UiSizeMode::Fill);
    if (vp == kInvalidNode)
    {
        return;
    }
    auto& sc = SharedScratch();
    sc.mapOverlay = {};
    sc.mapOverlay.mode = 2U;
    sc.mapOverlay.headingDeg = st.headingDeg;
    sc.mapOverlay.sdBadge = FormatSdBadge(st, sc);
    if (st.liveMode)
    {
        sc.mapOverlay.gpsLocked = false;
        sc.mapOverlay.sats = 0U;
        sc.mapOverlay.cacheSize = st.cache.view();
        sc.mapOverlay.telemetry = {"Fix: Searching", "Lat: --",   "Lon: --",
                                   "Alt: --",        "Speed: --", "GPX: Idle"};
    }
    else
    {
        sc.mapOverlay.gpsLocked = true;
        sc.mapOverlay.sats = 9U;
        sc.mapOverlay.altM = 156;
        sc.mapOverlay.speedTenths = 42U;
        sc.mapOverlay.cacheSize = "148 MB";
        sc.mapOverlay.telemetry = {"Fix: 3D · 9/12", "55.7558° N",      "37.6173° E",
                                   "Alt: 156 m",     "Speed: 4.2 km/h", "SD cache: 148 MB"};
    }
    b.Tree().Node(vp).userData = &sc.mapOverlay;
}

} // namespace gbx::apps::desktop_shell::views::maps_detail
