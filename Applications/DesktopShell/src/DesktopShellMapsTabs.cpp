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
    bw.write(st.topoLayer ? "SD:/maps/topo z" : "SD:/maps/osm z").write_u64(st.viewer.GetZoom());
    (void)sc.labels[7U].assign(bw.view());
    return sc.labels[7U].view();
}

void PopulateMapPins(const MapsViewState& st, MapOverlayData& ov) noexcept
{
    const std::size_t livePins = st.viewer.GetMeshPinCount();
    const bool seedPins =
        (livePins == 2U && st.viewer.GetMeshPinAt(0U).has_value() &&
         st.viewer.GetMeshPinAt(0U)->nodeId == 101U && st.viewer.GetMeshPinAt(1U).has_value() &&
         st.viewer.GetMeshPinAt(1U)->nodeId == 102U);
    ov.pinCount = 0U;
    if (seedPins)
    {
        ov.pins[0U] = {static_cast<std::int16_t>(50 - st.panX),
                       static_cast<std::int16_t>(-34 - st.panY), 0U, "K3PL"};
        ov.pins[1U] = {static_cast<std::int16_t>(-104 - st.panX),
                       static_cast<std::int16_t>(24 - st.panY), 1U, "R4MX"};
        ov.pinCount = 2U;
    }
    else
    {
        for (std::size_t i = 0U; i < livePins && ov.pinCount < 6U; ++i)
        {
            if (const auto pin = st.viewer.GetMeshPinAt(i); pin.has_value())
            {
                const std::int32_t dLat = (pin->latE7 - st.viewer.GetCenterLatE7()) / 200;
                const std::int32_t dLon = (pin->lonE7 - st.viewer.GetCenterLonE7()) / 200;
                const auto sx =
                    static_cast<std::int16_t>(std::clamp<std::int32_t>(dLon, -140, 140));
                const auto sy = static_cast<std::int16_t>(std::clamp<std::int32_t>(-dLat, -76, 76));
                ov.pins[ov.pinCount++] = {sx, sy, 0U, pin->label.view()};
            }
        }
    }
    if (st.panX != 0 || st.panY != 0)
    {
        ov.pins[ov.pinCount++] = {static_cast<std::int16_t>(-st.panX),
                                  static_cast<std::int16_t>(-st.panY), 2U, ""};
    }
    for (std::size_t i = 0U; i < st.customPinCount && ov.pinCount < 8U; ++i)
    {
        ov.pins[ov.pinCount++] = {static_cast<std::int16_t>(st.customPins[i].dx - st.panX),
                                  static_cast<std::int16_t>(st.customPins[i].dy - st.panY), 1U,
                                  st.customPins[i].name.view()};
    }
}

} // namespace

void BuildMapOrRouteNodes(const MapsViewState& st, UiBuilder& b, NodeId body) noexcept
{
    const bool routeMode = (st.tab == kTabRoute);
    AddTabStrip(b, body, {"Map", "Route", "Pins", "GPS"}, st.tab);
    const NodeId vp = b.AddNode(body, UiNodeKind::MapViewport, 0, UiSizeMode::Fill);
    if (vp == kInvalidNode)
    {
        return;
    }
    auto& sc = SharedScratch();
    sc.mapOverlay = {};
    sc.mapOverlay.mode = routeMode ? 1U : 0U;
    sc.mapOverlay.gpsLocked = st.viewer.GetGpsFix().valid;
    sc.mapOverlay.sats = st.liveMode ? (st.viewer.GetGpsFix().valid ? 4U : 0U) : 9U;
    sc.mapOverlay.sdBadge = FormatSdBadge(st, sc);
    sc.mapOverlay.cacheSize = st.liveMode ? "" : "148 MB";
    if (routeMode)
    {
        if (st.liveMode)
        {
            sc.mapOverlay.routeCount = 0U;
            sc.mapOverlay.routeBanner = "No active route";
            sc.mapOverlay.routeEta = "Press T for GPX track";
        }
        else
        {
            static constexpr std::array<std::array<std::int16_t, 2U>, 5U> kPts{
                {{74, 124}, {132, 92}, {184, 78}, {228, 114}, {244, 54}}};
            sc.mapOverlay.routeCount = st.routeActive ? 5U : 0U;
            for (std::size_t i = 0U; i < sc.mapOverlay.routeCount; ++i)
            {
                sc.mapOverlay.route[i] = {static_cast<std::int16_t>(kPts[i][0U] - st.panX),
                                          static_cast<std::int16_t>(kPts[i][1U] - st.panY)};
            }
            sc.mapOverlay.routeBanner =
                st.routeActive ? "240 m · Turn right · Danilovsky" : "No active route";
            sc.mapOverlay.routeEta =
                st.routeActive ? "1.8 km · 6 min · 10:19" : "Options -> Toggle route";
        }
    }
    else
    {
        PopulateMapPins(st, sc.mapOverlay);
    }
    auto& vn = b.Tree().Node(vp);
    vn.i0 = st.panX;
    vn.i1 = st.panY;
    vn.i2 = static_cast<std::int32_t>(st.viewer.GetZoom());
    vn.userData = &sc.mapOverlay;
    b.SetTexts(vp, st.liveMode ? "Maps" : "Maps · z14", st.liveMode ? "" : "148 MB",
               ScaleLabelForZoom(st.viewer.GetZoom()));
}

void BuildPinsTabNodes(const DesktopShell& shell, const MapsViewState& st, UiBuilder& b,
                       NodeId body) noexcept
{
    AddTabStrip(b, body, {"Map", "Route", "Pins", "GPS"}, kTabPins);
    const std::size_t seedN = st.liveMode ? 0U : kSeedPins.size();
    const std::size_t total = seedN + st.customPinCount;
    if (st.liveMode && total == 0U)
    {
        const NodeId emp = b.AddNode(body, UiNodeKind::Label, 40, UiSizeMode::Fixed);
        b.Tree().Node(emp).align = E72TextAlign::Center;
        b.SetTexts(emp, shell.Tr("No saved pins · Press W on Map", "Нет меток · W на карте"));
        return;
    }
    const std::size_t cur = (total > 0U) ? std::min(shell.ActiveCursor(), total - 1U) : 0U;
    const std::size_t first = (cur >= kVisiblePinRows) ? (cur - kVisiblePinRows + 1U) : 0U;
    for (std::size_t r = 0U; r < kVisiblePinRows && (first + r) < total; ++r)
    {
        const std::size_t idx = first + r;
        const NodeId row = b.AddNode(body, UiNodeKind::ListRow, 42, UiSizeMode::Fixed);
        if (row == kInvalidNode)
        {
            continue;
        }
        auto& rn = b.Tree().Node(row);
        rn.iconSize = E72IconSize::S24;
        rn.font = E72FontFace::Row17;
        rn.i0 = 1;
        rn.i1 = 1;
        rn.flags |= (idx == cur) ? kFlagSelected : kFlagNone;
        if (idx < seedN)
        {
            rn.icon = kSeedPins[idx].icon;
            b.SetTexts(row, kSeedPins[idx].name, kSeedPins[idx].distBearing, kSeedPins[idx].coords);
        }
        else
        {
            const auto& cp = st.customPins[idx - seedN];
            rn.icon = E72IconId::Maps;
            b.SetTexts(row, cp.name.view(), "0 m C", cp.coords.view());
        }
    }
    auto& sn = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 48, 6, 166));
    sn.i0 = static_cast<std::int32_t>(kVisiblePinRows);
    sn.i1 = static_cast<std::int32_t>(std::max<std::size_t>(total, kVisiblePinRows));
    sn.i2 = static_cast<std::int32_t>(first);
}

void WriteCoordPartTabs(foundation::BufferWriter& w, std::int32_t valE7, char posH,
                        char negH) noexcept
{
    const bool neg = (valE7 < 0);
    const std::int64_t a = neg ? -static_cast<std::int64_t>(valE7) : valE7;
    const auto frac = static_cast<std::uint64_t>((a / 1000LL) % 10000LL);
    const char h = neg ? negH : posH;
    w.write_u64(static_cast<std::uint64_t>(a / 10000000LL))
        .write(frac < 10ULL ? ".000" : (frac < 100ULL ? ".00" : (frac < 1000ULL ? ".0" : ".")))
        .write_u64(frac)
        .write("° ")
        .write(h == 'N' ? "N" : (h == 'S' ? "S" : (h == 'E' ? "E" : "W")));
}

std::int32_t FloorDiv256(std::int32_t v) noexcept
{
    return (v >= 0) ? (v / 256) : ((v - 255) / 256);
}

bool ReadLiveTileRow(const void* ctx, std::uint8_t zoom, std::int32_t worldX, std::int32_t worldY,
                     std::uint16_t* dst, std::int32_t w) noexcept
{
    const auto* ov = static_cast<const offline_maps::MapLiveOverlay*>(ctx);
    if (!ov || !dst || w <= 0)
    {
        return false;
    }
    const std::int32_t tyS = FloorDiv256(worldY);
    const auto rowY = static_cast<std::uint16_t>(worldY - tyS * 256);
    const auto tileY = static_cast<std::uint32_t>(std::max<std::int32_t>(tyS, 0));
    std::array<std::uint16_t, 256U> tileRow{};
    bool anyReal = false;
    for (std::int32_t outX = 0; outX < w;)
    {
        const std::int32_t wx = worldX + outX, txS = FloorDiv256(wx);
        const auto col = static_cast<std::size_t>(wx - txS * 256);
        const auto tileX = static_cast<std::uint32_t>(std::max<std::int32_t>(txS, 0));
        const std::size_t take =
            std::min<std::size_t>(256U - col, static_cast<std::size_t>(w - outX));
        if (ov->ReadOrFallbackTileRow(zoom, tileX, tileY, rowY, tileRow))
        {
            anyReal = true;
            std::copy_n(tileRow.data() + col, take, dst + outX);
        }
        else
        {
            std::fill_n(dst + outX, take, std::uint16_t{0xF79EU});
        }
        outX += static_cast<std::int32_t>(take);
    }
    return anyReal;
}

void PatchLiveTelemetryLabels(const LiveGnssSnapshot& g, const offline_maps::MapLiveOverlay* maps,
                              ViewScratch& sc, MapOverlayData& ov) noexcept
{
    std::array<char, 32U> tb{};
    (void)sc.labels[0U].assign(
        foundation::BufferWriter{tb}.write("Fix: 3D · ").write_u64(g.satellites).view());
    tb.fill('\0');
    foundation::BufferWriter latW{tb};
    WriteCoordPartTabs(latW, g.latMicroDeg * 10, 'N', 'S');
    (void)sc.labels[1U].assign(latW.view());
    tb.fill('\0');
    foundation::BufferWriter lonW{tb};
    WriteCoordPartTabs(lonW, g.lonMicroDeg * 10, 'E', 'W');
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
    if (!hasLiveGnss && maps == nullptr)
    {
        return;
    }
    auto& sc = SharedScratch();
    auto& ov = sc.mapOverlay;
    if (maps != nullptr)
    {
        ov.readTileRow = &ReadLiveTileRow;
        ov.tileCtx = maps;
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
    AddTabStrip(b, body, {"Map", "Route", "Pins", "GPS"}, kTabGps);
    const NodeId vp = b.AddNode(body, UiNodeKind::MapViewport, 0, UiSizeMode::Fill);
    if (vp == kInvalidNode)
    {
        return;
    }
    auto& sc = SharedScratch();
    sc.mapOverlay = {};
    sc.mapOverlay.mode = 2U;
    sc.mapOverlay.gpsLocked = true;
    sc.mapOverlay.sats = 9U;
    sc.mapOverlay.headingDeg = st.headingDeg;
    sc.mapOverlay.altM = 156;
    sc.mapOverlay.speedTenths = 42U;
    sc.mapOverlay.sdBadge = FormatSdBadge(st, sc);
    sc.mapOverlay.cacheSize = "148 MB";
    sc.mapOverlay.telemetry = {"Fix: 3D · 9/12", "55.7558° N",      "37.6173° E",
                               "Alt: 156 m",     "Speed: 4.2 km/h", "SD cache: 148 MB"};
    b.Tree().Node(vp).userData = &sc.mapOverlay;
}

} // namespace gbx::apps::desktop_shell::views::maps_detail
