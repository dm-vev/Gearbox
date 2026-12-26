#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

#include "gbx/Applications/OfflineMaps/MapTileViewer.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using api::graphics::e72::E72FontFace;
using api::graphics::e72::E72IconId;
using api::graphics::e72::E72IconSize;
using api::user_interface::tree::kFlagDarkBg;
using api::user_interface::tree::kFlagSelected;
using api::user_interface::tree::kInvalidNode;
using offline_maps::MapTileViewer;
using offline_maps::TileCoord;

constexpr std::uint8_t kTabMap = 0U, kTabPins = 1U, kTabGps = 2U, kTabCount = 3U;
constexpr std::size_t kVisiblePinRows = 4U;
constexpr std::int32_t kPanStepPx = 24;
constexpr std::int32_t kSeedLatE7 = 557558000, kSeedLonE7 = 376173000;
constexpr std::uint8_t kSeedZoom = 12U;

struct MapsViewState
{
    MapTileViewer viewer{};
    std::uint8_t tab{kTabMap};
    std::uint32_t nextWpTag{4U};
};

struct InfoPair
{
    std::string_view key;
    std::string_view val;
};

[[nodiscard]] std::string_view ScaleLabelForZoom(std::uint8_t z) noexcept
{
    static constexpr std::array<std::string_view, 8U> kScales{"20 km", "10 km", "5 km",  "2 km",
                                                              "1 km",  "500 m", "300 m", "200 m"};
    const std::size_t idx = (z <= 9U) ? 0U : std::min<std::size_t>(z - 9U, kScales.size() - 1U);
    return kScales[idx];
}

void WriteCoordPart(foundation::BufferWriter& w, std::int32_t valE7, char posHem,
                    char negHem) noexcept
{
    const bool neg = (valE7 < 0);
    const std::int64_t absVal = neg ? -static_cast<std::int64_t>(valE7) : valE7;
    const auto deg = static_cast<std::uint64_t>(absVal / 10000000LL);
    const auto frac = static_cast<std::uint64_t>((absVal / 1000LL) % 10000LL);
    w.write_u64(deg).write(".");
    if (frac < 1000ULL)
    {
        w.write("0");
    }
    if (frac < 100ULL)
    {
        w.write("0");
    }
    if (frac < 10ULL)
    {
        w.write("0");
    }
    const char hemChar = neg ? negHem : posHem;
    w.write_u64(frac).write(" ").write(
        hemChar == 'N' ? "N" : (hemChar == 'S' ? "S" : (hemChar == 'E' ? "E" : "W")));
}

void ProjectOffset(const MapTileViewer& viewer, std::int32_t latE7, std::int32_t lonE7,
                   std::int16_t& outDx, std::int16_t& outDy) noexcept
{
    const std::uint8_t z = viewer.GetZoom();
    const TileCoord c = viewer.GetCenterTile();
    const TileCoord t = MapTileViewer::LonLatToTile(latE7, lonE7, z);
    const std::int64_t ww = static_cast<std::int64_t>(MapTileViewer::kTileSizePx) << z;
    std::int64_t dx = (static_cast<std::int64_t>(t.x) - c.x) * MapTileViewer::kTileSizePx +
                      (static_cast<std::int64_t>(t.pixelX) - c.pixelX);
    if (dx > ww / 2LL)
        dx -= ww;
    else if (dx < -ww / 2LL)
        dx += ww;
    const std::int64_t dy = (static_cast<std::int64_t>(t.y) - c.y) * MapTileViewer::kTileSizePx +
                            (static_cast<std::int64_t>(t.pixelY) - c.pixelY);
    outDx = static_cast<std::int16_t>(std::clamp<std::int64_t>(dx, -32000LL, 32000LL));
    outDy = static_cast<std::int16_t>(std::clamp<std::int64_t>(dy, -32000LL, 32000LL));
}

void AddWaypointAtCenter(MapsViewState& st) noexcept
{
    std::array<char, 24U> buf{};
    foundation::BufferWriter nw{buf};
    nw.write("WP-").write_u64(st.nextWpTag);
    if (st.viewer
            .SaveWaypoint(nw.view(), st.viewer.GetCenterLatE7(), st.viewer.GetCenterLonE7(),
                          st.viewer.GetZoom())
            .has_value())
    {
        ++st.nextWpTag;
    }
}

void PushOverlayPin(ViewScratch& sc, const MapTileViewer& viewer, std::int32_t lat,
                    std::int32_t lon, std::uint8_t kind, std::string_view label) noexcept
{
    if (sc.mapOverlay.pinCount >= sc.mapOverlay.pins.size())
        return;
    std::int16_t dx = 0, dy = 0;
    ProjectOffset(viewer, lat, lon, dx, dy);
    const std::size_t slot = sc.mapOverlay.pinCount++;
    (void)sc.labels[slot].assign(label);
    sc.mapOverlay.pins[slot] = {dx, dy, kind, sc.labels[slot].view()};
}

void BuildMapTabNodes(const MapsViewState& st, UiBuilder& b, NodeId body) noexcept
{
    AddTabStrip(b, body, {"Map", "Pins", "GPS"}, kTabMap);
    const NodeId vp = b.AddNode(body, UiNodeKind::MapViewport, 0, UiSizeMode::Fill);
    if (vp == kInvalidNode)
        return;
    auto& sc = SharedScratch();
    sc.mapOverlay = {};
    const auto& fix = st.viewer.GetGpsFix();
    sc.mapOverlay.gpsLocked = fix.valid;
    sc.mapOverlay.sats = fix.valid ? 7U : 0U;
    if (fix.valid)
        PushOverlayPin(sc, st.viewer, fix.latE7, fix.lonE7, 2U, "GPS");
    for (std::size_t i = 0U; i < st.viewer.GetMeshPinCount(); ++i)
    {
        if (const auto p = st.viewer.GetMeshPinAt(i); p.has_value())
            PushOverlayPin(sc, st.viewer, p.value().latE7, p.value().lonE7, 0U,
                           p.value().label.view());
    }
    for (std::size_t i = 0U; i < st.viewer.GetWaypointCount(); ++i)
    {
        if (const auto w = st.viewer.GetWaypointAt(i); w.has_value())
            PushOverlayPin(sc, st.viewer, w.value().latE7, w.value().lonE7, 1U,
                           w.value().name.view());
    }
    const TileCoord c = st.viewer.GetCenterTile();
    std::array<char, 40U> coordBuf{};
    foundation::BufferWriter cw{coordBuf};
    WriteCoordPart(cw, st.viewer.GetCenterLatE7(), 'N', 'S');
    cw.write("  ");
    WriteCoordPart(cw, st.viewer.GetCenterLonE7(), 'E', 'W');
    auto& vn = b.Tree().Node(vp);
    vn.i0 = -static_cast<std::int32_t>(
        (static_cast<std::int64_t>(c.x) * MapTileViewer::kTileSizePx + c.pixelX) % 1024LL);
    vn.i1 = -static_cast<std::int32_t>(
        (static_cast<std::int64_t>(c.y) * MapTileViewer::kTileSizePx + c.pixelY) % 1024LL);
    vn.i2 = static_cast<std::int32_t>(st.viewer.GetZoom());
    vn.userData = &sc.mapOverlay;
    b.SetTexts(vp, "Offline Maps", cw.view(), ScaleLabelForZoom(st.viewer.GetZoom()));
}

void BuildPinsTabNodes(const DesktopShell& shell, const MapsViewState& st, UiBuilder& b,
                       NodeId body) noexcept
{
    AddTabStrip(b, body, {"Map", "Pins", "GPS"}, kTabPins);
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    const std::size_t wpCount = st.viewer.GetWaypointCount();
    const std::size_t total = wpCount + st.viewer.GetMeshPinCount();
    const std::size_t cur = (total > 0U) ? std::min(shell.ActiveCursor(), total - 1U) : 0U;
    const std::size_t first = (cur >= kVisiblePinRows) ? (cur - kVisiblePinRows + 1U) : 0U;
    for (std::size_t r = 0U; r < kVisiblePinRows && (first + r) < total; ++r)
    {
        const std::size_t idx = first + r;
        const NodeId row = b.AddNode(paper, UiNodeKind::ListRow, 36, UiSizeMode::Fixed);
        if (row == kInvalidNode)
            continue;
        auto& rn = b.Tree().Node(row);
        rn.iconSize = E72IconSize::S32;
        rn.font = E72FontFace::Row17;
        rn.i0 = 1;
        rn.i1 = 1;
        rn.flags |= (idx == cur) ? kFlagSelected : kFlagDarkBg;
        std::array<char, 24U> badgeBuf{};
        foundation::BufferWriter bw{badgeBuf};
        if (idx < wpCount)
        {
            rn.icon = E72IconId::Maps;
            if (const auto wp = st.viewer.GetWaypointAt(idx); wp.has_value())
            {
                bw.write("WP z").write_u64(wp.value().zoom);
                b.SetTexts(row, wp.value().name.view(), bw.view());
            }
        }
        else if (const auto p = st.viewer.GetMeshPinAt(idx - wpCount); p.has_value())
        {
            rn.icon = E72IconId::Mesh;
            bw.write_i64(p.value().rssiDbm).write(" dBm");
            b.SetTexts(row, p.value().label.view(), bw.view());
        }
    }
    AddActionStrip(b, body, {"Enter:Go", "d:Del", "w:Add", "Tab:GPS"});
}

void BuildGpsTabNodes(const DesktopShell& shell, const MapsViewState& st, UiBuilder& b,
                      NodeId body) noexcept
{
    AddTabStrip(b, body, {"Map", "Pins", "GPS"}, kTabGps);
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    std::array<char, 24U> latBuf{}, lonBuf{}, zoomBuf{}, meshBuf{}, wpBuf{};
    foundation::BufferWriter lw{latBuf}, nw{lonBuf}, zw{zoomBuf}, mw{meshBuf}, ww{wpBuf};
    WriteCoordPart(lw, st.viewer.GetCenterLatE7(), 'N', 'S');
    WriteCoordPart(nw, st.viewer.GetCenterLonE7(), 'E', 'W');
    zw.write("z").write_u64(st.viewer.GetZoom()).write(" ");
    zw.write(ScaleLabelForZoom(st.viewer.GetZoom()));
    mw.write_u64(st.viewer.GetMeshPinCount());
    ww.write_u64(st.viewer.GetWaypointCount());
    const std::string_view fixText = st.viewer.GetGpsFix().valid ? "3D / 7 sat" : "No Fix";
    const std::array<InfoPair, 8U> rows{{
        {"Lat", lw.view()},
        {"Lon", nw.view()},
        {"Zoom", zw.view()},
        {"GPS Fix", fixText},
        {"Mesh Pins", mw.view()},
        {"Waypoints", ww.view()},
        {"Datum", "WGS-84"},
        {"Tile Cache", "Offline SD"},
    }};
    const std::size_t cur = shell.ActiveCursor() % rows.size();
    for (std::size_t i = 0U; i < rows.size(); ++i)
    {
        const NodeId id = b.AddNode(paper, UiNodeKind::InfoRow, 21, UiSizeMode::Fixed);
        if (id == kInvalidNode)
            continue;
        b.Tree().Node(id).flags |= (i == cur) ? kFlagSelected : kFlagDarkBg;
        b.SetTexts(id, rows[i].key, rows[i].val);
    }
}

void HandleMapTabInput(MapsViewState& st, const ShellInputEvent& ev) noexcept
{
    if (ev.key == ShellKey::Left || ev.key == ShellKey::Right)
        st.viewer.PanPixels(ev.key == ShellKey::Left ? -kPanStepPx : kPanStepPx, 0);
    else if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
        st.viewer.PanPixels(0, ev.key == ShellKey::Up ? -kPanStepPx : kPanStepPx);
    else if (ev.key == ShellKey::Enter ||
             (ev.key == ShellKey::Char && (ev.ascii == '+' || ev.ascii == '=')))
        (void)st.viewer.ZoomIn();
    else if (ev.key == ShellKey::Char && (ev.ascii == '-' || ev.ascii == '_'))
        (void)st.viewer.ZoomOut();
    else if (ev.key == ShellKey::Char && (ev.ascii == 'w' || ev.ascii == 'W'))
        AddWaypointAtCenter(st);
    else if (ev.key == ShellKey::Char && (ev.ascii == 'g' || ev.ascii == 'G'))
        (void)st.viewer.CenterOnGps();
}

void HandlePinsTabInput(DesktopShell& shell, MapsViewState& st, const ShellInputEvent& ev) noexcept
{
    const std::size_t wpCount = st.viewer.GetWaypointCount();
    const std::size_t total = wpCount + st.viewer.GetMeshPinCount();
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        StepCursor(shell, ev.key, total);
        return;
    }
    if (ev.key == ShellKey::Enter && total > 0U)
    {
        const std::size_t cur = std::min(shell.ActiveCursor(), total - 1U);
        if (cur < wpCount)
        {
            if (const auto wp = st.viewer.GetWaypointAt(cur); wp.has_value())
                (void)st.viewer.CenterOnWaypoint(wp.value().id);
        }
        else if (const auto p = st.viewer.GetMeshPinAt(cur - wpCount); p.has_value())
        {
            st.viewer.SetCenter(p.value().latE7, p.value().lonE7);
        }
        st.tab = kTabMap;
        shell.SetActiveCursor(0U);
    }
    else if (ev.key == ShellKey::Char && (ev.ascii == 'd' || ev.ascii == 'D') && wpCount > 0U)
    {
        const std::size_t cur = std::min(shell.ActiveCursor(), total - 1U);
        if (cur < wpCount)
        {
            if (const auto wp = st.viewer.GetWaypointAt(cur); wp.has_value())
                (void)st.viewer.DeleteWaypoint(wp.value().id);
            const std::size_t next = st.viewer.GetWaypointCount() + st.viewer.GetMeshPinCount();
            shell.SetActiveCursor((next > 0U) ? std::min(cur, next - 1U) : 0U);
        }
    }
    else if (ev.key == ShellKey::Char && (ev.ascii == 'w' || ev.ascii == 'W'))
    {
        AddWaypointAtCenter(st);
    }
}

} // namespace

void InitMapsView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    auto* st = shell.EmplaceActiveState<MapsViewState>();
    const std::uint64_t sec = nowMs / 1000ULL;
    st->viewer.SetCenter(kSeedLatE7, kSeedLonE7);
    st->viewer.SetZoom(kSeedZoom);
    st->viewer.UpdateGpsFix({kSeedLatE7, kSeedLonE7, 156, 8U, sec, true});
    (void)st->viewer.UpsertMeshPin(101U, "Alpha", 557640000, 375960000, -78, sec);
    (void)st->viewer.UpsertMeshPin(102U, "Relay-2", 557600000, 376360000, -86, sec);
    (void)st->viewer.UpsertMeshPin(103U, "Camp", 557480000, 375920000, -94, sec);
    (void)st->viewer.SaveWaypoint("Base", kSeedLatE7, kSeedLonE7, kSeedZoom);
    (void)st->viewer.SaveWaypoint("Tower", 557460000, 376330000, 13U);
    (void)st->viewer.SaveWaypoint("Trail", 557670000, 376250000, kSeedZoom);
    shell.SetActiveCursor(0U);
}

void HandleMapsInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t) noexcept
{
    auto* st = shell.ActiveStateAs<MapsViewState>();
    if (st == nullptr)
        return;
    if (ev.key == ShellKey::Tab)
    {
        st->tab = static_cast<std::uint8_t>((st->tab + 1U) % kTabCount);
        shell.SetActiveCursor(0U);
    }
    else if (st->tab == kTabMap)
        HandleMapTabInput(*st, ev);
    else if (st->tab == kTabPins)
        HandlePinsTabInput(shell, *st, ev);
    else if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
        StepCursor(shell, ev.key, 8U);
    else if (ev.key == ShellKey::Char && (ev.ascii == 'g' || ev.ascii == 'G'))
        (void)st->viewer.CenterOnGps();
}

void BuildMapsNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = shell.ActiveStateAs<MapsViewState>();
    if (st == nullptr)
        return;
    if (st->tab == kTabMap)
        BuildMapTabNodes(*st, b, body);
    else if (st->tab == kTabPins)
        BuildPinsTabNodes(shell, *st, b, body);
    else
        BuildGpsTabNodes(shell, *st, b, body);
}

} // namespace gbx::apps::desktop_shell::views
