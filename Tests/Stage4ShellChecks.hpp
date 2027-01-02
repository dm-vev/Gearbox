/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Tests (Host ASan + UBSan)
 * Module: TestStage4AppsLiveWiring
 * File:   Stage4ShellChecks.hpp
 */
#pragma once

#include "gbx/Api/MeshRadio/MeshCoreCodec.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

namespace
{
namespace ds = gbx::apps::desktop_shell;
namespace ui = gbx::api::user_interface::tree;
using Kind = ui::UiNodeKind;
using App = ds::ActiveAppId;

struct ShellFixture
{
    ds::DesktopShellLiveContext live{};
    ds::DesktopShell shell{};
    std::array<std::uint16_t, ds::DesktopShell::kFramebufferPixels> frame{};

    ShellFixture() noexcept
    {
        shell.SetThemeEffectsEnabled(false);
        shell.BindLiveContext(&live);
    }

    void Draw(std::uint64_t now = 1000U) noexcept
    {
        shell.Tick(now);
        shell.Render(frame);
    }
    const ui::UiNode* Find(Kind kind, std::size_t index = 0) const noexcept
    {
        const auto& tree = shell.LastUiTree();
        for (ui::NodeId i = 0; i < tree.NodeCount(); ++i)
        {
            const auto& node = tree.Node(i);
            if (node.kind == kind && index-- == 0)
            {
                return &node;
            }
        }
        return nullptr;
    }
    std::string_view Row(std::size_t index) const noexcept
    {
        const auto* row = Find(Kind::StandbyRow, index);
        return row ? shell.LastUiTree().TextOf(row->text0) : std::string_view{};
    }
    bool Flag(Kind kind, std::size_t index, bool active) const noexcept
    {
        const auto* node = Find(kind, index);
        return node && ((node->flags & ui::kFlagActive) != 0) == active;
    }
    bool Header(int bars, int count) const noexcept
    {
        const auto* node = Find(Kind::StatusHeader);
        return node && node->i0 == bars && (node->i2 & 255) == count &&
               (node->i2 & ui::kStatusSevenBars) != 0;
    }

    void VerifyRadio() noexcept
    {
        live.bridgeStatus.wifiConnected = true;
        for (int i = 0; i <= 6; ++i)
        {
            live.bridgeStatus.wifiRssiDbm = static_cast<std::int8_t>(-90 + (40 * i + 3) / 6);
            Draw();
            CHECK(Header(i + 1, 0));
            CHECK(shell.StatusBar().m_rssiBars == i + 1);
            int lit = 0;
            for (int y = 19; y >= 1; y -= 3)
            {
                lit += frame[static_cast<std::size_t>(y * 320 + 3)] == frame[19 * 320 + 3];
            }
            CHECK(lit == i + 1);
        }
        CHECK(Row(4) == "Test lab · Wi-Fi connected");
        live.wifiRssiMeasured = false;
        Draw();
        CHECK(Header(1, 0) && shell.StatusBar().m_signalStale);
        live.meshReceiving = true;
        live.meshHeardMs = 1000U;
        live.meshRssiDbm = -100;
        live.bridgeStatus.wifiConnected = false;
        Draw();
        CHECK(Header(4, 0) && Row(3).find("signal") != std::string_view::npos);
        shell.MutableProfiles().SetProfile(ds::DesktopShell::ProfileId::Airplane);
        Draw();
        CHECK(Header(0, 0) && Row(4) == "Wi-Fi off");
        shell.MutableProfiles().SetProfile(ds::DesktopShell::ProfileId::Normal);
        Draw(61000U);
        CHECK(Header(0, 0) && Row(3).find("listening") != std::string_view::npos);
    }

    void VerifyWlan() noexcept
    {
        ds::LiveSettingsSnapshot settings{};
        settings.oobeCompleted = true;
        CHECK(settings.wifiSsid.assign("Test lab"));
        shell.ApplyPersistedSettings(settings);
        std::array<gbx::api::networking::WifiScanEntry, 2> scan{};
        CHECK(scan[0].ssid.assign("Other") && scan[1].ssid.assign("Test lab"));
        scan[0].rssi_dbm = -88;
        scan[1].rssi_dbm = -49;
        live.wifiRssiMeasured = false;
        live.wifiScan = scan;
        live.bridgeStatus.wifiConnected = true;
        live.bridgeStatus.bridgeConnected = true;
        live.bridgeStatus.pendingOutbox = 7;
        Draw();
        CHECK(Row(4) == "Test lab · Bridge online (7)" && Header(7, 0));
        CHECK(!Find(Kind::VoicemailPill));
        live.wifiScan = {};
        live.bridgeStatus = {};
        live.wifiRssiMeasured = true;
    }

    void VerifyBadgeLimit(gbx::apps::telegram_communicator::TelegramChatController& tg) noexcept
    {
        CHECK(tg.SetDialogMuted(2, false).is_ok());
        for (int i = 0; i < 255; ++i)
        {
            CHECK(tg.ReserveMessage() && tg.IngestIncoming(2, "Peer", "Update").has_value());
        }
        Draw();
        CHECK(shell.StatusBar().m_unreadCount == 256 && Header(0, 255));
        CHECK(Find(Kind::VoicemailPill));
        CHECK(tg.SelectDialog(2).is_ok());
        Draw();
        CHECK(Header(0, 0) && !Find(Kind::VoicemailPill));
    }

    void VerifyMenu() noexcept
    {
        shell.OpenMainMenu();
        Draw(62000U);
        CHECK(Flag(Kind::MenuGridItem, 2, true));
        CHECK(Flag(Kind::MenuGridItem, 3, false));
        CHECK(Flag(Kind::MenuGridItem, 11, false));
        live.meshReceiving = false;
        shell.OpenApp(App::Calculator);
        shell.OpenMainMenu();
        Draw();
        CHECK(Flag(Kind::MenuGridItem, 7, true));
        CHECK(Flag(Kind::MenuGridItem, 2, false));
        shell.ReturnHome();
        shell.OpenMainMenu();
        Draw();
        CHECK(Flag(Kind::MenuGridItem, 7, false));
        shell.OpenApp(App::TelegramCommunicator);
        shell.OpenMainMenu();
        Draw();
        CHECK(Flag(Kind::MenuGridItem, 3, true));
        shell.ToggleMenuStyle();
        Draw();
        CHECK(Flag(Kind::ListRow, 3, true));
        shell.ReturnHome();
        shell.OpenMainMenu();
        Draw();
        CHECK(Flag(Kind::ListRow, 3, false));
    }
};
void VerifyCalendar(gbx::apps::pocket_pim::IPimStoragePort& port) noexcept
{
    ShellFixture f{};
    gbx::apps::pocket_pim::PimStorageSync pim{};
    f.live.pim = &pim;
    f.live.pimPort = &port;
    ds::LiveWallClockSnapshot clock{};
    clock.synced = true;
    clock.day = 26;
    clock.weekday = 6;
    clock.hour = 9;
    f.shell.SetLiveWallClock(clock);
    f.Draw();
    CHECK(f.Row(2) == "10:00 Radio Net");
    clock.hour = 11;
    f.shell.SetLiveWallClock(clock);
    f.Draw();
    CHECK(f.Row(2) == "No more entries today");
    gbx::apps::pocket_pim::PimNotebookModel schedule{};
    CHECK(schedule.AddEvent(20261227U, 480U, 10U, "Tomorrow").has_value());
    CHECK(schedule.AddEvent(20261226U, 800U, 15U, "Later").has_value());
    CHECK(schedule.AddEvent(20261226U, 710U, 15U, "Next").has_value());
    CHECK(schedule.AddEvent(20261226U, 510U, 15U, "Past").has_value());
    std::array<char, 512U> scratch{};
    CHECK(pim.SaveAll(schedule, port, scratch).is_ok());
    f.shell.ReturnHome();
    f.Draw();
    CHECK(f.Row(2) == "11:50 Next");
    clock.hour = 14;
    f.shell.SetLiveWallClock(clock);
    f.Draw();
    CHECK(f.Row(2) == "27/12 8:00 Tomorrow");
}
} // namespace
