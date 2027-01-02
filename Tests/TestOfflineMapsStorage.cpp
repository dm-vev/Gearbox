// Gearbox6 OS | Host ASan/UBSan | Offline map SD storage and real shell actions.
#include "../Applications/DesktopShell/src/DesktopShellMapsState.hpp"
#include "gbx/Applications/OfflineMaps/MapLiveOverlay.hpp"
#include <array>
#include <cassert>
#include <cstring>

namespace
{
using namespace gbx::apps::offline_maps;
using namespace gbx::apps::desktop_shell;
using namespace gbx::foundation;
namespace maps = views::maps_detail;

struct Storage final : IMapStorage
{
    std::array<std::uint8_t, 4096> pins{};
    std::size_t used{}, writes{}, tileCalls{};
    bool fail{}, empty{}, noTiles{}, large{};
    static constexpr std::string_view kTrack = R"(<?xml version="1.0"?><gpx><trk><trkseg>
    <trkpt lat="55.7123456" lon="-0.1234567"><ele>5</ele></trkpt>
    <trkpt lon='-0.12' lat='55.718'/><trkpt lat="55.719" lon="-0.11"/>
    </trkseg></trk></gpx>)";
    std::string_view trackData{kTrack};
    Expected<bool> Next(std::string_view dir, std::uint64_t& cookie, MapFile& out) noexcept override
    {
        if (empty)
            return false;
        auto file = [&](std::string_view name, bool directory = false, std::uint64_t n = 0)
        {
            ++cookie;
            (void)out.name.assign(name);
            out.directory = directory;
            out.size = n;
            return true;
        };
        if (dir == "/sd/maps/gpx")
        {
            switch (cookie)
            {
            case 0:
                return file("wrong.gpx", true);
            case 1:
                return file("note.txt");
            case 2:
                return file("bad.gpx");
            case 3:
                return file("Path.GPX");
            default:
                return false;
            }
        }
        ++tileCalls;
        if (noTiles)
            return unexpected(Status{StatusCode::MediaRemoved});
        if (dir == "/sd/maps/osm")
        {
            switch (cookie)
            {
            case 0:
                return file(".", true);
            case 1:
                return file("..", true);
            case 2:
                return file("14", true, 777);
            case 3:
                return file("readme.txt", false, 555);
            case 4:
                return file("1_1.GBT", false, large ? 0x100000000ULL : 512ULL);
            default:
                return false;
            }
        }
        assert(dir == "/sd/maps/osm/14");
        if (!cookie)
            return file("12_24.gbt", false, 1024);
        return false;
    }
    Expected<std::size_t> ReadAt(std::string_view path, std::uint64_t offset,
                                 std::span<std::uint8_t> out) noexcept override
    {
        std::string_view data;
        if (path == "/sd/maps/pins.json")
        {
            if (!used)
                return unexpected(Status{StatusCode::NotFound});
            data = {reinterpret_cast<const char*>(pins.data()), used};
        }
        else if (path == "/sd/maps/gpx/bad.gpx")
            data = R"(<gpx><trkpt lat="99" lon="40"/></gpx>)";
        else
        {
            assert(path == "/sd/maps/gpx/Path.GPX");
            data = trackData;
        }
        if (offset >= data.size())
            return 0U;
        const auto n = std::min({out.size(), data.size() - offset, std::size_t{7}});
        std::memcpy(out.data(), data.data() + offset, n);
        return n;
    }
    Status WriteFile(std::string_view path, std::span<const std::uint8_t> bytes) noexcept override
    {
        assert(path == "/sd/maps/pins.json" && bytes.size() <= pins.size());
        if (fail)
            return StatusCode::NoSpaceLeft;
        ++writes;
        used = bytes.size();
        std::copy_n(bytes.data(), used, pins.data());
        return Status::ok();
    }
};

void TestPins()
{
    Storage sd{};
    MapTileViewer map{}, fresh{};
    MapPinStorage codec{};
    assert(codec.Load(sd, map).is_ok() && !map.GetWaypointCount());
    for (unsigned i = 0; i < 24; ++i)
        assert(map.SaveWaypoint("ABC \"Trail\" \\ 北", 1000000, -123456, 15));
    assert(!map.SaveWaypoint("Limit", 0, 0, 0));
    assert(map.UpdateWaypoint(12, "Camp", 12, 34, 4).is_ok());
    assert(map.DeleteWaypoint(23).is_ok());
    assert(codec.Save(sd, map).is_ok() && codec.Load(sd, fresh).is_ok());
    assert(fresh.GetWaypointCount() == 23 && fresh.WaypointAt(0).name == "ABC \"Trail\" \\ 北");
    assert(fresh.WaypointAt(11).name == "Camp" && fresh.WaypointAt(11).latE7 == 12);
    assert(fresh.WaypointAt(22).id == 24 && fresh.NextWaypointId() == 25);
    sd.pins[sd.used - 1] = '!';
    assert(!codec.Load(sd, fresh).is_ok() && fresh.GetWaypointCount() == 23);
}

void TestFiles()
{
    Storage sd{};
    assert(TileCacheBytes(sd).value() == 1536);
    sd.large = true;
    assert(TileCacheBytes(sd).value() == 0x100000400ULL);
    sd.noTiles = true;
    assert(!TileCacheBytes(sd));
    GpxTrackBrowser browser{};
    GpxTrack track{};
    assert(browser.Refresh(sd).is_ok() && browser.Count() == 2);
    assert(browser.Name(1) == "Path.GPX" && browser.Load(sd, 1, track).is_ok());
    assert(track.count == 3 && track.points[0].lon == -1234567 && track.points[0].lat == 557123456);
    assert(!browser.Load(sd, 0, track).is_ok() && track.count == 3);
    assert(!browser.Load(sd, 2, track).is_ok());
    for (int i = 0; i < 1000; ++i)
        track.Add({i, i, false});
    assert(track.count <= 256 && track.total == 1003 && track.points[0].lat == 557123456);
    assert(track.points[track.count - 1].lat == 999);
    sd.empty = true;
    assert(TileCacheBytes(sd).value() == 0 && browser.Refresh(sd).is_ok() && browser.Count() == 0);
}

struct Shell
{
    DesktopShell shell{};
    DesktopShellLiveContext live{};
    MapTileViewer viewer{};
    MapLiveOverlay overlay;
    std::array<std::uint16_t, DesktopShell::kFramebufferPixels> fb{};
    explicit Shell(Storage* storage) noexcept
        : overlay(viewer, nullptr, nullptr, storage)
    {
        if (storage)
            live.maps = &overlay;
        shell.BindLiveContext(&live);
        shell.OpenApp(ActiveAppId::OfflineMaps, 0);
    }
    void Key(ShellKey k, char ch = 0) { shell.HandleInput({k, ch, true}, 20); }
    void Type(char ch) { Key(ShellKey::Char, ch); }
    auto& State() { return *shell.ActiveStateAs<maps::MapsViewState>(); }
    const auto& Render()
    {
        shell.Render(fb);
        return views::SharedScratch().mapOverlay;
    }
};

void TestActions()
{
    Storage sd{};
    {
        Shell app{&sd};
        app.Key(ShellKey::Right);
        app.Type('w');
        assert(sd.writes == 1 && app.viewer.GetWaypointCount() == 1);
        app.Key(ShellKey::Tab);
        app.Key(ShellKey::Tab);
        app.Type('e');
        app.Type('X');
        app.Key(ShellKey::Enter);
        assert(app.viewer.WaypointAt(0).name == "WP-01X");
        sd.fail = true;
        app.Type('d');
        app.Key(ShellKey::Enter);
        assert(app.viewer.GetWaypointCount() == 1 && app.State().notice == "Save failed");
    }
    sd.fail = false;
    Shell app{&sd};
    assert(app.viewer.GetWaypointCount() == 1 && app.viewer.WaypointAt(0).name == "WP-01X");
    app.Key(ShellKey::Tab);
    app.Key(ShellKey::Tab);
    app.Type('m');
    assert(app.viewer.WaypointAt(0).lonE7 == 0);
    app.Type('d');
    app.Key(ShellKey::Enter);
    Shell restored{&sd};
    assert(restored.viewer.GetWaypointCount() == 0 && sd.writes == 4);
}

void TestViews()
{
    Storage sd{};
    Shell app{&sd};
    const auto calls = sd.tileCalls;
    assert(app.Render().cacheSize == "1.5 KiB" && sd.tileCalls == calls);
    app.Type('p');
    assert(app.State().browsing);
    (void)app.Render();
    app.Key(ShellKey::Down);
    app.Key(ShellKey::Enter);
    const auto& route = app.Render();
    assert(route.mode == 1 && route.routeCount == 3 && route.routeEta == "Path.GPX");
    assert(route.route[0].x != route.route[2].x);
    app.Key(ShellKey::Tab);
    app.Key(ShellKey::Tab);
    assert(app.Render().cacheSize == "1.5 KiB");
    app.Key(ShellKey::Tab);
    assert(app.Render().routeCount == 3 && sd.tileCalls == calls);
    Shell missing{nullptr};
    const auto& map = missing.Render();
    assert(missing.State().liveMode && map.cacheSize == "Unavailable" && map.pinCount == 0);
    std::array<std::uint16_t, 8> row{};
    assert(map.readTileRow && map.readTileRow(map.tileCtx, 0, 0, 0, row.data(), 8));
    assert(row.front() == 0xF79E && row.back() == 0xF79E);
    missing.Type('w');
    assert(!missing.State().Viewer().GetWaypointCount());
}

void TestTrackSegments()
{
    namespace ui = gbx::api::user_interface::tree;
    Storage sd{};
    sd.trackData = R"(<gpx><trk>
      <trkseg><trkpt lat="0" lon="-0.01"/><trkpt lat="0" lon="-0.004"/></trkseg>
      <trkseg><trkpt lat="0" lon="0.004"/><trkpt lat="0" lon="0.01"/></trkseg>
      </trk></gpx>)";
    Shell app{&sd};
    app.Type('p');
    app.Key(ShellKey::Down);
    app.Key(ShellKey::Enter);
    const auto& overlay = app.Render();
    assert(overlay.routeCount == 4);
    ui::UiNode node{};
    node.w = 320;
    node.h = 192;
    node.userData = &overlay;
    gbx::api::graphics::Rgb565Canvas canvas{app.fb, 320, 240};
    ui::detail::PaintMapNode(ui::UiTree{}, node, canvas);
    // Both horizontal legs must survive, with a gap around the prime meridian.
    assert(canvas.GetPixel(80, 96).raw() == 0x05BF);
    assert(canvas.GetPixel(160, 96).raw() != 0x05BF);
    assert(canvas.GetPixel(240, 96).raw() == 0x05BF);
}
} // namespace
int main()
{
    TestPins();
    TestFiles();
    TestActions();
    TestViews();
    TestTrackSegments();
}
