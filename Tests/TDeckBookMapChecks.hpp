// T-Deck integration checks for book streaming, waypoints, GPX and tile accounting.
#pragma once

void CheckSdBooks(sys::TDeckStorageClock& clock, ui_apps::DesktopShellLiveContext& ctx) noexcept
{
    using namespace gbx::apps;
    std::array<std::uint8_t, 10000> text{};
    text.fill('a');
    text.back() = 'Z';
    // Unsupported files must not consume any of the available book slots.
    for (std::size_t i = 0; i < book_reader::BookLibrarySession::kMaxBooks; ++i)
    {
        fnd::StaticString<40> path{"/sd/books/cover"};
        Check(path.append_unsigned(i) && path.append(".jpg") &&
                  sys::detail::WriteVfsFileHelper(clock, path.view(), std::span{text}.first(1))
                      .is_ok(),
              "FAT cover art fixture");
    }
    Check(sys::detail::WriteVfsFileHelper(clock, "/sd/books/trip.txt", text).is_ok(),
          "FAT book fixture");
    auto& lib = *ctx.books;
    Check(lib.RefreshLibrary().is_ok() && lib.BookCount() == 1,
          "T-Deck catalog finds a book after 24 cover files");
    if (!lib.BookCount())
        return;
    book_reader::BookStreamSession stream{};
    book_reader::BookReaderEngine engine{};
    std::array<std::uint8_t, 640> state{};
    Check(lib.OpenBookAt(0, engine, stream, state).is_ok() && engine.GetPageCount() > 40 &&
              engine.GoToPage(engine.GetPageCount() - 1).is_ok() &&
              engine.GetPageText(engine.GetCurrentPageIndex()).find('Z') != std::string_view::npos,
          "T-Deck book seeks beyond 8 KiB");
    Check(engine.AddBookmark(engine.GetCurrentPageIndex(), "End") &&
              lib.SaveBookmarks(engine, state).is_ok() && engine.PrevPage() &&
              lib.SaveBookmarks(engine, state).is_ok() &&
              lib.OpenBookAt(0, engine, stream, state).is_ok() && engine.GetBookmarkCount() == 1 &&
              engine.GetCurrentPageIndex() + 2 == engine.GetPageCount(),
          "T-Deck checkpoint replacement and reload");
}

void CheckSdMaps(sys::TDeckStorageClock& clock, ui_apps::DesktopShellLiveContext& ctx) noexcept
{
    using namespace gbx::apps;
    auto& maps = *ctx.maps;
    auto& sd = *maps.Storage();
    offline_maps::MapPinStorage pins{};
    offline_maps::MapTileViewer fresh{};
    Check(maps.Viewer().SaveWaypoint("Camp", 23, 42, 14) && pins.Save(sd, maps.Viewer()).is_ok() &&
              pins.Load(sd, fresh).is_ok() && fresh.GetWaypointCount() == 1 &&
              fresh.WaypointAt(0).name == "Camp",
          "FAT pins.json");
    Check(maps.StartGpxRecording("test").is_ok(), "FAT GPX open");
    gbx::api::navigation::GnssFix fix{};
    fix.quality = gbx::api::navigation::FixQuality::Fix3D;
    fix.satellites_used = 8;
    fix.hdop_hundredths = 100;
    fix.coordinate.latitude_e7 = 510123456;
    fix.coordinate.longitude_e7 = -123456;
    maps.IngestGnssFix(fix, 10, false);
    fix.coordinate.latitude_e7 += 50;
    maps.IngestGnssFix(fix, 11, false);
    offline_maps::GpxTrackBrowser browser{};
    offline_maps::GpxTrack track{};
    Check(maps.StopGpxRecording().is_ok() && browser.Refresh(sd).is_ok() && browser.Count() == 1 &&
              browser.Load(sd, 0, track).is_ok() && track.total == 2 &&
              track.points[0].lon == -123456 && track.points[1].lat == 510123506,
          "T-Deck recorded decimal GPX round trip");
    const std::array<std::uint8_t, 640> tile{};
    Check(clock.Vfs().Mkdir("/sd/maps/osm", sys::VfsStorageFileAdapter::SystemCaller()).is_ok() &&
              sys::detail::WriteVfsFileHelper(clock, "/sd/maps/osm/14/1_2.gbt", tile).is_ok() &&
              offline_maps::TileCacheBytes(sd).value_or(0) == tile.size(),
          "FAT nested tile size");
}
