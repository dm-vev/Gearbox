/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestUiKitRuntime.cpp
 *
 * Unit tests for UI kit layout, focus traversal, scrolling, and widget events.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>

#include "E72RasterChecks.hpp"
#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/E72Renderer.hpp"
#include "gbx/Api/Graphics/GlyphAtlas.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Rgb565Canvas.hpp"
#include "gbx/Api/Input/InputNormalizer.hpp"
#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/KeyboardLayout.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/UserInterface/FocusListWidget.hpp"
#include "gbx/Api/UserInterface/StatusBarRenderer.hpp"
#include "gbx/Api/UserInterface/ThemePalette.hpp"
#include "gbx/Api/UserInterface/UiFastRender.hpp"
#include "gbx/Api/UserInterface/UiLayoutEngine.hpp"
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"
#include "gbx/Api/UserInterface/UiTree.hpp"
#include "gbx/Environment/DisplayCompositor/FrameCompositor.hpp"
#include "gbx/Environment/InputMethodService/ImeRouter.hpp"

using gbx::api::graphics::ColorRgb565;
using gbx::api::graphics::GlyphAlign;
using gbx::api::graphics::GlyphAtlas;
using gbx::api::graphics::Rectangle;
using gbx::api::graphics::Rgb565Canvas;
using gbx::api::input::FocusDirection;
using gbx::api::input::InputNormalizer;
using gbx::api::input::KeyboardLayoutId;
using gbx::api::input::KeyModifierFlag;
using gbx::api::input::KeyModifiers;
using gbx::api::input::NormalizedInputKind;
using gbx::api::input::PhysicalKeyCode;
using gbx::api::user_interface::FocusListWidget;
using gbx::api::user_interface::StatusBarRenderer;
using gbx::api::user_interface::StatusBarState;
using gbx::api::user_interface::StatusRadioMode;
using gbx::api::user_interface::StatusWifiMode;
using gbx::api::user_interface::ThemePalette;
using gbx::environment::display_compositor::CompositorLayerDesc;
using gbx::environment::display_compositor::FrameCompositor;
using gbx::environment::input_method_service::ImeRouter;

namespace
{

constexpr std::size_t kFbPixels = 320U * 240U;
std::array<std::uint16_t, kFbPixels> g_backBuffer{};
std::array<std::uint16_t, kFbPixels> g_uiBuffer{};
std::array<std::uint16_t, kFbPixels> g_secretBuffer{};
std::array<std::uint16_t, kFbPixels> g_scanoutBuffer{};

void Require(bool condition, const char* message, int line)
{
    if (!condition)
    {
        (void)std::fprintf(stderr, "FAIL line %d: %s\n", line, message);
        std::exit(1);
    }
}

#define CHECK(expr) Require((expr), #expr, __LINE__)

void TestCanvasPrimitives()
{
    Rgb565Canvas canvas{g_uiBuffer, 320U, 240U};
    CHECK(canvas.IsValid());
    canvas.Clear(ColorRgb565::from_raw(0x10A4U));
    canvas.ClearDirty();
    CHECK(!canvas.HasDirty());

    canvas.SetClipRect(Rectangle{10, 10, 20U, 20U});
    canvas.FillRect(Rectangle{0, 0, 100U, 100U}, ColorRgb565::from_raw(0xFFFFU));
    CHECK(canvas.DirtyRect() == (Rectangle{10, 10, 20U, 20U}));
    CHECK(canvas.GetPixel(9, 10).raw() == 0x10A4U);
    CHECK(canvas.GetPixel(10, 10).raw() == 0xFFFFU);
    CHECK(canvas.GetPixel(29, 29).raw() == 0xFFFFU);
    CHECK(canvas.GetPixel(30, 29).raw() == 0x10A4U);

    canvas.ResetClip();
    canvas.ClearDirty();
    canvas.DrawHLine(4, 4, 12, ColorRgb565::from_raw(0x867FU));
    canvas.DrawVLine(4, 4, 10, ColorRgb565::from_raw(0x66F3U));
    canvas.StrokeRoundedRect(Rectangle{50, 50, 30U, 16U}, ColorRgb565::from_raw(0xFDECU));
    CHECK(canvas.GetPixel(50, 50).raw() == 0x10A4U);
    CHECK(canvas.GetPixel(51, 50).raw() == 0xFDECU);
    CHECK(canvas.GetPixel(50, 51).raw() == 0xFDECU);
    CHECK(canvas.DirtyRect() == (Rectangle{4, 4, 76U, 62U}));

    const std::uint32_t crc1 = canvas.ComputeCrc32();
    const std::uint32_t crc2 = canvas.ComputeCrc32();
    CHECK(crc1 == crc2);
    CHECK(crc1 == 0xD79A82A1U);
}

void TestGlyphAtlasCyrillic()
{
    Rgb565Canvas canvas{g_uiBuffer, 320U, 240U};
    canvas.Clear(ColorRgb565::from_raw(0x10A4U));
    CHECK(GlyphAtlas::HasGlyph(U'A'));
    CHECK(GlyphAtlas::HasGlyph(U'Я'));
    CHECK(GlyphAtlas::HasGlyph(U'ё'));
    CHECK(GlyphAtlas::HasGlyph(U'Ё'));
    CHECK(GlyphAtlas::HasGlyph(U'№'));
    CHECK(!GlyphAtlas::HasGlyph(U'\U0001F600'));

    const std::uint16_t widthEn = GlyphAtlas::MeasureTextWidth("Hello", 1U);
    CHECK(widthEn == 29U);
    const std::uint16_t widthRu = GlyphAtlas::MeasureTextWidth("Привет", 1U);
    CHECK(widthRu == 35U);

    canvas.ClearDirty();
    const std::uint16_t drawn =
        GlyphAtlas::DrawText(canvas, 8, 8, "Привет, мир! Ёж ъщ №1", ColorRgb565::from_raw(0xEF7DU));
    CHECK(drawn > 0U);
    CHECK(canvas.HasDirty());

    const std::uint32_t emptyCrc = canvas.ComputeRegionCrc32(Rectangle{8, 80, 120U, 12U});
    const std::uint32_t textCrc = canvas.ComputeRegionCrc32(Rectangle{8, 8, 120U, 12U});
    CHECK(textCrc != emptyCrc);

    const std::uint32_t beforeFallback = canvas.ComputeRegionCrc32(Rectangle{8, 40, 12U, 12U});
    (void)GlyphAtlas::DrawGlyph(canvas, 8, 40, U'\U0001F600', ColorRgb565::from_raw(0xFFFFU));
    const std::uint32_t afterFallback = canvas.ComputeRegionCrc32(Rectangle{8, 40, 12U, 12U});
    CHECK(beforeFallback != afterFallback);
}

void TestInputNormalizer()
{
    InputNormalizer norm{};

    const auto wake = norm.FeedKey(PhysicalKeyCode::Enter, true, {}, 100ULL, true);
    CHECK(wake.kind == NormalizedInputKind::WakeConsumed);

    const auto first = norm.FeedKey(PhysicalKeyCode::TrackballDown, true, {}, 200ULL);
    CHECK(first.kind == NormalizedInputKind::KeyPress);
    const auto bounce = norm.FeedKey(PhysicalKeyCode::TrackballDown, true, {}, 210ULL);
    CHECK(bounce.kind == NormalizedInputKind::None);

    CHECK(norm.PollRepeat(549ULL).kind == NormalizedInputKind::None);
    const auto rep1 = norm.PollRepeat(550ULL);
    CHECK(rep1.kind == NormalizedInputKind::KeyRepeat);
    CHECK(rep1.key == PhysicalKeyCode::TrackballDown);
    CHECK(norm.PollRepeat(634ULL).kind == NormalizedInputKind::None);
    CHECK(norm.PollRepeat(635ULL).kind == NormalizedInputKind::KeyRepeat);

    const auto rel = norm.FeedKey(PhysicalKeyCode::TrackballDown, false, {}, 650ULL);
    CHECK(rel.kind == NormalizedInputKind::KeyRelease);
    CHECK(!norm.IsKeyHeld());

    const auto enterPress = norm.FeedKey(PhysicalKeyCode::Enter, true, {}, 700ULL);
    CHECK(enterPress.kind == NormalizedInputKind::KeyPress);
    CHECK(norm.PollRepeat(1500ULL).kind == NormalizedInputKind::None);

    CHECK(norm.FeedTrackball(1, 0, false, {}, 1000ULL).kind == NormalizedInputKind::None);
    CHECK(norm.FeedTrackball(2, 0, false, {}, 1010ULL).kind == NormalizedInputKind::None);
    const auto step = norm.FeedTrackball(2, 0, false, {}, 1020ULL);
    CHECK(step.kind == NormalizedInputKind::TrackballStep);
    CHECK(step.direction == FocusDirection::Right);
    CHECK(step.stepX == 1);

    CHECK(norm.FeedTrackball(0, 0, true, {}, 1050ULL).kind == NormalizedInputKind::None);
    const auto click = norm.FeedTrackball(0, 0, true, {}, 1100ULL);
    CHECK(click.kind == NormalizedInputKind::TrackballClick);
}

void TestThemePaletteTokens()
{
    const ThemePalette night = ThemePalette::ObsidianNight();
    const ThemePalette day = ThemePalette::DaylightHighContrast();

    CHECK(night.m_background.raw() == 0x10A4U);
    CHECK(night.m_textPrimary.raw() == 0xEF7DU);
    CHECK(night.m_focusTop.raw() == 0x3BB9U);
    CHECK(night.m_focusBottom.raw() == 0x11B0U);
    CHECK(night.m_unreadFill.raw() == 0xE149U);
    CHECK(night.HasReadableTextContrast());

    CHECK(day.m_background.raw() == 0xF7BDU);
    CHECK(day.m_textPrimary.raw() == 0x10C5U);
    CHECK(day.m_focusTop.raw() == 0x2316U);
    CHECK(day.m_focusBottom.raw() == 0x11B0U);
    CHECK(day.m_accentLink.raw() == 0x0A51U);
    CHECK(day.HasReadableTextContrast());
}

void TestStatusBarFocusList()
{
    const ThemePalette night = ThemePalette::ObsidianNight();
    Rgb565Canvas canvas{g_uiBuffer, 320U, 240U};
    canvas.Clear(night.m_background);

    StatusBarState prev{};
    prev.m_radioMode = StatusRadioMode::MeshCore;
    prev.m_wifiMode = StatusWifiMode::Connected;
    prev.m_hour = 14U;
    prev.m_minute = 25U;
    prev.m_batteryPercent = 82U;
    prev.m_unreadCount = 3U;
    (void)prev.m_localeBadge.assign("EN");
    (void)prev.m_profileLabel.assign("Normal");

    StatusBarRenderer::Render(canvas, prev, night);
    const std::uint32_t barBefore = canvas.ComputeRegionCrc32(StatusBarRenderer::kBarBounds);

    StatusBarState next = prev;
    (void)next.m_localeBadge.assign("RU");
    const Rectangle localeDirty = StatusBarRenderer::ComputeChangedRect(prev, next);
    CHECK(localeDirty == StatusBarRenderer::kSlotLocale);
    StatusBarRenderer::RenderChangedSlots(canvas, prev, next, night);
    const std::uint32_t barAfter = canvas.ComputeRegionCrc32(StatusBarRenderer::kBarBounds);
    CHECK(barBefore != barAfter);

    FocusListWidget list{};
    CHECK(list.AddItem("MeshCore", "Канал: Общий", "14:22", 5U));
    CHECK(list.AddItem("Telegram", "Привет от Алексея", "14:18", 120U));
    CHECK(list.AddItem("Почта", "Отчёт за неделю", "13:50", 0U));
    CHECK(list.AddItem("Карты", "Фикс 3D: 8 спутн.", "13:12", 0U));
    CHECK(list.AddItem("Терминал", "ssh deck@local", "12:40", 0U));
    CHECK(list.AddItem("Заметки", "todo.md", "11:05", 0U));

    list.Render(canvas, night);
    const std::uint32_t listInitial = canvas.ComputeRegionCrc32(list.Bounds());

    const Rectangle focusDirty = list.MoveFocus(1);
    CHECK(list.SelectedIndex() == 1U);
    CHECK(list.TopIndex() == 0U);
    CHECK(focusDirty.height == 68U);
    list.RenderRow(canvas, 0U, night);
    list.RenderRow(canvas, 1U, night);
    CHECK(canvas.ComputeRegionCrc32(list.Bounds()) != listInitial);

    const Rectangle scrollDirty = list.MoveFocus(4);
    CHECK(list.SelectedIndex() == 5U);
    CHECK(list.TopIndex() == 1U);
    CHECK(scrollDirty == list.Bounds());

    CHECK(canvas.ComputeCrc32() == 0x3C9459F8U);
}

void TestFrameCompositorLock()
{
    const ThemePalette night = ThemePalette::ObsidianNight();
    Rgb565Canvas back{g_backBuffer, 320U, 240U};
    Rgb565Canvas ui{g_uiBuffer, 320U, 240U};
    Rgb565Canvas secret{g_secretBuffer, 320U, 240U};
    Rgb565Canvas scanout{g_scanoutBuffer, 320U, 240U};

    back.Clear(night.m_background);
    ui.Clear(night.m_tabSurface);
    StatusBarState bar{};
    (void)bar.m_localeBadge.assign("RU");
    StatusBarRenderer::Render(ui, bar, night);
    FocusListWidget list{};
    CHECK(list.AddItem("Mesh", "Узел найден", "-82dBm", 2U));
    CHECK(list.AddItem("Telegram", "Ёлка и щёткой", "14:25", 0U));
    list.Render(ui, night);
    secret.Clear(ColorRgb565::from_raw(0xF800U));

    FrameCompositor comp{night.m_background};
    CHECK(comp.UpsertLayer(
        CompositorLayerDesc{1U, 0U, Rectangle{0, 0, 320U, 240U}, &back, true, false}));
    CHECK(comp.UpsertLayer(
        CompositorLayerDesc{2U, 10U, Rectangle{0, 0, 320U, 240U}, &ui, true, false}));
    CHECK(comp.UpsertLayer(
        CompositorLayerDesc{3U, 20U, Rectangle{100, 100, 60U, 40U}, &secret, true, true}));

    const auto fullReport = comp.Composite(scanout);
    CHECK(fullReport.m_frameSequence == 1ULL);
    CHECK(fullReport.m_dirtySpanCount == 1U);
    CHECK(fullReport.m_pixelsComposed == 320U * 240U);
    CHECK(scanout.GetPixel(120, 120).raw() == 0xF800U);

    const auto idleReport = comp.Composite(scanout);
    CHECK(idleReport.m_dirtySpanCount == 0U);
    CHECK(idleReport.m_pixelsComposed == 0U);

    const std::uint32_t unlockedCrc = scanout.ComputeCrc32();
    CHECK(unlockedCrc == 0x71672B48U);

    comp.MarkDirty(Rectangle{10, 20, 30U, 16U});
    const auto partial = comp.Composite(scanout);
    CHECK(partial.m_dirtySpanCount == 1U);
    CHECK(partial.m_pixelsComposed == 480U);

    comp.SetScreenLocked(true);
    const auto lockedReport = comp.Composite(scanout);
    CHECK(lockedReport.m_dirtySpanCount == 1U);
    CHECK(scanout.GetPixel(120, 120).raw() == 0x0000U);
    CHECK(scanout.ComputeCrc32() != unlockedCrc);
    CHECK(scanout.ComputeCrc32() == 0x38B48028U);
}

void TestImeRouterCyrillicIntegration()
{
    ImeRouter ime{KeyboardLayoutId::EnglishQwerty};
    CHECK(ime.LocaleBadge() == "EN");

    const auto enKey = ime.ProcessKey(PhysicalKeyCode::Q, true);
    CHECK(enKey.m_emittedText);
    CHECK(enKey.m_utf8.view() == "q");

    (void)ime.ProcessKey(PhysicalKeyCode::Sym, true);
    const auto toggle = ime.ProcessKey(PhysicalKeyCode::Space, true);
    CHECK(toggle.m_layoutToggled);
    CHECK(!toggle.m_emittedText);
    CHECK(ime.LocaleBadge() == "RU");
    (void)ime.ProcessKey(PhysicalKeyCode::Sym, false);

    const auto ruQ = ime.ProcessKey(PhysicalKeyCode::Q, true);
    CHECK(ruQ.m_emittedText);
    CHECK(ruQ.m_utf8.view() == "й");

    const auto ruUpperQ =
        ime.ProcessKey(PhysicalKeyCode::Q, true, KeyModifiers{KeyModifierFlag::Shift});
    CHECK(ruUpperQ.m_utf8.view() == "Й");

    const auto ruYo = ime.ProcessKey(PhysicalKeyCode::Q, true, KeyModifiers{KeyModifierFlag::Sym});
    CHECK(ruYo.m_utf8.view() == "ё");

    const auto ruYu = ime.ProcessKey(PhysicalKeyCode::U, true,
                                     KeyModifiers{KeyModifierFlag::Sym | KeyModifierFlag::Shift});
    CHECK(ruYu.m_utf8.view() == "Ю");

    Rgb565Canvas canvas{g_uiBuffer, 320U, 240U};
    canvas.Clear(ThemePalette::ObsidianNight().m_background);
    const std::uint16_t drawn =
        GlyphAtlas::DrawTextAligned(canvas, Rectangle{0, 0, 120U, 20U}, ruYo.m_utf8.view(),
                                    ThemePalette::kWhite, 1U, GlyphAlign::Left);
    CHECK(drawn == GlyphAtlas::kAdvanceX);
}

void TestE72TextLutOpaqueWallpaperSkip()
{
    using gbx::api::graphics::e72::E72FontFace;
    using gbx::api::graphics::e72::E72Renderer;
    using gbx::api::graphics::e72::E72ThemeId;
    using namespace gbx::api::user_interface::tree;

    Rgb565Canvas canvas{g_uiBuffer, 320U, 240U};
    canvas.Clear(ColorRgb565::from_raw(0x0000U));
    const std::int32_t wAscii = E72Renderer::MeasureText("Gearbox6 60 FPS!", E72FontFace::Title16);
    const std::int32_t wRu = E72Renderer::MeasureText("Привет 60", E72FontFace::Title16);
    CHECK(wAscii > 40 && wRu > 30);
    const std::int32_t drawn =
        E72Renderer::DrawText(canvas, 8, 24, "Gearbox6 60 FPS!", ColorRgb565::from_raw(0xFFFFU),
                              E72FontFace::Title16, 48);
    CHECK(drawn > 0 && drawn <= 48);
    E72Renderer::DrawTextCentered(canvas, 160, 48, "Centered Title", ColorRgb565::from_raw(0xFFFFU),
                                  E72FontFace::Soft16, 120);
    E72Renderer::DrawTextRight(canvas, 310, 72, "Right Aligned", ColorRgb565::from_raw(0xFFFFU),
                               E72FontFace::Small13, 120);
    CHECK(canvas.ComputeRegionCrc32(Rectangle{0, 0, 320U, 96U}) != 0U);

    WallpaperCache::Instance().AttachExternalBuffer(g_backBuffer);
    UiTree tree{};
    UiBuilder b{tree, E72ThemeId::ZodiumGraphite};
    const NodeId screen = b.BeginScreen();
    (void)b.AddNode(screen, UiNodeKind::Paper, 190, UiSizeMode::Fill);
    UiLayoutEngine::ComputeLayout(tree, {0, 0, 320U, 240U});
    const std::uint32_t hitsBefore = WallpaperCache::Instance().CacheHits();
    UiRenderPipeline::RenderRegion(tree, canvas, Rectangle{0, 24, 320U, 190U});
    CHECK(WallpaperCache::Instance().CacheHits() == hitsBefore);
    WallpaperCache::Instance().DetachExternalBuffer();
}

} // namespace

int main()
{
    TestCanvasPrimitives();
    Rgb565Canvas raster{g_uiBuffer, 320U, 240U};
    e72_raster::Run(raster);
    TestGlyphAtlasCyrillic();
    TestInputNormalizer();
    TestThemePaletteTokens();
    TestStatusBarFocusList();
    TestFrameCompositorLock();
    TestImeRouterCyrillicIntegration();
    TestE72TextLutOpaqueWallpaperSkip();
    std::printf("PASS TestUiKitRuntime\n");
    return 0;
}
