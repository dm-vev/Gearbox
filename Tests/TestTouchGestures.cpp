/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestTouchGestures.cpp
 *
 * Unit tests for touch tap, drag, flick, and long-press gesture recognition.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstdint>
#include <cstdio>

#include "gbx/Api/Graphics/Rgb565Canvas.hpp"
#include "gbx/Api/Input/TouchGestureRecognizer.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

namespace
{

using gbx::api::graphics::Rgb565Canvas;
using gbx::api::input::TouchGestureEvent;
using gbx::api::input::TouchGestureKind;
using gbx::api::input::TouchGestureRecognizer;
using gbx::api::input::TouchPointSample;
using gbx::apps::desktop_shell::ActiveAppId;
using gbx::apps::desktop_shell::DesktopShell;
using gbx::apps::desktop_shell::MenuModalKind;
using gbx::apps::desktop_shell::ShellKey;
using gbx::apps::desktop_shell::ShellViewMode;
using gbx::apps::desktop_shell::e72_ui::E72HomeMode;
using gbx::apps::desktop_shell::e72_ui::E72MenuStyle;

gbx::apps::desktop_shell::DesktopShellLiveContext g_live{};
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

[[nodiscard]] std::uint32_t RenderFrameCrc() noexcept
{
    g_fb.fill(0U);
    g_shell.Render(g_fb);
    Rgb565Canvas canvas{g_fb, DesktopShell::kDisplayWidth, DesktopShell::kDisplayHeight};
    return canvas.ComputeCrc32();
}

void SendTap(std::int16_t x, std::int16_t y, std::uint64_t nowMs) noexcept
{
    g_shell.HandleTouchGesture(TouchGestureEvent{TouchGestureKind::Tap, x, y, x, y, 0, 0}, nowMs);
}

bool TestRecognizerTaps() noexcept
{
    TouchGestureRecognizer rec{};
    auto ev = rec.Update(TouchPointSample{true, 100, 120, 1000ULL});
    if (!Expect(ev.kind == TouchGestureKind::None && rec.IsPressed(), "Down starts press"))
    {
        return false;
    }
    ev = rec.Update(TouchPointSample{false, 105, 124, 1060ULL});
    if (!Expect(ev.kind == TouchGestureKind::Tap && ev.x == 105 && ev.y == 124, "First tap fires"))
    {
        return false;
    }
    static_cast<void>(rec.Update(TouchPointSample{true, 112, 126, 1200ULL}));
    ev = rec.Update(TouchPointSample{false, 110, 125, 1250ULL});
    if (!Expect(ev.kind == TouchGestureKind::DoubleTap, "Second quick nearby tap is DoubleTap"))
    {
        return false;
    }
    static_cast<void>(rec.Update(TouchPointSample{true, 110, 125, 1700ULL}));
    ev = rec.Update(TouchPointSample{false, 110, 125, 1740ULL});
    return Expect(ev.kind == TouchGestureKind::Tap, "Delayed tap resets to single Tap");
}

bool TestRecognizerLongPress() noexcept
{
    TouchGestureRecognizer rec{};
    static_cast<void>(rec.Update(TouchPointSample{true, 80, 90, 2000ULL}));
    auto ev = rec.Update(TouchPointSample{true, 83, 92, 2419ULL});
    if (!Expect(ev.kind == TouchGestureKind::None, "Hold < 420ms does not fire LongPress"))
    {
        return false;
    }
    ev = rec.Update(TouchPointSample{true, 84, 92, 2420ULL});
    if (!Expect(ev.kind == TouchGestureKind::LongPress, "Hold >= 420ms fires LongPress"))
    {
        return false;
    }
    ev = rec.Update(TouchPointSample{true, 84, 92, 2600ULL});
    if (!Expect(ev.kind == TouchGestureKind::None, "LongPress fires once per hold"))
    {
        return false;
    }
    ev = rec.Update(TouchPointSample{false, 84, 92, 2650ULL});
    return Expect(ev.kind == TouchGestureKind::None, "Release after LongPress suppresses Tap");
}

bool TestRecognizerSwipes() noexcept
{
    TouchGestureRecognizer rec{};
    static_cast<void>(rec.Update(TouchPointSample{true, 10, 120, 3000ULL}));
    auto ev = rec.Update(TouchPointSample{false, 65, 122, 3120ULL});
    if (!Expect(ev.kind == TouchGestureKind::EdgeSwipeRight, "Left-edge right swipe"))
    {
        return false;
    }

    static_cast<void>(rec.Update(TouchPointSample{true, 160, 224, 3200ULL}));
    ev = rec.Update(TouchPointSample{false, 162, 180, 3300ULL});
    if (!Expect(ev.kind == TouchGestureKind::EdgeSwipeUp, "Bottom-edge up swipe"))
    {
        return false;
    }

    static_cast<void>(rec.Update(TouchPointSample{true, 220, 120, 3400ULL}));
    ev = rec.Update(TouchPointSample{false, 160, 124, 3480ULL});
    if (!Expect(ev.kind == TouchGestureKind::SwipeLeft, "SwipeLeft"))
    {
        return false;
    }

    static_cast<void>(rec.Update(TouchPointSample{true, 80, 120, 3500ULL}));
    ev = rec.Update(TouchPointSample{false, 145, 118, 3580ULL});
    if (!Expect(ev.kind == TouchGestureKind::SwipeRight, "SwipeRight"))
    {
        return false;
    }

    static_cast<void>(rec.Update(TouchPointSample{true, 160, 160, 3600ULL}));
    ev = rec.Update(TouchPointSample{false, 158, 110, 3680ULL});
    if (!Expect(ev.kind == TouchGestureKind::SwipeUp, "SwipeUp"))
    {
        return false;
    }

    static_cast<void>(rec.Update(TouchPointSample{true, 160, 80, 3700ULL}));
    ev = rec.Update(TouchPointSample{false, 162, 130, 3780ULL});
    return Expect(ev.kind == TouchGestureKind::SwipeDown, "SwipeDown");
}

bool TestRecognizerDrag() noexcept
{
    TouchGestureRecognizer rec{};
    static_cast<void>(rec.Update(TouchPointSample{true, 150, 100, 4000ULL}));
    auto ev = rec.Update(TouchPointSample{true, 150, 117, 4020ULL});
    if (!Expect(ev.kind == TouchGestureKind::None, "Move < 18px does not emit DragStep"))
    {
        return false;
    }
    ev = rec.Update(TouchPointSample{true, 150, 120, 4040ULL});
    if (!Expect(ev.kind == TouchGestureKind::DragStep && ev.deltaY == 20, "First DragStep +20"))
    {
        return false;
    }
    ev = rec.Update(TouchPointSample{true, 150, 140, 4060ULL});
    if (!Expect(ev.kind == TouchGestureKind::DragStep && ev.deltaY == 20, "Second DragStep +20"))
    {
        return false;
    }
    ev = rec.Update(TouchPointSample{false, 150, 102, 4100ULL});
    if (!Expect(ev.kind == TouchGestureKind::None, "DragStep suppresses Tap on release"))
    {
        return false;
    }
    static_cast<void>(rec.Update(TouchPointSample{true, 150, 100, 4200ULL}));
    rec.Reset();
    return Expect(!rec.IsPressed(), "Reset clears active touch state");
}

bool TestShellHomeSoftkeys() noexcept
{
    g_shell.ReturnHome();
    g_shell.SetHomeMode(E72HomeMode::Business, 5000ULL);
    SendTap(30, 50, 5010ULL);
    if (!Expect(g_shell.CurrentApp() == ActiveAppId::Clock, "Tap home clock opens Clock"))
    {
        return false;
    }
    g_shell.HandleTouchGesture({TouchGestureKind::EdgeSwipeRight, 70, 120, 10, 120, 60, 0},
                               5020ULL);
    if (!Expect(g_shell.ViewMode() == ShellViewMode::HomeGrid, "EdgeSwipeRight returns Home"))
    {
        return false;
    }
    SendTap(90, 40, 5030ULL);
    if (!Expect(g_shell.CurrentApp() == ActiveAppId::MailClient, "Tap shortcut 0 opens Mail"))
    {
        return false;
    }
    g_shell.HandleTouchGesture({TouchGestureKind::EdgeSwipeUp, 160, 170, 160, 224, 0, -54},
                               5040ULL);
    if (!Expect(g_shell.ViewMode() == ShellViewMode::HomeGrid, "EdgeSwipeUp returns Home"))
    {
        return false;
    }
    SendTap(120, 140, 5050ULL);
    if (!Expect(g_shell.CurrentApp() == ActiveAppId::MeshCommunicator, "Tap row 3 opens Mesh"))
    {
        return false;
    }
    SendTap(260, 228, 5060ULL);
    if (!Expect(g_shell.ViewMode() == ShellViewMode::HomeGrid, "Right softkey Back returns Home"))
    {
        return false;
    }
    SendTap(270, 200, 5070ULL);
    if (!Expect(g_shell.CurrentApp() == ActiveAppId::MailClient, "Voicemail pill opens Mail"))
    {
        return false;
    }
    SendTap(160, 228, 5080ULL);
    if (!Expect(g_shell.ViewMode() == ShellViewMode::TaskSwitcher, "Mid softkey opens Switcher"))
    {
        return false;
    }
    SendTap(160, 228, 5090ULL);
    if (!Expect(g_shell.ViewMode() == ShellViewMode::HomeGrid, "Mid softkey closes Switcher"))
    {
        return false;
    }
    g_shell.HandleTouchGesture({TouchGestureKind::SwipeLeft, 100, 120, 200, 120, -100, 0}, 5100ULL);
    return Expect(g_shell.HomeMode() == E72HomeMode::Personal, "SwipeLeft toggles Home mode");
}

bool TestShellMenuModal() noexcept
{
    g_shell.ReturnHome();
    g_shell.SetHomeMode(E72HomeMode::Business, 6000ULL);
    SendTap(40, 228, 6010ULL);
    if (!Expect(g_shell.ViewMode() == ShellViewMode::MainMenu, "Left softkey opens MainMenu"))
    {
        return false;
    }
    SendTap(200, 55, 6020ULL);
    if (!Expect(g_shell.CurrentApp() == ActiveAppId::MeshCommunicator,
                "Grid tap col 2 row 0 opens Mesh"))
    {
        return false;
    }
    g_shell.OpenMainMenu(6030ULL);
    g_shell.HandleTouchGesture({TouchGestureKind::LongPress, 160, 100, 160, 100, 0, 0}, 6040ULL);
    if (!Expect(g_shell.ActiveModal() == MenuModalKind::MainMenu, "LongPress opens Options modal"))
    {
        return false;
    }
    const E72MenuStyle beforeStyle = g_shell.MenuStyle();
    SendTap(150, 84, 6050ULL);
    if (!Expect(g_shell.ActiveModal() == MenuModalKind::None && g_shell.MenuStyle() != beforeStyle,
                "Modal row 1 toggles menu style"))
    {
        return false;
    }
    g_shell.HandleTouchGesture({TouchGestureKind::LongPress, 160, 100, 160, 100, 0, 0}, 6060ULL);
    SendTap(20, 100, 6070ULL);
    return Expect(g_shell.ActiveModal() == MenuModalKind::None, "Tap outside closes modal");
}

bool TestShellCalcMusicMaps() noexcept
{
    g_shell.OpenApp(ActiveAppId::Calculator, 7000ULL);
    const std::uint32_t crcBefore = RenderFrameCrc();
    SendTap(30, 110, 7010ULL);
    if (!Expect(RenderFrameCrc() == crcBefore, "Calculator history has no hidden keypad"))
        return false;
    SendTap(272, 140, 7020ULL); // Toggle sign.
    const std::uint32_t crcAfter = RenderFrameCrc();
    if (!Expect(crcAfter != crcBefore, "Calculator keypad touch updates display"))
    {
        return false;
    }
    SendTap(300, 140, 7050ULL); // Clear.

    g_shell.OpenApp(ActiveAppId::MediaPlayer, 7100ULL);
    SendTap(120, 34, 7110ULL); // Playing tab
    const std::uint32_t crcPlay1 = RenderFrameCrc();
    SendTap(160, 145, 7120ULL); // Scrub bar
    SendTap(211, 186, 7130ULL); // Next track
    const std::uint32_t crcPlay2 = RenderFrameCrc();
    if (!Expect(crcPlay2 != crcPlay1, "Music scrub + Next transport updates deck"))
    {
        return false;
    }
    SendTap(160, 186, 7140ULL); // Play/Pause
    SendTap(200, 34, 7150ULL);  // EQ tab
    SendTap(62, 120, 7160ULL);  // EQ slider 0
    SendTap(280, 34, 7170ULL);  // Voice tab
    SendTap(60, 100, 7180ULL);  // Voice Rec button
    const std::uint32_t crcVoice = RenderFrameCrc();
    if (!Expect(crcVoice != crcPlay2, "Music EQ + Voice touch renders"))
    {
        return false;
    }

    g_shell.OpenApp(ActiveAppId::OfflineMaps, 7200ULL);
    const std::uint32_t crcMap1 = RenderFrameCrc();
    SendTap(305, 95, 7210ULL);  // Zoom in '+'
    SendTap(305, 140, 7220ULL); // Zoom out '-'
    g_shell.HandleTouchGesture({TouchGestureKind::DragStep, 180, 130, 140, 110, 40, 20}, 7230ULL);
    const std::uint32_t crcMap2 = RenderFrameCrc();
    return Expect(crcMap2 != crcMap1, "Maps zoom + drag pan updates viewport");
}

bool TestBezelFooterTruthfulStatus() noexcept
{
    TouchGestureRecognizer rec{};
    (void)rec.Update({true, 280, 228, 8000ULL});
    (void)rec.Update({true, 280, 212, 8020ULL});
    const auto g = rec.Update({false, 280, 210, 8040ULL});
    if (!Expect(g.kind == TouchGestureKind::Tap && g.x == 280 && g.y == 228,
                "Bezel roll classifies as footer Tap at origin"))
    {
        return false;
    }
    g_shell.ReturnHome();
    g_shell.BindLiveContext(&g_live);
    if (!Expect(g_shell.StatusBar().m_unreadCount == 0U && g_shell.StatusBar().m_outboxCount == 0U,
                "Fresh live shell has zero unread/outbox counts"))
    {
        return false;
    }
    g_shell.OpenMainMenu(8050ULL);
    g_shell.HandleInput({ShellKey::Backspace, '\0', true}, 8060ULL);
    if (!Expect(g_shell.ViewMode() == ShellViewMode::HomeGrid, "Backspace exits MainMenu"))
    {
        return false;
    }
    g_shell.OpenApp(ActiveAppId::Profiles, 8070ULL);
    g_shell.HandleInput({ShellKey::Backspace, '\0', true}, 8080ULL);
    if (!Expect(g_shell.ViewMode() == ShellViewMode::HomeGrid, "Backspace exits Profiles"))
    {
        return false;
    }
    g_shell.OpenApp(ActiveAppId::OfflineMaps, 8090ULL);
    (void)RenderFrameCrc();
    SendTap(280, 226, 8100ULL);
    if (!Expect(g_shell.ViewMode() == ShellViewMode::HomeGrid, "Right SoftKey exits OfflineMaps"))
    {
        return false;
    }
    g_shell.StartOobe(8110ULL);
    (void)RenderFrameCrc();
    SendTap(60, 226, 8120ULL); // Next -> step 1
    if (!Expect(g_shell.Security().m_oobe.m_step == 1U, "OOBE left SoftKey advances"))
    {
        return false;
    }
    g_shell.HandleInput({ShellKey::Backspace, '\0', true}, 8130ULL);
    return Expect(g_shell.Security().m_oobe.m_step == 0U, "OOBE Backspace steps back");
}

} // namespace

int main()
{
    if (!TestRecognizerTaps() || !TestRecognizerLongPress() || !TestRecognizerSwipes() ||
        !TestRecognizerDrag() || !TestShellHomeSoftkeys() || !TestShellMenuModal() ||
        !TestShellCalcMusicMaps() || !TestBezelFooterTruthfulStatus())
    {
        return 1;
    }
    return 0;
}
