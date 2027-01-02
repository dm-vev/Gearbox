/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests (Host ASan/UBSan Verification)
 * Module: TestStage0ImeUi
 * File:   TestStage0ImeUi.cpp
 *
 * Host ASan+UBSan tests for Stage 0 InputMethodService, fast rendering / dirty
 * rects, UiTree touch gestures, Telegram scrolling, Lock Screen, Power Menu,
 * and First-Boot OOBE Wizard.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <string_view>

#include "gbx/Api/Graphics/Rgb565Canvas.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/Input/TouchGestureRecognizer.hpp"
#include "gbx/Api/Input/Utf8LineEditor.hpp"
#include "gbx/Api/UserInterface/UiFastRender.hpp"
#include "gbx/Api/UserInterface/UiGestureRouter.hpp"
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Environment/InputMethodService/ImeRouter.hpp"
#include "gbx/Environment/InputMethodService/KeyboardBacklightController.hpp"
#include "gbx/Environment/InputMethodService/SystemClipboard.hpp"

namespace
{

using namespace gbx::api::graphics;
using namespace gbx::api::input;
using namespace gbx::api::user_interface::tree;
using namespace gbx::apps::desktop_shell;
using namespace gbx::environment::input_method_service;

DesktopShell g_shell{};
std::array<std::uint16_t, DesktopShell::kFramebufferPixels> g_fb{};
std::array<std::uint16_t, WallpaperCache::kPixelCount> g_wpBuf{};
SystemAction g_lastAction{SystemAction::PowerOff};
std::uint32_t g_actionCount{0U};

void OnAction(void*, SystemAction act) noexcept
{
    g_lastAction = act;
    ++g_actionCount;
}

bool Expect(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        static_cast<void>(std::fprintf(stderr, "FAIL: %s\n", msg));
        return false;
    }
    return true;
}

std::uint32_t RenderCrc() noexcept
{
    g_fb.fill(0U);
    g_shell.Render(g_fb);
    return Rgb565Canvas{g_fb, DesktopShell::kDisplayWidth, DesktopShell::kDisplayHeight}
        .ComputeCrc32();
}

TouchEvent MakeTouch(TouchPhase phase, std::int16_t x, std::int16_t y, std::uint64_t ms) noexcept
{
    return TouchEvent::single(0U, phase, Point{x, y},
                              gbx::foundation::MonotonicTime{ms * 1'000'000ULL});
}

ImeRouteResult TapKey(ImeRouter& ime, PhysicalKeyCode key, std::uint64_t ms) noexcept
{
    const auto r = ime.ProcessKeyAt(key, true, ms);
    (void)ime.ProcessKeyAt(key, false, ms + 20ULL);
    return r;
}

bool TestImeLayoutsLayers() noexcept
{
    ImeRouter ime{KeyboardLayoutId::EnglishQwerty, KeyboardLayoutId::RussianJcuken};
    Utf8LineEditor ed{};
    SystemClipboard clip{};

    (void)TapKey(ime, PhysicalKeyCode::ShiftLeft, 100ULL);
    if (!Expect(ime.IsShiftPending() && !ime.IsShiftLocked(), "Shift sticky one-shot active"))
    {
        return false;
    }
    ImeRouter::ApplyToEditor(TapKey(ime, PhysicalKeyCode::A, 150ULL), ed, clip, 150ULL);
    ImeRouter::ApplyToEditor(TapKey(ime, PhysicalKeyCode::B, 200ULL), ed, clip, 200ULL);
    if (!Expect(ed.Text() == "Ab", "One-shot shift produced Ab"))
    {
        return false;
    }

    (void)ime.ProcessKeyAt(PhysicalKeyCode::Sym, true, 300ULL);
    const auto sw = TapKey(ime, PhysicalKeyCode::Space, 320ULL);
    (void)ime.ProcessKeyAt(PhysicalKeyCode::Sym, false, 360ULL);
    if (!Expect(sw.m_layoutToggled && ime.ActiveLayout() == KeyboardLayoutId::RussianJcuken,
                "Sym+Space switched to RU JCUKEN"))
    {
        return false;
    }
    const auto q = TapKey(ime, PhysicalKeyCode::Q, 400ULL);
    ImeRouter::ApplyToEditor(q, ed, clip, 400ULL);
    ime.SetRussianLayout(KeyboardLayoutId::RussianPhonetic);
    const auto d = TapKey(ime, PhysicalKeyCode::D, 450ULL);
    ImeRouter::ApplyToEditor(d, ed, clip, 450ULL);
    if (!Expect(q.m_utf8.view() == "\xD0\xB9" && d.m_utf8.view() == "\xD0\xB4",
                "JCUKEN Q->й and Phonetic D->д"))
    {
        return false;
    }

    if (!Expect(ed.CodepointCount() == 4U && ed.MoveLeft() && ed.DeleteForward() && ed.MoveHome() &&
                    ed.MoveRight() && ed.Backspace() && ed.MoveEnd(),
                "UTF-8 cursor and delete ops"))
    {
        return false;
    }
    ed.SelectAll();
    (void)clip.Copy(ed.SelectedText(), 3000ULL);
    ed.Clear();
    ed.InsertUtf8(clip.Paste(3010ULL));
    return Expect(ed.Text() == "b\xD0\xB9", "Clipboard UTF-8 roundtrip");
}

bool TestImeRepeatBacklight() noexcept
{
    ImeRouter ime{};
    (void)ime.ProcessKeyAt(PhysicalKeyCode::Space, true, 1000ULL);
    const bool early = ime.PollRepeat(1349ULL).m_emittedText;
    const auto r1 = ime.PollRepeat(1350ULL);
    const auto r2 = ime.PollRepeat(1435ULL);
    (void)ime.ProcessKeyAt(PhysicalKeyCode::Space, false, 1450ULL);
    (void)ime.ProcessKeyAt(PhysicalKeyCode::Enter, true, 1500ULL);
    const auto enterRep = ime.PollRepeat(2500ULL);
    (void)ime.ProcessKeyAt(PhysicalKeyCode::Enter, false, 2550ULL);
    if (!Expect(!early && r1.m_isRepeat && r2.m_isRepeat &&
                    enterRep.m_editAction == ImeEditAction::None,
                "Auto-repeat 350/85ms and Enter non-repeating"))
    {
        return false;
    }

    SystemClipboard clip{};
    (void)clip.Copy("public-1", 100ULL);
    (void)clip.Cut("secret-otp", 200ULL, true, 500ULL);
    if (!Expect(clip.Paste(300ULL) == "secret-otp" && clip.ExpireDue(700ULL) == 1U &&
                    clip.Paste(700ULL) == "public-1",
                "Clipboard sensitive TTL auto-expiry"))
    {
        return false;
    }
    (void)clip.Copy("pin-tmp", 800ULL, true);
    clip.OnScreenLocked();
    if (!Expect(clip.HistoryCount(810ULL) == 1U && !clip.IsLatestSensitive(810ULL),
                "Screen lock scrubs sensitive clipboard"))
    {
        return false;
    }

    KeyboardBacklightController bl{};
    bl.OnAmbientLux(20U, 1000ULL);
    bl.OnKeyActivity(1000ULL);
    const bool lit = bl.CurrentPermille() == 500U;
    bl.Tick(16000ULL);
    const bool dim = bl.CurrentPermille() == 140U;
    bl.Tick(31000ULL);
    const bool off = bl.CurrentPermille() == 0U;
    bl.OnKeyActivity(32000ULL);
    bl.OnAmbientLux(500U, 32100ULL);
    const bool brightOff = bl.CurrentPermille() == 0U;
    bl.OnAmbientLux(20U, 32200ULL);
    bl.OnScreenLocked(true, 32300ULL);
    return Expect(lit && dim && off && brightOff && bl.CurrentPermille() == 0U,
                  "Keyboard backlight timeout/ambient/lock policy");
}

bool TestFastRenderDirtyRects() noexcept
{
    const bool blendOk = FastBlend565Raw(0x001FU, 0xF800U, 0U) == 0x001FU &&
                         FastBlend565Raw(0x001FU, 0xF800U, 255U) == 0xF800U &&
                         FastBlend565Raw(0x0000U, 0xFFFFU, 128U) != 0U;
    if (!Expect(blendOk, "FastBlend565Raw accuracy"))
    {
        return false;
    }

    auto& cache = WallpaperCache::Instance();
    cache.AttachExternalBuffer(g_wpBuf);
    cache.Invalidate();
    Rgb565Canvas canvas{g_fb, 320U, 240U};
    const std::uint32_t builds0 = cache.CacheRebuilds();
    cache.Blit(canvas, e72::E72ThemeId::ZodiumGraphite);
    const std::uint32_t crc1 = canvas.ComputeCrc32();
    const std::uint32_t hits1 = cache.CacheHits();
    cache.Blit(canvas, e72::E72ThemeId::ZodiumGraphite);
    const std::uint32_t crc2 = canvas.ComputeCrc32();
    const std::uint32_t hits2 = cache.CacheHits();
    cache.DetachExternalBuffer();
    if (!Expect(cache.CacheRebuilds() == builds0 + 1U && hits2 == hits1 + 1U && crc1 == crc2,
                "WallpaperCache external memcpy blit deterministic"))
    {
        return false;
    }

    UiDirtyTracker dirty{};
    dirty.MarkDirty({10, 10, 40, 20});
    dirty.MarkDirty({35, 15, 30, 25});
    dirty.MarkDirty({200, 180, 40, 30});
    g_shell.ReturnHome();
    g_shell.Render(g_fb);
    UiRenderPipeline::RenderRegion(DesktopShell::LastUiTree(), canvas, {0, 0, 320U, 24U});
    return Expect(dirty.RectCount() == 2U && dirty.BoundingRect().width == 230U &&
                      canvas.ComputeCrc32() != 0U,
                  "UiDirtyTracker merge + RenderRegion");
}

bool TestUiGestureRouterTouch() noexcept
{
    TouchGestureRecognizer rec{};
    (void)rec.Update(TouchPointSample{true, 160, 160, 100ULL});
    const auto d1 = rec.Update(TouchPointSample{true, 160, 130, 120ULL});
    const auto d2 = rec.Update(TouchPointSample{true, 160, 100, 140ULL});
    const auto rel = rec.Update(TouchPointSample{false, 160, 96, 160ULL});
    if (!Expect(d1.kind == TouchGestureKind::DragStep && d2.kind == TouchGestureKind::DragStep &&
                    rel.kind == TouchGestureKind::None,
                "Vertical drag suppresses duplicate SwipeUp"))
    {
        return false;
    }
    (void)rec.Update(TouchPointSample{true, 220, 120, 200ULL});
    (void)rec.Update(TouchPointSample{true, 190, 120, 220ULL});
    const auto hRel = rec.Update(TouchPointSample{false, 150, 120, 240ULL});
    if (!Expect(hRel.kind == TouchGestureKind::SwipeLeft, "Horizontal swipe still fires"))
    {
        return false;
    }

    g_shell.ReturnHome();
    g_shell.OpenApp(ActiveAppId::TelegramCommunicator, 1000ULL);
    (void)RenderCrc();
    const auto& tree = DesktopShell::LastUiTree();
    UiGestureRouter router{};
    (void)router.FeedTouch(MakeTouch(TouchPhase::Began, 160, 180, 1000ULL), tree);
    const auto step = router.FeedTouch(MakeTouch(TouchPhase::Moved, 160, 120, 1030ULL), tree);
    (void)router.FeedTouch(MakeTouch(TouchPhase::Ended, 160, 80, 1060ULL), tree);
    const auto coast = router.Tick(1080ULL, tree);
    (void)router.FeedTouch(MakeTouch(TouchPhase::Began, 6, 120, 2000ULL), tree);
    (void)router.FeedTouch(MakeTouch(TouchPhase::Moved, 60, 120, 2050ULL), tree);
    const auto back = router.FeedTouch(MakeTouch(TouchPhase::Ended, 72, 120, 2090ULL), tree);
    return Expect(step.m_kind == UiGestureKind::ScrollStep &&
                      coast.m_kind == UiGestureKind::InertialScroll &&
                      back.m_kind == UiGestureKind::EdgeSwipeBack,
                  "UiGestureRouter scroll + inertia + edge-back");
}

bool TestTelegramScrollAppTouch() noexcept
{
    g_shell.ReturnHome();
    g_shell.OpenApp(ActiveAppId::TelegramCommunicator, 5000ULL);
    const std::uint32_t crcList0 = RenderCrc();

    g_shell.HandleInput(ShellInputEvent{ShellKey::Menu, '\0', true}, 5010ULL);
    (void)RenderCrc();
    const auto& pt = DesktopShell::LastUiTree();
    bool softIsSelect = false;
    for (std::size_t i = 0U; i < pt.NodeCount(); ++i)
    {
        const auto& n = pt.Node(static_cast<NodeId>(i));
        if (n.kind == UiNodeKind::SoftKeyBar && pt.TextOf(n.text0) == "Select" &&
            pt.TextOf(n.text2) == "Cancel")
        {
            softIsSelect = true;
        }
    }
    if (!Expect(softIsSelect, "App PopupMenu auto-switches SoftKeyBar to Select/Cancel"))
    {
        return false;
    }

    g_shell.HandleTouchGesture({TouchGestureKind::Tap, 280, 100, 280, 100, 0, 0}, 5020ULL);
    (void)RenderCrc();
    g_shell.HandleTouchGesture({TouchGestureKind::Tap, 120, 66, 120, 66, 0, 0}, 5030ULL);
    const std::uint32_t crcThread0 = RenderCrc();
    g_shell.HandleInput(ShellInputEvent{ShellKey::Up, '\0', true}, 5040ULL);
    const std::uint32_t crcThreadUp = RenderCrc();
    g_shell.HandleInput(ShellInputEvent{ShellKey::Down, '\0', true}, 5050ULL);
    const std::uint32_t crcThreadDn = RenderCrc();
    g_shell.HandleInput(ShellInputEvent{ShellKey::Char, 'h', true}, 5060ULL);
    g_shell.HandleInput(ShellInputEvent{ShellKey::Char, 'i', true}, 5070ULL);
    const std::uint32_t crcWithDraft = RenderCrc();
    g_shell.HandleTouchGesture({TouchGestureKind::Tap, 120, 110, 120, 110, 0, 0}, 5080ULL);
    g_shell.HandleTouchGesture({TouchGestureKind::Tap, 120, 198, 120, 198, 0, 0}, 5090ULL);
    return Expect(crcThread0 != crcList0 && crcThreadUp != crcThread0 &&
                      crcThreadDn == crcThread0 && RenderCrc() == crcWithDraft,
                  "Telegram thread scrolls and non-row taps do not fire stray Enter");
}

void SendTap(std::int16_t x, std::int16_t y, std::uint64_t ms) noexcept
{
    g_shell.HandleTouchGesture({TouchGestureKind::Tap, x, y, x, y, 0, 0}, ms);
}

bool TestTouchKeypadTabStripScrub() noexcept
{
    g_shell.ReturnHome();
    g_shell.ConfigurePins("1234", "9119");
    g_shell.SetPocketGuardEnabled(false);
    g_shell.LockScreen(50000ULL);
    (void)RenderCrc();
    const auto tapCell = [](std::int32_t cellIdx, std::uint64_t ms) noexcept
    {
        const auto& tr = DesktopShell::LastUiTree();
        for (std::size_t i = 0U; i < tr.NodeCount(); ++i)
        {
            if (const auto& n = tr.Node(static_cast<NodeId>(i));
                n.kind == UiNodeKind::ListRow && n.i2 == cellIdx)
            {
                return SendTap(static_cast<std::int16_t>(n.x + n.w / 2),
                               static_cast<std::int16_t>(n.y + n.h / 2), ms);
            }
        }
    };
    tapCell(0, 50010ULL), tapCell(1, 50020ULL), tapCell(4, 50030ULL), tapCell(9, 50040ULL);
    bool allZero = true;
    for (const char c : g_shell.Security().m_lock.m_enteredPin.RawBytes())
    {
        allZero = allZero && (c == '\0');
    }
    tapCell(0, 50050ULL), tapCell(1, 50060ULL), tapCell(2, 50070ULL), tapCell(3, 50080ULL),
        tapCell(11, 50090ULL);
    const bool keypadUnlocked = !g_shell.IsLocked();
    g_shell.LockScreen(50200ULL);
    (void)RenderCrc();
    tapCell(0, 50210ULL), tapCell(1, 50220ULL), tapCell(2, 50230ULL), tapCell(3, 50240ULL);
    SendTap(40, 228, 50260ULL);
    if (!Expect(allZero && keypadUnlocked && !g_shell.IsLocked(),
                "LockScreen touch keypad, Unlock softkey, and volatile PIN scrub"))
    {
        return false;
    }
    g_shell.OpenApp(ActiveAppId::SecurityVault, 51000ULL);
    (void)RenderCrc(), SendTap(270, 34, 51010ULL);
    const bool vaultTab2 = (g_shell.ActiveSubTab() == 2U);
    g_shell.OpenApp(ActiveAppId::TelegramCommunicator, 51100ULL);
    const std::uint32_t tgTab0 = RenderCrc();
    SendTap(270, 34, 51110ULL);
    const std::uint32_t tgTab2 = RenderCrc();
    g_shell.OpenApp(ActiveAppId::MeshCommunicator, 51200ULL);
    const std::uint32_t meshTab0 = RenderCrc();
    SendTap(200, 34, 51210ULL);
    return Expect(vaultTab2 && tgTab2 != tgTab0 && RenderCrc() != meshTab0,
                  "TabStrip touch tap switches tabs in SecurityVault, Telegram, Mesh");
}

bool TestLockScreenBackoffPanic() noexcept
{
    g_shell.SetSystemActionCallback(OnAction, nullptr);
    g_actionCount = 0U;
    g_shell.ReturnHome();
    g_shell.ConfigurePins("1234", "9119");
    g_shell.SetPocketGuardEnabled(true);
    g_shell.LockScreen(10000ULL);
    (void)RenderCrc();
    g_shell.HandleInput({ShellKey::Char, '1', true}, 10050ULL);
    const bool blockedByPocket = g_shell.Security().m_lock.m_enteredPin.empty();
    g_shell.HandleInput({ShellKey::Left, '\0', true}, 10100ULL);
    g_shell.HandleInput({ShellKey::Right, '\0', true}, 10150ULL);
    if (!Expect(blockedByPocket && !g_shell.Security().m_lock.m_pocketGuardArmed,
                "Pocket guard blocks keys until Left+Right combo"))
    {
        return false;
    }

    (void)g_shell.SubmitLockPin("0000", 11000ULL);
    (void)g_shell.SubmitLockPin("0000", 11100ULL);
    const auto b3 = g_shell.SubmitLockPin("0000", 11200ULL);
    const auto blocked = g_shell.SubmitLockPin("1234", 13000ULL);
    const auto unlocked = g_shell.SubmitLockPin("1234", 16300ULL);
    if (!Expect(b3 == PinAttemptOutcome::BackoffActive &&
                    blocked == PinAttemptOutcome::BackoffActive &&
                    unlocked == PinAttemptOutcome::Unlocked && !g_shell.IsLocked(),
                "Exponential PIN backoff enforces 5s lockout then unlocks"))
    {
        return false;
    }

    g_shell.SetPocketGuardEnabled(false);
    g_shell.LockScreen(20000ULL);
    const auto panic = g_shell.SubmitLockPin("9119", 20100ULL);
    return Expect(panic == PinAttemptOutcome::PanicTriggered && g_actionCount == 1U &&
                      g_lastAction == SystemAction::PanicWipe,
                  "Panic PIN triggers SystemAction::PanicWipe");
}

bool TestPowerMenuOobe() noexcept
{
    g_shell.SetSystemActionCallback(OnAction, nullptr);
    g_shell.ReturnHome();
    g_shell.HandleInput({ShellKey::Power, '\0', true}, 30000ULL);
    g_shell.Tick(30750ULL);
    if (!Expect(g_shell.ActiveModal() == MenuModalKind::PowerMenu,
                "700ms Power hold opens Power Menu"))
    {
        return false;
    }
    (void)RenderCrc();
    for (int i = 0; i < 3; ++i)
    {
        g_shell.HandleInput({ShellKey::Down, '\0', true}, 30800ULL + static_cast<std::uint64_t>(i));
    }
    g_shell.HandleInput({ShellKey::Enter, '\0', true}, 30830ULL);
    if (!Expect(g_lastAction == SystemAction::RebootRecovery,
                "Power Menu Recovery triggers RebootRecovery"))
    {
        return false;
    }

    g_shell.StartOobe(40000ULL);
    for (int step = 0; step < 6; ++step)
    {
        (void)RenderCrc();
        g_shell.HandleInput({ShellKey::Enter, '\0', true},
                            40100ULL + static_cast<std::uint64_t>(step) * 50ULL);
    }
    return Expect(!g_shell.IsOobeActive() && g_shell.Security().m_oobe.m_completed &&
                      g_shell.ViewMode() == ShellViewMode::HomeGrid,
                  "6-step OOBE completes and enters HomeGrid");
}

} // namespace

int main()
{
    if (!TestImeLayoutsLayers() || !TestImeRepeatBacklight() || !TestFastRenderDirtyRects() ||
        !TestUiGestureRouterTouch() || !TestTelegramScrollAppTouch() ||
        !TestTouchKeypadTabStripScrub() || !TestLockScreenBackoffPanic() || !TestPowerMenuOobe())
    {
        return 1;
    }
    return 0;
}
