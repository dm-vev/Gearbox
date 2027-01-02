// Gearbox6 OS | DesktopShell | Waypoints, track selection, and projection.
#include "DesktopShellMapsState.hpp"
namespace gbx::apps::desktop_shell::views::maps_detail
{
void BuildPinsTabNodes(const DesktopShell& shell, const MapsViewState& st, UiBuilder& b,
                       NodeId body) noexcept
{
    AddTabStrip(b, body, {"Map", "Route", "Pins", "GPS"}, kTabPins);
    const std::size_t seedN = st.liveMode ? 0U : kSeedPins.size();
    const std::size_t total = seedN + st.Viewer().GetWaypointCount();
    if (st.liveMode && total == 0U)
    {
        const NodeId row = b.AddNode(body, UiNodeKind::ListRow, 42, UiSizeMode::Fixed);
        if (row != kInvalidNode)
        {
            b.Tree().Node(row).font = E72FontFace::Row17;
            b.SetTexts(row, st.pinsReady ? "No waypoints saved" : "Waypoint storage unavailable",
                       "", "Press W or Options -> Add waypoint");
        }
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
        rn.iconSize = E72IconSize::S24, rn.font = E72FontFace::Row17, rn.i0 = 1, rn.i1 = 1;
        rn.flags |= (idx == cur) ? kFlagSelected : kFlagNone;
        if (idx < seedN)
        {
            rn.icon = kSeedPins[idx].icon;
            b.SetTexts(row, kSeedPins[idx].name, kSeedPins[idx].distBearing, kSeedPins[idx].coords);
        }
        else
        {
            const auto& cp = st.Viewer().WaypointAt(idx - seedN);
            rn.icon = E72IconId::Maps;
            std::array<char, 48> buf{};
            foundation::BufferWriter w{buf};
            WriteCoordPart(w, cp.latE7, 'N', 'S');
            w.write("  ");
            WriteCoordPart(w, cp.lonE7, 'E', 'W');
            b.SetTexts(row, cp.name.view(), idx == cur && !st.notice.empty() ? st.notice : "Saved",
                       w.view());
        }
    }
    AddAppScrollbar(b, body, 48, 166, kVisiblePinRows, total, first);
}

void BuildMapDialog(const DesktopShell& shell, const MapsViewState& st, UiBuilder& b,
                    NodeId body) noexcept
{
    if (!st.browsing)
    {
        AddInfoRow(b, body, st.editing ? "Rename waypoint" : "Delete waypoint?", st.notice);
        if (st.editing)
            AddSymbianInput(b, body, st.draft.view(), "Name", true);
        else if (auto pin = st.Viewer().GetWaypointAt(shell.ActiveCursor()))
            AddInfoRow(b, body, "Name", pin->name.view());
        AddInfoRow(b, body, "Enter", st.editing ? "Save" : "Delete");
        AddInfoRow(b, body, "Back", "Cancel");
        return;
    }
    AddInfoRow(b, body, "GPX tracks", st.notice.empty() ? "/sd/maps/gpx/" : st.notice);
    const auto count = st.browser.Count();
    if (!count)
        return AddInfoRow(b, body, "No GPX tracks", "Back");
    const auto cur = std::min(shell.ActiveCursor(), count - 1);
    const auto first = cur < 4 ? 0 : cur - 3;
    for (std::size_t i = first; i < first + 4 && i < count; ++i)
    {
        const auto row = b.AddNode(body, UiNodeKind::ListRow, 42, UiSizeMode::Fixed);
        if (row == kInvalidNode)
            break;
        auto& node = b.Tree().Node(row);
        node.font = E72FontFace::Row17;
        if (i == cur)
            node.flags |= kFlagSelected;
        b.SetTexts(row, st.browser.Name(i));
    }
    AddAppScrollbar(b, body, 46, 168, 4, count, first);
}

static MapRoutePoint Project(const MapTileViewer& view, std::int32_t lat, std::int32_t lon) noexcept
{
    const auto center = view.GetCenterTile();
    const auto pt = MapTileViewer::LonLatToTile(lat, lon, view.GetZoom());
    const auto width = 256 << view.GetZoom();
    auto dx =
        static_cast<int>(pt.x * 256 + pt.pixelX) - static_cast<int>(center.x * 256 + center.pixelX);
    if (dx > width / 2)
        dx -= width;
    if (dx < -width / 2)
        dx += width;
    const auto dy =
        static_cast<int>(pt.y * 256 + pt.pixelY) - static_cast<int>(center.y * 256 + center.pixelY);
    return {static_cast<std::int16_t>(std::clamp<int>(dx, -1024, 1024)),
            static_cast<std::int16_t>(std::clamp<int>(dy, -1024, 1024))};
}

void ProjectPin(const MapTileViewer& view, MapOverlayData& overlay, std::int32_t lat,
                std::int32_t lon, std::uint8_t kind, std::string_view label) noexcept
{
    const auto p = Project(view, lat, lon);
    if (p.x >= -150 && p.x <= 134 && p.y >= -60 && p.y <= 68)
        overlay.pins[overlay.pinCount++] = {p.x, p.y, kind, label};
}

void PopulateTrack(const MapsViewState& st, MapOverlayData& overlay) noexcept
{
    const auto& track = st.track;
    overlay.routeBanner = overlay.routeEta = track.name.view();
    const auto n = std::min(track.count, overlay.route.size());
    overlay.routeCount = static_cast<std::uint8_t>(n);
    overlay.routeBreaks = 0;
    if (n < 2)
        return;
    std::size_t last = 0;
    for (std::size_t i = 0; i < n; ++i)
    {
        const auto index = i * (track.count - 1) / (n - 1);
        const auto& point = track.points[index];
        const auto p = Project(st.Viewer(), point.lat, point.lon);
        auto& dst = overlay.route[i];
        dst = {static_cast<std::int16_t>(160 + p.x), static_cast<std::int16_t>(96 + p.y)};
        for (std::size_t j = last + 1; j <= index; ++j)
            if (track.points[j].segment)
                overlay.routeBreaks |= static_cast<std::uint8_t>(1U << i);
        last = index;
    }
}
} // namespace gbx::apps::desktop_shell::views::maps_detail
