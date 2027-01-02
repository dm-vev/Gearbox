/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestAppsPocketWave2A.cpp
 *
 * Unit tests for Wave 2A Pocket PIM, BookReader, and OfflineMaps models.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include "TestAssert.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string_view>

#include "gbx/Applications/BookReader/BookReaderEngine.hpp"
#include "gbx/Applications/OfflineMaps/MapTileViewer.hpp"
#include "gbx/Applications/PocketPim/PimNotebookModel.hpp"
#include "gbx/Applications/Terminal/Vt100TerminalCore.hpp"
#include "gbx/Foundation/Status.hpp"

namespace
{

void TestOfflineMapsProjection()
{
    using gbx::apps::offline_maps::GpsFix;
    using gbx::apps::offline_maps::MapTileViewer;

    // Equator / prime meridian sits right on center tile boundary at zoom 2.
    const auto eq = MapTileViewer::LonLatToTile(0, 0, 2U);
    assert(eq.zoom == 2U);
    assert(eq.x == 2U && eq.y == 2U);
    assert(eq.pixelX == 0U && eq.pixelY == 0U);

    // Northern latitudes produce strictly smaller Y tile/pixel than equator.
    const auto north = MapTileViewer::LonLatToTile(557558000, 376173000, 10U);
    const auto south = MapTileViewer::LonLatToTile(-338688000, 1512093000, 10U);
    assert(north.y < south.y);
    assert(north.x < south.x);

    // Polar clamp + longitude wrap.
    assert(MapTileViewer::ClampLatitudeE7(900000000) == MapTileViewer::kMaxLatE7);
    assert(MapTileViewer::ClampLatitudeE7(-900000000) == -MapTileViewer::kMaxLatE7);
    assert(MapTileViewer::WrapLongitudeE7(1810000000) == -1790000000);
    assert(MapTileViewer::WrapLongitudeE7(-1810000000) == 1790000000);

    MapTileViewer map{};
    map.SetZoom(25U);
    assert(map.GetZoom() == MapTileViewer::kMaxZoom);
    assert(!map.ZoomIn());
    assert(map.ZoomOut());
    map.SetZoom(10U);
    map.SetCenter(557558000, 376173000);
    const auto beforePanLon = map.GetCenterLonE7();
    map.PanPixels(64, -32);
    assert(map.GetCenterLonE7() > beforePanLon);
    assert(map.GetCenterLatE7() > 557558000);
    const auto bounds = map.GetViewportBounds();
    assert(bounds.minTileX <= bounds.maxTileX && bounds.minTileY <= bounds.maxTileY);

    // GPS fix tracking.
    assert(!map.CenterOnGps().is_ok());
    map.UpdateGpsFix(GpsFix{557558000, 376173000, 156, 8U, 1000U, true});
    assert(map.CenterOnGps().is_ok());
    assert(map.GetCenterLatE7() == 557558000);
    map.ClearGpsFix();
    assert(!map.CenterOnGps().is_ok());
}

void TestOfflineMapsPinsWaypoints()
{
    using gbx::apps::offline_maps::GpsFix;
    using gbx::apps::offline_maps::MapTileViewer;
    using gbx::foundation::StatusCode;

    MapTileViewer map{};
    map.UpdateGpsFix(GpsFix{557558000, 376173000, 156, 5U, 1050U, true});

    // Mesh node pins overlay + upsert + staleness expiry.
    assert(map.UpsertMeshPin(0x11U, "Alpha", 557600000, 376200000, -78, 100U).is_ok());
    assert(map.UpsertMeshPin(0x22U, "Bravo", 557500000, 376100000, -95, 500U).is_ok());
    assert(map.UpsertMeshPin(0x11U, "Alpha2", 557610000, 376210000, -72, 120U).is_ok());
    assert(map.GetMeshPinCount() == 2U);
    assert(map.ExpireStalePins(600U, 200U) == 1U);
    assert(map.GetMeshPinCount() == 1U);
    const auto keptPin = map.GetMeshPinAt(0U);
    assert(keptPin.has_value() && keptPin->nodeId == 0x22U);

    // Waypoint CRUD.
    const auto wp1 = map.SaveWaypoint("BaseCamp", 557558000, 376173000, 14U);
    const auto wp2 = map.SaveWaypoint("Ridge", 557800000, 376400000, 11U);
    assert(wp1.has_value() && wp2.has_value());
    assert(map.GetWaypointCount() == 2U);
    assert(map.CenterOnWaypoint(*wp2).is_ok());
    assert(map.GetZoom() == 11U);
    assert(map.DeleteWaypoint(*wp1).is_ok());
    assert(map.GetWaypointCount() == 1U);
    assert(!map.SaveWaypoint("", 0, 0, 5U).has_value());

    // Checkpoint save/restore + corruption rejection.
    std::array<std::uint8_t, 512U> env{};
    std::array<std::uint8_t, 8U> tiny{};
    assert(map.SaveCheckpoint(tiny).error().code() == StatusCode::BufferTooSmall);
    const auto saved = map.SaveCheckpoint(env);
    assert(saved.has_value());

    MapTileViewer restored{};
    assert(restored.RestoreCheckpoint(std::span{env.data(), *saved}).is_ok());
    assert(restored.GetZoom() == 11U);
    assert(restored.GetMeshPinCount() == 1U);
    assert(restored.GetWaypointCount() == 1U);
    assert(restored.GetWaypointAt(0U)->id == *wp2);
    assert(restored.GetGpsFix().valid && restored.GetGpsFix().altitudeMeters == 156);

    // Flip payload byte -> checksum mismatch leaves live state untouched.
    env[*saved - 1U] ^= 0xFFU;
    restored.SetZoom(6U);
    assert(restored.RestoreCheckpoint(std::span{env.data(), *saved}).code() ==
           StatusCode::ChecksumMismatch);
    assert(restored.GetZoom() == 6U);
}

void TestTerminal()
{
    using gbx::apps::terminal::AnsiColor;
    using gbx::apps::terminal::TerminalCell;
    using gbx::apps::terminal::TerminalTab;
    using gbx::apps::terminal::Vt100TerminalCore;
    using gbx::foundation::StatusCode;

    static_assert(sizeof(TerminalCell) == 4U);

    // SSH target parsing.
    const auto t1 = Vt100TerminalCore::ParseSshTarget("ssh://alice@host.local:2222/");
    assert(t1.has_value() && t1->user == "alice" && t1->host == "host.local" && t1->port == 2222U);
    const auto t2 = Vt100TerminalCore::ParseSshTarget("10.0.0.5");
    assert(t2.has_value() && t2->user == "gbx" && t2->host == "10.0.0.5" && t2->port == 22U);
    const auto t3 = Vt100TerminalCore::ParseSshTarget("root@[::1]:2200");
    assert(t3.has_value() && t3->user == "root" && t3->host == "[::1]" && t3->port == 2200U);
    assert(!Vt100TerminalCore::ParseSshTarget("").has_value());
    assert(!Vt100TerminalCore::ParseSshTarget("user@host:99999").has_value());
    assert(!Vt100TerminalCore::ParseSshTarget("user@host:0").has_value());
    assert(!Vt100TerminalCore::ParseSshTarget("user@[::1").has_value());

    Vt100TerminalCore term{};
    term.SetActiveTab(TerminalTab::SshSession);
    term.WriteUtf8("\x1b[1;32mПривет\x1b[0m\nLine2XYZ\x1b[H\x1b[KOver");
    assert(term.GetActiveTab() == TerminalTab::SshSession);
    assert(term.ReadLineUtf8(1U) == "Привет");
    assert(term.ReadLineUtf8(0U) == "Over");
    const auto c0 = term.GetCell(1U, 0U);
    assert(c0.has_value() && c0->IsBold() && c0->GetColor() == AnsiColor::Green);
    const auto cReset = term.GetCell(0U, 0U);
    assert(cReset.has_value() && !cReset->IsBold() && cReset->GetColor() == AnsiColor::DefaultText);

    // Clear screen sequence.
    term.WriteUtf8("\x1b[2J");
    assert(term.GetTotalLines() == 1U);
    assert(term.ReadLineUtf8(0U).empty());

    // Line wrap + scrollback clamping.
    for (int i = 0; i < 40; ++i)
    {
        term.WriteUtf8("row\n");
    }
    term.ScrollBy(1000);
    assert(term.GetScrollOffset() == Vt100TerminalCore::kRows - 1U);
    term.ScrollBy(-1000);
    assert(term.GetScrollOffset() == 0U);
    term.ScrollBy(5);

    term.SetActiveTab(TerminalTab::UartMonitor);
    term.WriteUtf8("OK\x1b[31m!");
    term.ScrollBy(3);

    std::array<std::uint8_t, 8192U> env{};
    const auto saved = term.SaveCheckpoint(env);
    assert(saved.has_value());

    Vt100TerminalCore restored{};
    assert(restored.RestoreCheckpoint(std::span{env.data(), *saved}).is_ok());
    assert(restored.GetActiveTab() == TerminalTab::UartMonitor);
    assert(restored.GetScrollOffset() == 8U);
    assert(restored.ReadLineUtf8(0U) == "OK!");
    assert(restored.GetCell(0U, 2U)->GetColor() == AnsiColor::Red);

    env[0U] ^= 0x55U;
    assert(restored.RestoreCheckpoint(std::span{env.data(), *saved}).code() ==
           StatusCode::InvalidPackageMagic);
}

void TestPocketPim()
{
    using gbx::apps::pocket_pim::PimNotebookModel;
    using gbx::apps::pocket_pim::SearchHit;
    using gbx::apps::pocket_pim::SearchItemKind;
    using gbx::foundation::StatusCode;

    PimNotebookModel pim{};
    const auto c1 = pim.AddContact("Alice Radio", "@alice", "+15550101");
    const auto n1 = pim.AddNote("Mesh Plan", "Bring extra antenna for ridge test", 20261224U);
    assert(c1.has_value() && n1.has_value());
    assert(pim.UpdateNote(*n1, "Mesh Field Plan", "Check SX1262 battery & antenna", 20261225U)
               .is_ok());

    const auto tLow = pim.AddTask("Clean desk", 3U, 20261230U);
    const auto tDone = pim.AddTask("Flash firmware", 1U, 20261224U);
    const auto tHigh = pim.AddTask("Pack radio", 1U, 20261225U);
    assert(tLow.has_value() && tDone.has_value() && tHigh.has_value());
    assert(pim.SetTaskCompleted(*tDone, true).is_ok());
    pim.SortTasksByPriority();
    assert(pim.GetTaskAt(0U)->id == *tHigh);
    assert(pim.GetTaskAt(1U)->id == *tLow);
    assert(pim.GetTaskAt(2U)->id == *tDone);

    const auto e1 = pim.AddEvent(20261225U, 540U, 60U, "Radio Net Check");
    const auto e2 = pim.AddEvent(20261226U, 600U, 30U, "Sync Review");
    assert(e1.has_value() && e2.has_value());
    std::array<std::size_t, 8U> dayIdx{};
    assert(pim.QueryEventsForDay(20261225U, dayIdx) == 1U);
    assert(pim.GetEventAt(dayIdx[0U])->id == *e1);

    // Case-insensitive search across contacts, notes, tasks, and events via AsciiText.
    std::array<SearchHit, 16U> hits{};
    const std::size_t hitCount = pim.SearchAll("RADIO", hits);
    assert(hitCount == 3U);
    assert(hits[0U].kind == SearchItemKind::Contact && hits[0U].id == *c1);
    assert(hits[1U].kind == SearchItemKind::Task && hits[1U].id == *tHigh);
    assert(hits[2U].kind == SearchItemKind::Event && hits[2U].id == *e1);

    std::array<std::uint8_t, 2048U> env{};
    const auto saved = pim.SaveCheckpoint(env);
    assert(saved.has_value());

    PimNotebookModel restored{};
    assert(restored.RestoreCheckpoint(std::span{env.data(), *saved}).is_ok());
    assert(restored.GetContactCount() == 1U);
    assert(restored.GetNoteAt(0U)->id == *n1);
    assert(restored.GetNoteAt(0U)->title == "Mesh Field Plan");
    assert(restored.GetTaskAt(0U)->id == *tHigh);
    assert(restored.GetTaskAt(2U)->completed);
    assert(restored.GetEventAt(0U)->id == *e1);

    // Schema mismatch rejected cleanly.
    env[4U] ^= 0x02U;
    assert(restored.RestoreCheckpoint(std::span{env.data(), *saved}).code() ==
           StatusCode::CheckpointVersionMismatch);

    assert(restored.DeleteContact(*c1).is_ok());
    assert(restored.DeleteNote(*n1).is_ok());
    assert(restored.DeleteTask(*tLow).is_ok());
    assert(restored.DeleteEvent(*e2).is_ok());
    assert(restored.GetContactCount() == 0U && restored.GetNoteCount() == 0U);
}

void TestBookReader()
{
    using gbx::apps::book_reader::BookReaderEngine;
    using gbx::foundation::StatusCode;

    constexpr std::string_view kDoc =
        "# Глава 1\n"
        "Привет мир длинная строка с русскими словами для переноса.\n"
        "Строка два.\n"
        "Строка три.\n"
        "# Chapter 2\n"
        "Second chapter content that wraps neatly across multiple narrow lines.\n"
        "Final line of book.\n";

    BookReaderEngine reader{};
    assert(reader.LoadDocument("Field Guide", kDoc, 20U, 3U).is_ok());
    assert(reader.GetPageCount() >= 3U);
    assert(reader.GetChapterCount() == 2U);
    assert(reader.GetChapterAt(0U)->title == "Глава 1");
    assert(reader.GetChapterAt(1U)->title == "Chapter 2");

    // Verify concatenated pages match original document byte-for-byte (no split UTF-8).
    std::array<char, 512U> joined{};
    std::size_t off = 0U;
    for (std::size_t p = 0U; p < reader.GetPageCount(); ++p)
    {
        const auto txt = reader.GetPageText(p);
        assert(off + txt.size() <= joined.size());
        for (const char ch : txt)
        {
            joined[off++] = ch;
        }
    }
    assert((std::string_view{joined.data(), off} == kDoc));

    // Chapter navigation & progress.
    assert(reader.GoToChapter(1U).is_ok());
    assert(reader.GetCurrentPageIndex() == reader.GetChapterAt(1U)->pageIndex);
    assert(reader.GetProgressPercent() > 0U && reader.GetProgressPercent() <= 100U);
    assert(reader.PrevPage());
    assert(reader.NextPage());

    // Bookmarks CRUD.
    const auto bm1 = reader.AddBookmark(0U, "Start");
    const auto bm2 = reader.AddBookmark(reader.GetCurrentPageIndex(), "Ch2");
    assert(bm1.has_value() && bm2.has_value());
    assert(reader.GetBookmarkCount() == 2U);
    assert(reader.RemoveBookmark(*bm1).is_ok());
    assert(reader.GetBookmarkCount() == 1U);

    // Checkpoint round-trip + wrong-document CRC rejection.
    std::array<std::uint8_t, 512U> env{};
    const auto saved = reader.SaveCheckpoint(env);
    assert(saved.has_value());

    BookReaderEngine sameBook{};
    assert(sameBook.LoadDocument("Field Guide", kDoc, 42U, 12U).is_ok());
    assert(sameBook.RestoreCheckpoint(std::span{env.data(), *saved}).is_ok());
    assert(sameBook.GetCurrentPageIndex() == reader.GetCurrentPageIndex());
    assert(sameBook.GetPageCount() == reader.GetPageCount());
    assert(sameBook.GetBookmarkCount() == 1U);
    assert(sameBook.GetBookmarkAt(0U)->id == *bm2);

    BookReaderEngine otherBook{};
    assert(otherBook.LoadDocument("Other", "Different text", 42U, 12U).is_ok());
    assert(otherBook.RestoreCheckpoint(std::span{env.data(), *saved}).code() ==
           StatusCode::ChecksumMismatch);

    // Truncated envelope rejected.
    assert(sameBook.RestoreCheckpoint(std::span{env.data(), 10U}).code() ==
           StatusCode::CheckpointCorrupt);
}

} // namespace

int main()
{
    TestOfflineMapsProjection();
    TestOfflineMapsPinsWaypoints();
    TestTerminal();
    TestPocketPim();
    TestBookReader();
    std::puts("TestAppsPocketWave2A: PASS");
    return 0;
}
