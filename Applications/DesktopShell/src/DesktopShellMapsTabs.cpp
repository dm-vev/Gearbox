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
    ov.pins[0U] = {static_cast<std::int16_t>(50 - st.panX),
                   static_cast<std::int16_t>(-34 - st.panY), 0U, "K3PL"};
    ov.pins[1U] = {static_cast<std::int16_t>(-104 - st.panX),
                   static_cast<std::int16_t>(24 - st.panY), 1U, "R4MX"};
    ov.pinCount = 2U;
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
    sc.mapOverlay.sats = 9U;
    sc.mapOverlay.sdBadge = FormatSdBadge(st, sc);
    sc.mapOverlay.cacheSize = "148 MB";
    if (routeMode)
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
    else
    {
        PopulateMapPins(st, sc.mapOverlay);
    }
    auto& vn = b.Tree().Node(vp);
    vn.i0 = st.panX;
    vn.i1 = st.panY;
    vn.i2 = static_cast<std::int32_t>(st.viewer.GetZoom());
    vn.userData = &sc.mapOverlay;
    b.SetTexts(vp, "Maps · z14", "148 MB", ScaleLabelForZoom(st.viewer.GetZoom()));
}

void BuildPinsTabNodes(const DesktopShell& shell, const MapsViewState& st, UiBuilder& b,
                       NodeId body) noexcept
{
    AddTabStrip(b, body, {"Map", "Route", "Pins", "GPS"}, kTabPins);
    const std::size_t total = kSeedPins.size() + st.customPinCount;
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
        if (idx < kSeedPins.size())
        {
            rn.icon = kSeedPins[idx].icon;
            b.SetTexts(row, kSeedPins[idx].name, kSeedPins[idx].distBearing, kSeedPins[idx].coords);
        }
        else
        {
            const auto& cp = st.customPins[idx - kSeedPins.size()];
            rn.icon = E72IconId::Maps;
            b.SetTexts(row, cp.name.view(), "0 m C", cp.coords.view());
        }
    }
    auto& sn = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 48, 6, 166));
    sn.i0 = static_cast<std::int32_t>(kVisiblePinRows);
    sn.i1 = static_cast<std::int32_t>(std::max<std::size_t>(total, kVisiblePinRows));
    sn.i2 = static_cast<std::int32_t>(first);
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
