/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Host Verification Suite
 * File:   TestAstra1to1Scrolling.cpp
 * Astra 1:1 ASan/UBSan checks for scrolling, Back and touch across 17 apps.
 * Invariants:
 *   - Every interactive list/feed/reader/lap view responds to Up/Down/touch drag.
 *   - Dragging finger UP (negative deltaY) scrolls list/feed DOWN cleanly without
 *     emitting stray Tap or duplicate Swipe jumps.
 *   - MainMenu renders visibly on frame 0 (no blank alpha=0 startup frame).
 *   - Music Library row 0 tap opens Playing without fake TabStrip misrouting.
 */

#include <array>
#include <cstdint>
#include <cstdio>

#include "../Applications/DesktopShell/src/DesktopShellSeeds.hpp"
#include "PocketPimPort.hpp"
#include "Stage4LiveTestHarness.hpp"
#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rgb565Canvas.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Applications/BookReader/BookLibraryVfs.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Applications/OfflineMaps/MapLiveOverlay.hpp"
#include "gbx/Applications/SecurityVault/TotpVaultPersistence.hpp"
#include "gbx/Foundation/Time.hpp"

namespace
{
using gbx::api::graphics::Point;
using gbx::api::graphics::Rgb565Canvas;
using gbx::api::input::TouchEvent;
using gbx::api::input::TouchGestureKind;
using gbx::api::input::TouchPhase;
using gbx::apps::desktop_shell::ActiveAppId;
using gbx::apps::desktop_shell::DesktopShell;
using gbx::apps::desktop_shell::ShellInputEvent;
using gbx::apps::desktop_shell::ShellKey;
using gbx::apps::desktop_shell::ShellViewMode;
using gbx::foundation::MonotonicTime;

DesktopShell g_shell{};
std::array<std::uint16_t, DesktopShell::kFramebufferPixels> g_fb{};

bool Expect(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        static_cast<void>(std::fprintf(stderr, "FAIL: %s\n", msg));
        return false;
    }
    return true;
}

[[nodiscard]] std::uint32_t RenderCrc() noexcept
{
    g_fb.fill(0U);
    g_shell.Render(g_fb);
    Rgb565Canvas canvas{g_fb, DesktopShell::kDisplayWidth, DesktopShell::kDisplayHeight};
    return canvas.ComputeCrc32();
}

void Key(ShellKey k, char ch = '\0', std::uint64_t ms = 10000ULL) noexcept
{
    g_shell.HandleInput(ShellInputEvent{k, ch, true}, ms);
}

void TypeText(const char* s, std::uint64_t ms) noexcept
{
    for (std::size_t i = 0U; s[i] != '\0'; ++i)
    {
        Key(ShellKey::Char, s[i], ms + i);
    }
}

void SendTouch(TouchPhase phase, std::int16_t x, std::int16_t y, std::uint64_t ms) noexcept
{
    const TouchEvent ev =
        TouchEvent::single(0U, phase, Point{x, y}, MonotonicTime{ms * 1'000'000ULL});
    static_cast<void>(g_shell.HandleTouch(ev));
}

bool TestMenuFrame0Mail() noexcept
{
    g_shell.ReturnHome();
    const std::uint32_t homeCrc = RenderCrc();
    g_shell.OpenMainMenu(1000ULL);
    const std::uint32_t menuCrc = RenderCrc();
    if (!Expect(menuCrc != homeCrc && menuCrc != 0U, "MainMenu frame 0 is non-blank"))
    {
        return false;
    }

    g_shell.OpenApp(ActiveAppId::MailClient, 2000ULL);
    const std::uint32_t mail0 = RenderCrc();
    Key(ShellKey::Down, '\0', 2010ULL);
    const std::uint32_t mail1 = RenderCrc();
    Key(ShellKey::Enter, '\0', 2020ULL);
    const std::uint32_t reader0 = RenderCrc();
    Key(ShellKey::Down, '\0', 2030ULL);
    const std::uint32_t reader1 = RenderCrc();
    Key(ShellKey::Menu, '\0', 2040ULL);
    Key(ShellKey::Back, '\0', 2050ULL);
    if (!Expect(g_shell.ViewMode() == ShellViewMode::ActiveApp, "Mail Back closes popup first"))
    {
        return false;
    }
    Key(ShellKey::Back, '\0', 2060ULL);
    Key(ShellKey::Back, '\0', 2070ULL);
    return Expect(mail1 != mail0 && reader1 == reader0 &&
                      g_shell.ViewMode() == ShellViewMode::HomeGrid,
                  "Mail inbox scrolls, a short reader stays at the top, and Back exits");
}

bool TestTelegramMeshScrolling() noexcept
{
    g_shell.OpenApp(ActiveAppId::TelegramCommunicator, 3000ULL);
    const std::uint32_t tg0 = RenderCrc();
    SendTouch(TouchPhase::Began, 160, 170, 3010ULL);
    SendTouch(TouchPhase::Moved, 160, 140, 3030ULL);
    SendTouch(TouchPhase::Moved, 160, 100, 3050ULL);
    SendTouch(TouchPhase::Ended, 160, 96, 3070ULL);
    const std::uint32_t tgDragged = RenderCrc();
    if (!Expect(tgDragged != tg0 && g_shell.ViewMode() == ShellViewMode::ActiveApp,
                "Telegram drag UP scrolls dialogs without firing stray tap"))
    {
        return false;
    }
    Key(ShellKey::Enter, '\0', 3080ULL);
    Key(ShellKey::Menu, '\0', 3090ULL);
    Key(ShellKey::Enter, '\0', 3100ULL); // Reply option prefixes composer cleanly
    if (!Expect(RenderCrc() != tgDragged, "Telegram Reply option updates composer"))
    {
        return false;
    }

    g_shell.OpenApp(ActiveAppId::MeshCommunicator, 4000ULL);
    const std::uint32_t m0 = RenderCrc();
    Key(ShellKey::Up, '\0', 4010ULL); // Scrolls older OPS · Beacon line into view
    const std::uint32_t mUp = RenderCrc();
    Key(ShellKey::Down, '\0', 4020ULL); // Returns to newest
    const std::uint32_t mDn = RenderCrc();
    Key(ShellKey::Back, '\0', 4030ULL);
    return Expect(mUp != m0 && mDn == m0 && g_shell.ViewMode() == ShellViewMode::HomeGrid,
                  "Mesh chat scrolls feed history cleanly and exits on Back");
}

bool TestAiRssMapsMediaBooks() noexcept
{
    g_shell.OpenApp(ActiveAppId::AiAssistant, 5000ULL);
    const std::uint32_t ai0 = RenderCrc();
    TypeText("lora", 5010ULL);
    Key(ShellKey::Enter, '\0', 5020ULL);
    const std::uint32_t aiAfter = RenderCrc();
    Key(ShellKey::Up, '\0', 5030ULL);
    const std::uint32_t aiScroll = RenderCrc();
    if (!Expect(aiAfter != ai0 && aiScroll != aiAfter, "AI chat history scrolls via Up/Down"))
    {
        return false;
    }

    g_shell.OpenApp(ActiveAppId::RssReader, 5100ULL);
    Key(ShellKey::Enter, '\0', 5110ULL);
    const std::uint32_t r0 = RenderCrc();
    for (int i = 0; i < 6; ++i)
    {
        Key(ShellKey::Down, '\0', 5120ULL + static_cast<std::uint64_t>(i));
    }
    const std::uint32_t rSc = RenderCrc();
    if (!Expect(rSc != r0, "RSS reader scrolls beyond 4 lines"))
    {
        return false;
    }

    g_shell.OpenApp(ActiveAppId::OfflineMaps, 5200ULL);
    Key(ShellKey::Menu, '\0', 5210ULL);
    Key(ShellKey::Back, '\0', 5220ULL);
    if (!Expect(g_shell.ViewMode() == ShellViewMode::ActiveApp,
                "Maps Back closes popup before exiting"))
    {
        return false;
    }

    g_shell.OpenApp(ActiveAppId::MediaPlayer, 5300ULL);
    const std::uint32_t lib0 = RenderCrc();
    g_shell.HandleTouchGesture({TouchGestureKind::Tap, 120, 34, 120, 34, 0, 0}, 5310ULL);
    const std::uint32_t afterTap0 = RenderCrc();
    Key(ShellKey::Back, '\0', 5320ULL);
    if (!Expect(afterTap0 != lib0 && g_shell.CurrentApp() == ActiveAppId::MediaPlayer &&
                    g_shell.ViewMode() == ShellViewMode::ActiveApp && RenderCrc() == lib0,
                "Music Library row 0 opens Playing and Back restores the library"))
    {
        return false;
    }
    Key(ShellKey::Back, '\0', 5330ULL);
    if (!Expect(g_shell.ViewMode() == ShellViewMode::HomeGrid, "Back exits the music library"))
    {
        return false;
    }

    g_shell.OpenApp(ActiveAppId::BookReader, 5400ULL);
    Key(ShellKey::Tab, '\0', 5410ULL); // Paper page 42
    const std::uint32_t pg42 = RenderCrc();
    Key(ShellKey::Right, '\0', 5420ULL); // Page 43
    Key(ShellKey::Right, '\0', 5430ULL); // Page 44
    Key(ShellKey::Right, '\0', 5440ULL); // Page 45 (%3 == 0 alt excerpt)
    const std::uint32_t pg45 = RenderCrc();
    Key(ShellKey::Menu, '\0', 5450ULL);
    Key(ShellKey::Back, '\0', 5460ULL);
    return Expect(pg45 != pg42 && g_shell.ViewMode() == ShellViewMode::ActiveApp,
                  "BookReader page text updates and Back closes Night popup");
}

bool TestRemainingAppsScrollBack() noexcept
{
    g_shell.OpenApp(ActiveAppId::Clock, 6000ULL);
    Key(ShellKey::Tab, '\0', 6010ULL);
    Key(ShellKey::Tab, '\0', 6020ULL);
    Key(ShellKey::Tab, '\0', 6030ULL); // Stopwatch (starts clean with 0 laps)
    Key(ShellKey::Char, ' ', 6031ULL); // Start stopwatch
    Key(ShellKey::Char, 'l', 6032ULL); // Record lap 1
    Key(ShellKey::Char, 'l', 6034ULL); // Record lap 2
    Key(ShellKey::Char, 'l', 6036ULL); // Record lap 3
    const std::uint32_t sw0 = RenderCrc();
    Key(ShellKey::Down, '\0', 6040ULL);
    const std::uint32_t sw1 = RenderCrc();
    Key(ShellKey::Back, '\0', 6050ULL);
    if (!Expect(sw1 != sw0 && g_shell.ViewMode() == ShellViewMode::HomeGrid,
                "Clock Stopwatch scrolls laps and Back exits"))
    {
        return false;
    }

    g_shell.OpenApp(ActiveAppId::Shell, 6100ULL);
    TypeText("help", 6110ULL);
    Key(ShellKey::Enter, '\0', 6120ULL);
    const std::uint32_t sh0 = RenderCrc();
    Key(ShellKey::Up, '\0', 6130ULL);
    const std::uint32_t sh1 = RenderCrc();
    Key(ShellKey::Back, '\0', 6140ULL);
    if (!Expect(sh1 != sh0 && g_shell.ViewMode() == ShellViewMode::HomeGrid,
                "Shell scrolls output buffer when input is empty"))
    {
        return false;
    }

    g_shell.OpenApp(ActiveAppId::SecurityVault, 6200ULL);
    const std::uint32_t v0 = RenderCrc();
    Key(ShellKey::Down, '\0', 6210ULL);
    const std::uint32_t v1 = RenderCrc();
    Key(ShellKey::Back, '\0', 6220ULL);
    if (!Expect(v1 != v0 && g_shell.ViewMode() == ShellViewMode::HomeGrid,
                "Vault 2FA navigates and Back exits"))
    {
        return false;
    }

    g_shell.OpenApp(ActiveAppId::Emulators, 6300ULL);
    Key(ShellKey::Back, '\0', 6310ULL); // Runtime -> Hub
    if (!Expect(g_shell.ActiveSubTab() == 1U && g_shell.ViewMode() == ShellViewMode::ActiveApp,
                "Emulators Back returns to Games Hub first"))
    {
        return false;
    }
    Key(ShellKey::Back, '\0', 6320ULL);
    return Expect(g_shell.ViewMode() == ShellViewMode::HomeGrid, "Games Hub Back returns Home");
}

[[nodiscard]] bool TreeHasText(std::string_view needle) noexcept
{
    const auto& tr = DesktopShell::LastUiTree();
    for (std::size_t i = 0U; i < tr.NodeCount(); ++i)
    {
        const auto& n = tr.Node(static_cast<std::uint16_t>(i));
        if (tr.TextOf(n.text0).find(needle) != std::string_view::npos ||
            tr.TextOf(n.text1).find(needle) != std::string_view::npos ||
            tr.TextOf(n.text2).find(needle) != std::string_view::npos)
        {
            return true;
        }
    }
    return false;
}

bool TestRealAppsClockCalcUtility() noexcept
{
    using gbx::apps::desktop_shell::views::seeds::ConvertUnitFixed;
    if (!Expect(ConvertUnitFixed(5U, true, 100) == 0 && ConvertUnitFixed(5U, true, 1000) == 1000 &&
                    ConvertUnitFixed(5U, true, 10000) == 2000 &&
                    ConvertUnitFixed(5U, true, 200) == 301,
                "Unit Converter computes real 10*log10(mW) -> dBm"))
    {
        return false;
    }
    std::uint32_t persistHits = 0U;
    gbx::apps::desktop_shell::DesktopShellLiveContext live{};
    live.hostCtx = &persistHits;
    live.persistSettings =
        [](void* c, const gbx::apps::desktop_shell::LiveSettingsSnapshot&) noexcept
    { ++(*static_cast<std::uint32_t*>(c)); };
    g_shell.BindLiveContext(&live);
    g_shell.SetLiveWallClock({2026U, 12U, 27U, 0U, 7U, 0U, 0U, 180, 1798354800ULL, true});
    g_shell.OpenApp(ActiveAppId::Clock, 7000ULL);
    Key(ShellKey::Tab, '\0', 7010ULL);   // Alarms tab
    Key(ShellKey::Enter, '\0', 7020ULL); // Enable 07:00 alarm
    Key(ShellKey::Tab, '\0', 7025ULL);
    Key(ShellKey::Tab, '\0', 7026ULL);
    Key(ShellKey::Tab, '\0', 7027ULL); // Back to Clock tab
    g_shell.Tick(7030ULL);
    (void)RenderCrc();
    const bool alarmOk = Expect(TreeHasText("ALARM RINGING!"), "Clock alarm triggers on wall time");
    Key(ShellKey::Enter, '\0', 7040ULL); // Dismiss alarm
    g_shell.OpenApp(ActiveAppId::Profiles, 7100ULL);
    Key(ShellKey::Tab, '\0', 7110ULL);   // Control tab
    Key(ShellKey::Down, '\0', 7115ULL);  // Theme row
    Key(ShellKey::Enter, '\0', 7120ULL); // Cycle theme -> NotifySettingsChanged
    Key(ShellKey::Tab, '\0', 7125ULL);   // System tab
    (void)RenderCrc();
    const bool utilOk = Expect(persistHits >= 2U && !TreeHasText("242 / 256 KB"),
                               "Control Panel persists settings and telemetry is honest");
    g_shell.BindLiveContext(nullptr);
    g_shell.ReturnHome();
    return alarmOk && utilOk;
}

struct LiveBookPort final : gbx::apps::book_reader::IBookStoragePort
{
    gbx::test::stage4::MemFs fs{};
    gbx::foundation::Expected<std::size_t>
    ListBooks(std::string_view,
              std::span<gbx::apps::book_reader::BookCatalogEntry> out) noexcept override
    {
        (void)out[0].path.assign("/sd/books/real.txt");
        (void)out[0].filename.assign("real.txt");
        out[0].sizeBytes = 64U;
        return 1U;
    }
    gbx::foundation::Expected<std::size_t> ReadFile(std::string_view p,
                                                    std::span<std::uint8_t> d) noexcept override
    {
        return fs.Get(p, d);
    }
    gbx::foundation::Status WriteFile(std::string_view p,
                                      std::span<const std::uint8_t> d) noexcept override
    {
        return fs.Put(p, d);
    }
};

struct LiveGpxSink final : gbx::apps::offline_maps::IGpxTrackSink
{
    gbx::foundation::StaticString<64U> lastName{};
    gbx::foundation::Status BeginTrack(std::string_view n) noexcept override
    {
        (void)lastName.assign(n);
        return gbx::foundation::Status::ok();
    }
    gbx::foundation::Status
    AppendTrackPoint(const gbx::apps::offline_maps::GpsFix&) noexcept override
    {
        return gbx::foundation::Status::ok();
    }
    gbx::foundation::Status EndTrack() noexcept override { return gbx::foundation::Status::ok(); }
};

bool TestRealAppsBooksMapsEmuShell() noexcept
{
    using namespace gbx::test::stage4;
    LiveBookPort bp{};
    const std::string_view bk = "# RealCh\nReal book content from SD!\n";
    (void)bp.fs.Put("/sd/books/real.txt",
                    {reinterpret_cast<const std::uint8_t*>(bk.data()), bk.size()});
    gbx::apps::book_reader::BookLibrarySession bookSess{bp};
    gbx::apps::offline_maps::MapTileViewer viewer{};
    LiveGpxSink gpx{};
    gbx::apps::offline_maps::MapLiveOverlay maps{viewer, nullptr, &gpx};
    (void)bp.fs.Put("/sd", {}, true), (void)bp.fs.Put("/flash", {}, true);
    const std::string_view fl = "RealFileLine1\n";
    (void)bp.fs.Put("/sd/real.txt", {reinterpret_cast<const std::uint8_t*>(fl.data()), fl.size()});
    FakeFmPort fmPort{bp.fs};
    gbx::apps::file_manager::FileBrowserLiveVfs fm{fmPort};
    gbx::apps::security_vault::VaultFileHooks vh{};
    vh.userContext = &bp.fs;
    vh.readFile = [](void* c, std::string_view p, std::span<std::uint8_t> d) noexcept
    { return static_cast<MemFs*>(c)->Get(p, d); };
    vh.writeFile = [](void* c, std::string_view p, std::span<const std::uint8_t> d) noexcept
    { return static_cast<MemFs*>(c)->Put(p, d); };
    gbx::test::pim::Port pim{};
    gbx::apps::desktop_shell::DesktopShellLiveContext live{};
    live.pimPort = &pim;
    live.books = &bookSess, live.maps = &maps, live.files = &fm, live.vaultHooks = &vh;
    g_shell.BindLiveContext(&live);

    g_shell.OpenApp(ActiveAppId::BookReader, 8000ULL);
    Key(ShellKey::Tab, '\0', 8005ULL);
    (void)RenderCrc();
    const bool emptyBk = Expect(TreeHasText("No book open") && !TreeHasText("Morning mist"),
                                "BookReader empty state before opening book");
    for (int i = 0; i < 3; ++i)
    {
        Key(ShellKey::Tab, '\0', 8006ULL + static_cast<std::uint64_t>(i));
    }
    Key(ShellKey::Enter, '\0', 8010ULL);
    (void)RenderCrc();
    const bool liveBk =
        Expect(TreeHasText("Real book content from SD!"), "BookReader live SD text");

    g_shell.OpenApp(ActiveAppId::OfflineMaps, 8100ULL);
    Key(ShellKey::Char, 't', 8110ULL), Key(ShellKey::Tab, '\0', 8120ULL);
    (void)RenderCrc();
    const bool mapsOk = Expect(gpx.lastName.view() == "track" && !TreeHasText("Danilovsky"),
                               "Maps GPX clean name and no Danilovsky route");
    g_shell.OpenApp(ActiveAppId::FileManager, 8200ULL);
    Key(ShellKey::Enter, '\0', 8210ULL);
    (void)RenderCrc();
    const bool fmOk = Expect(TreeHasText("RealFileLine1") && !TreeHasText("Bridge Share"),
                             "FileManager previews real VFS file without Bridge Share");
    g_shell.OpenApp(ActiveAppId::PocketPim, 8300ULL);
    TypeText("nJo", 8301ULL); // New contact in the empty address book.
    Key(ShellKey::Enter, '\0', 8305ULL);
    Key(ShellKey::Enter, '\0', 8310ULL);
    TypeText("ey", 8320ULL);
    Key(ShellKey::Enter, '\0', 8340ULL);
    g_shell.ReturnHome();
    g_shell.OpenApp(ActiveAppId::PocketPim, 8350ULL);
    (void)RenderCrc();
    const bool pimOk = Expect(TreeHasText("Joy") && pim.cards.writes == 2U &&
                                  pim.cards.data.find("FN:Joy") != std::string_view::npos,
                              "Contact edit persists in the vCard and reloads in PocketPim");
    g_shell.BindLiveContext(nullptr), g_shell.ReturnHome();
    return emptyBk && liveBk && mapsOk && fmOk && pimOk;
}

} // namespace

int main()
{
    if (!TestMenuFrame0Mail() || !TestTelegramMeshScrolling() || !TestAiRssMapsMediaBooks() ||
        !TestRemainingAppsScrollBack() || !TestRealAppsClockCalcUtility() ||
        !TestRealAppsBooksMapsEmuShell())
    {
        return 1;
    }
    static_cast<void>(std::fprintf(stdout, "PASS: TestAstra1to1Scrolling\n"));
    return 0;
}
