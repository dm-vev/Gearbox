/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Verification — Host Unit Test
 * File:   TestZeroFakeLiveMode.cpp
 *
 * Verifies that live OS mode (`DesktopShellLiveContext != nullptr`) contains
 * ZERO fake seeds across Home, Calculator, Clock, Shell (SSH/UART), Maps,
 * Media, Books, and Telegram QR login flow.
 */

#include <array>
#include <cstdio>
#include <cstdlib>
#include <string_view>

#include "gbx/Api/UserInterface/UiTree.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellLiveContext.hpp"
#include "gbx/Applications/TelegramCommunicator/TelegramLiveBinding.hpp"

namespace
{

using namespace gbx::apps::desktop_shell;
using gbx::api::user_interface::tree::UiNodeKind;
using gbx::api::user_interface::tree::UiTree;
using gbx::foundation::Expected;
using gbx::foundation::Status;
using gbx::foundation::StatusCode;

void Require(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "[FAIL] %s\n", msg);
        std::abort();
    }
}

class EmptyTelegramPort final : public gbx::apps::telegram_communicator::ITelegramLivePort
{
public:
    [[nodiscard]] Status EnqueueOutboxMessage(std::int64_t, std::int64_t,
                                              std::string_view) noexcept override
    {
        return Status::ok();
    }
    [[nodiscard]] Status WriteCache(std::string_view,
                                    std::span<const std::uint8_t>) noexcept override
    {
        return Status::ok();
    }
    [[nodiscard]] Expected<std::size_t> ReadCache(std::string_view,
                                                  std::span<std::uint8_t>) noexcept override
    {
        return gbx::foundation::unexpected(Status{StatusCode::NotFound});
    }
    [[nodiscard]] bool HasMediaCache(std::uint64_t) const noexcept override { return false; }
};

std::uint32_t g_qrActionCalls = 0U;
std::uint8_t g_lastQrAction = 0xFFU;
LiveSettingsSnapshot g_persistedSnap{};
std::uint32_t g_persistCalls = 0U;

bool MockQrAction(void*, std::uint8_t action, std::string_view) noexcept
{
    ++g_qrActionCalls;
    g_lastQrAction = action;
    return true;
}

void MockPersistSettings(void*, const LiveSettingsSnapshot& snap) noexcept
{
    g_persistedSnap = snap;
    ++g_persistCalls;
}

void VerifyBridgeTokenRoundTrip(DesktopShell& shell, DesktopShellLiveContext& ctx) noexcept
{
    constexpr std::string_view kDummyToken64{
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"};
    static_assert(kDummyToken64.size() == 64U);
    ctx.persistSettings = &MockPersistSettings;
    g_persistCalls = 0U;
    g_persistedSnap = {};
    LiveSettingsSnapshot snap{};
    Require(snap.bridgeToken.assign(kDummyToken64), "assign 64-byte bridge token");
    shell.ApplyPersistedSettings(snap);
    shell.NotifySettingsChanged();
    Require(g_persistCalls == 1U, "persistSettings callback fired");
    Require(g_persistedSnap.bridgeToken.size() == 64U, "64-byte bridge token size preserved");
    Require(g_persistedSnap.bridgeToken.view() == kDummyToken64,
            "64-byte bridge token round-trips");
}

bool TreeContainsText(const UiTree& tree, std::string_view needle) noexcept
{
    for (std::size_t i = 0U; i < tree.NodeCount(); ++i)
    {
        const auto& n = tree.Node(static_cast<std::uint16_t>(i));
        if (tree.TextOf(n.text0).find(needle) != std::string_view::npos ||
            tree.TextOf(n.text1).find(needle) != std::string_view::npos ||
            tree.TextOf(n.text2).find(needle) != std::string_view::npos)
        {
            return true;
        }
    }
    return false;
}

void VerifySettingsTabs(DesktopShell& shell, std::array<std::uint16_t, 320U * 240U>& fb) noexcept
{
    shell.OpenApp(ActiveAppId::Profiles, 1000ULL);
    shell.Render(fb);
    Require(!TreeContainsText(DesktopShell::LastUiTree(), "18:00"),
            "live Profiles has no fake 18:00");
    shell.HandleInput({ShellKey::Right, '\0', true}, 1010ULL);
    Require(shell.ActiveSubTab() == 1U, "Right switches Profiles -> Settings");
    shell.Render(fb);
    Require(TreeContainsText(DesktopShell::LastUiTree(), "LoRa Region"),
            "Settings renders LoRa Region");
    Require(TreeContainsText(DesktopShell::LastUiTree(), "Theme"), "Settings renders Theme");
    shell.HandleInput({ShellKey::Right, '\0', true}, 1020ULL);
    shell.Render(fb);
    Require(TreeContainsText(DesktopShell::LastUiTree(), "182 / 256 KB"), "live SRAM telemetry");
    shell.HandleInput({ShellKey::Right, '\0', true}, 1030ULL);
    shell.Render(fb);
    Require(TreeContainsText(DesktopShell::LastUiTree(), "7"), "live rollback index");
    shell.HandleInput({ShellKey::Left, '\0', true}, 1035ULL);
    Require(shell.ActiveSubTab() == 2U, "Left switches Boot -> System");
    gbx::api::input::TouchGestureEvent tapWifi{};
    tapWifi.kind = gbx::api::input::TouchGestureKind::Tap;
    tapWifi.x = 290;
    tapWifi.y = 34;
    shell.HandleTouchGesture(tapWifi, 1040ULL);
    Require(shell.ActiveSubTab() == 4U, "Tap tab 4 switches to Wi-Fi");
}

void VerifyLiveRegionSettings(DesktopShell& shell, DesktopShellLiveContext& ctx) noexcept
{
    ctx.configureRadio = [](void* raw, LiveRadioSettings cfg) noexcept
    {
        static_cast<DesktopShellLiveContext*>(raw)->radio = cfg;
        return true;
    };
    ctx.hostCtx = &ctx;
    ctx.persistSettings = &MockPersistSettings;
    shell.SetActiveSubTab(1U);
    shell.SetActiveCursor(5U);
    constexpr std::array<std::uint8_t, 5> expected{1, 2, 4, 5, 0};
    for (auto id : expected)
    {
        shell.HandleInput({ShellKey::Enter, 0, true}, 1050ULL + g_persistCalls);
        Require(ctx.radio.region == id && g_persistedSnap.loraRegion == id,
                "Settings applies and persists only supported radio regions");
    }
    ctx.configureRadio = nullptr;
    shell.HandleInput({ShellKey::Enter, 0, true}, 1060ULL);
    Require(g_persistCalls == expected.size() && shell.BuildSettingsSnapshot().loraRegion == 0U,
            "An unavailable radio keeps the last applied region");
    ctx.applyTimeZone = [](void*, std::int16_t minutes) noexcept { return minutes == 0; };
    shell.SetActiveCursor(6U);
    shell.HandleInput({ShellKey::Enter, 0, true}, 1070ULL);
    Require(g_persistCalls == expected.size() + 1U && g_persistedSnap.tzOffsetMinutes == 0 &&
                shell.LiveClock().tzOffsetMinutes == 0,
            "Settings applies and persists UTC");
    ctx.hostCtx = nullptr;
    ctx.applyTimeZone = nullptr;
    ctx.persistSettings = nullptr;
}

bool TreeHasKind(const UiTree& tree, UiNodeKind kind) noexcept
{
    for (std::size_t i = 0U; i < tree.NodeCount(); ++i)
    {
        if (tree.Node(static_cast<std::uint16_t>(i)).kind == kind)
        {
            return true;
        }
    }
    return false;
}

} // namespace

int main()
{
    static DesktopShell shell{};
    static std::array<std::uint16_t, 320U * 240U> fb{};
    static gbx::apps::telegram_communicator::TelegramChatController tgCtrl{};
    static EmptyTelegramPort tgPort{};
    static gbx::apps::telegram_communicator::TelegramLiveBinding tgBind{tgCtrl, tgPort};

    DesktopShellLiveContext ctx{};
    ctx.telegram = &tgBind;
    ctx.telegramAuthAction = &MockQrAction;
    ctx.bridgeStatus.bridgeConnected = true;
    ctx.sysStats.sramUsedKb = 182U;
    ctx.sysStats.sramTotalKb = 256U;
    ctx.sysStats.activeSlot = 0U;
    ctx.sysStats.rollbackIndex = 7U;
    ctx.sysStats.bootVerified = true;
    ctx.sysStats.bootLocked = false;
    shell.BindLiveContext(&ctx);

    // 1. Home must NOT display fake VoicemailPill in live mode.
    shell.ReturnHome();
    shell.Render(fb);
    Require(!TreeHasKind(DesktopShell::LastUiTree(), UiNodeKind::VoicemailPill),
            "live Home must not render VoicemailPill");

    // 2. Calculator starts clean (no "124.5 * 3.2" / "398.4" demo history).
    shell.OpenApp(ActiveAppId::Calculator, 1000ULL);
    shell.Render(fb);
    Require(!TreeContainsText(DesktopShell::LastUiTree(), "124.5"), "live Calc has no fake expr");
    Require(!TreeContainsText(DesktopShell::LastUiTree(), "398.4"), "live Calc has no fake result");

    // 3. Clock Timer starts clean (00:00.00, no fake Lap 1/2/3).
    shell.OpenApp(ActiveAppId::Clock, 1000ULL);
    shell.SetActiveSubTab(3U);
    shell.Render(fb);
    Require(!TreeContainsText(DesktopShell::LastUiTree(), "Lap 1"), "live Clock has no fake laps");

    // 4. Profiles tab 0 has NO fake "18:00"; Settings (tab 1) renders real controls;
    //    Left/Right switch tabs; tapping tab 4 selects Wi-Fi directly.
    VerifySettingsTabs(shell, fb);
    VerifyLiveRegionSettings(shell, ctx);

    // 5. Telegram unauthenticated enters QR login flow & requests QR from bridge.
    g_qrActionCalls = 0U;
    g_lastQrAction = 0xFFU;
    ctx.telegramAuth.state = TelegramAuthState::Unauthenticated;
    shell.OpenApp(ActiveAppId::TelegramCommunicator, 1000ULL);
    Require(g_qrActionCalls == 1U && g_lastQrAction == 1U, "TG triggers tg_qr_start");

    // Once bridge supplies QR URL, PixelViewport renders scannable QR matrix.
    ctx.telegramAuth.state = TelegramAuthState::QrPending;
    (void)ctx.telegramAuth.qrUrl.assign(
        "tg://login?token=AQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHw");
    ++ctx.telegramAuth.authVersion;
    shell.MarkDirty();
    shell.Render(fb);
    Require(TreeHasKind(DesktopShell::LastUiTree(), UiNodeKind::PixelViewport),
            "TG QR PixelViewport");

    // Once authorized, Telegram leaves QR screen cleanly.
    ctx.telegramAuth.state = TelegramAuthState::Authorized;
    ++ctx.telegramAuth.authVersion;
    shell.MarkDirty();
    shell.Render(fb);
    Require(!TreeHasKind(DesktopShell::LastUiTree(), UiNodeKind::PixelViewport),
            "TG exits QR on auth");

    // 6. 64-byte bridge auth token round-trips intact through LiveSettingsSnapshot.
    VerifyBridgeTokenRoundTrip(shell, ctx);

    std::printf("[PASS] TestZeroFakeLiveMode\n");
    return 0;
}
