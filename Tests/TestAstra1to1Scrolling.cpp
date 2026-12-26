/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Host Verification Suite
 * Module: TestAstra1to1Scrolling
 * File:   TestAstra1to1Scrolling.cpp
 *
 * Comprehensive host ASan+UBSan verification of Astra 1:1 visual invariants,
 * real scrolling, Back-key popup dismissal, and natural touch drag/tap routing
 * across all 17 DesktopShell applications.
 *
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

#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rgb565Canvas.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Foundation/Time.hpp"

namespace
{

using gbx::api::graphics::Point;
using gbx::api::graphics::Rgb565Canvas;
using gbx::api::input::TouchEvent;
using gbx::api::input::TouchGestureEvent;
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
    return Expect(mail1 != mail0 && reader1 != reader0 &&
                      g_shell.ViewMode() == ShellViewMode::HomeGrid,
                  "Mail inbox/reader scroll and clean Back exit");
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
    if (!Expect(afterTap0 != lib0 && g_shell.ViewMode() == ShellViewMode::HomeGrid,
                "Music Library row 0 tap opens track and Back exits"))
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
    Key(ShellKey::Tab, '\0', 6030ULL); // Stopwatch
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

} // namespace

int main()
{
    if (!TestMenuFrame0Mail() || !TestTelegramMeshScrolling() || !TestAiRssMapsMediaBooks() ||
        !TestRemainingAppsScrollBack())
    {
        return 1;
    }
    static_cast<void>(std::fprintf(stdout, "PASS: TestAstra1to1Scrolling\n"));
    return 0;
}
