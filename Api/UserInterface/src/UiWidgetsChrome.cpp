#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"

#include <algorithm>
#include <array>

namespace gbx::api::user_interface::tree::detail
{
namespace
{

using graphics::ColorRgb565;
using graphics::Rgb565Canvas;
using graphics::e72::E72FontFace;
using graphics::e72::E72Renderer;
using graphics::e72::E72TextAlign;
using graphics::e72::E72ThemePalette;

constexpr std::uint16_t Pack565(std::int32_t r, std::int32_t g, std::int32_t b) noexcept
{
    const auto cr = static_cast<std::uint16_t>(std::clamp<std::int32_t>(r, 0, 255));
    const auto cg = static_cast<std::uint16_t>(std::clamp<std::int32_t>(g, 0, 255));
    const auto cb = static_cast<std::uint16_t>(std::clamp<std::int32_t>(b, 0, 255));
    return static_cast<std::uint16_t>(((cr >> 3U) << 11U) | ((cg >> 2U) << 5U) | (cb >> 3U));
}

constexpr std::array<std::int8_t, 12U> kTickX{0, 12, 24, 24, 24, 12, 0, -12, -24, -24, -24, -12};
constexpr std::array<std::int8_t, 12U> kTickY{-24, -24, -12, 0, 12, 24, 24, 24, 12, 0, -12, -24};

void DrawBatteryWidget(Rgb565Canvas& canvas, std::int32_t percent, ColorRgb565 border,
                       bool isLight) noexcept
{
    // Exact Astra horizontal 4-segment green Nokia battery icon.
    E72Renderer::FillRoundRect(canvas, 293, 6, 20, 10, 1,
                               isLight ? E72Renderer::C565(0xEF7DU) : E72Renderer::C565(0x18E3U));
    E72Renderer::StrokeRoundRect(canvas, 293, 6, 20, 10, 1, border);
    E72Renderer::FillRect(canvas, 313, 8, 2, 6, border);
    const std::int32_t segs = std::clamp<std::int32_t>((percent * 4 + 50) / 100, 1, 4);
    const ColorRgb565 fillCol = (percent <= 15)
                                    ? E72Renderer::C565(0xE228U)
                                    : ((percent <= 30) ? E72Renderer::C565(0xF5C6U)
                                                       : (isLight ? E72Renderer::C565(0x2D48U)
                                                                  : E72Renderer::C565(0x6E45U)));
    for (std::int32_t i = 0; i < 4; ++i)
    {
        E72Renderer::FillRect(canvas, 295 + i * 4, 8, 3, 6,
                              (i < segs) ? fillCol : E72Renderer::C565(0x31A7U));
    }
}

void PaintStatusHeader(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const ColorRgb565 ink = E72Renderer::C565(th.ink);
    E72Renderer::FillRoundGradV(
        canvas, node.x, node.y, node.w, node.h - 1, 0,
        th.isLight ? E72Renderer::C565(0xEF7EU) : E72Renderer::C565(0x3186U),
        th.isLight ? E72Renderer::C565(0xCE59U) : E72Renderer::C565(0x2104U),
        th.isLight ? 235U : 220U);
    E72Renderer::FillRectAlpha(canvas, node.x, node.y + node.h - 1, node.w, 1,
                               th.isLight ? E72Renderer::C565(0x8410U) : E72Renderer::C565(0x0000U),
                               180U);
    const bool offline = (node.flags & kFlagOffline) != 0U;
    std::int32_t titleX = 24;
    if (offline)
    {
        E72Renderer::DrawLine(canvas, 7, 8, 15, 16, ink, 2);
        E72Renderer::DrawLine(canvas, 15, 8, 7, 16, ink, 2);
        titleX = 26;
    }
    else
    {
        const std::int32_t bars = std::clamp<std::int32_t>(node.i0, 0, 5);
        for (std::int32_t i = 0; i < 5; ++i)
        {
            const std::int32_t bh = 3 + i * 2;
            const std::uint8_t a = (i < bars) ? 255U : 70U;
            E72Renderer::FillRectAlpha(canvas, 6 + i * 3, 17 - bh, 2, bh, ink, a);
        }
        const std::string_view radio = tree.TextOf(node.text2);
        if (!radio.empty())
        {
            E72Renderer::DrawTextVertCentered(canvas, 24, node.y, node.h, radio, ink,
                                              E72FontFace::Small13, 36);
            titleX = 58;
        }
    }
    const std::string_view rightDate = tree.TextOf(node.text1);
    const std::int32_t titleMaxW = rightDate.empty() ? (276 - titleX) : (175 - titleX);
    E72Renderer::DrawTextVertCentered(canvas, titleX, node.y, node.h, tree.TextOf(node.text0), ink,
                                      E72FontFace::Title16, titleMaxW);
    if (!rightDate.empty())
    {
        E72Renderer::DrawTextVertCentered(canvas, 276, node.y, node.h, rightDate, ink,
                                          E72FontFace::Title16, 112, E72TextAlign::End);
    }
    DrawBatteryWidget(canvas, node.i1, ink, th.isLight);
}

void PaintSoftKeyBar(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const bool darkBar = (node.flags & kFlagDarkBg) != 0U;
    const ColorRgb565 ink = darkBar ? E72Renderer::C565(0xFFFFU) : E72Renderer::C565(th.ink);
    E72Renderer::FillRectAlpha(canvas, node.x, node.y, node.w, node.h,
                               darkBar ? E72Renderer::C565(0x18E3U) : E72Renderer::C565(0x0000U),
                               darkBar ? 255U : (th.isLight ? 24U : 84U));
    E72Renderer::FillRectAlpha(
        canvas, node.x, node.y, node.w, 1,
        th.isLight && !darkBar ? E72Renderer::C565(0x8410U) : E72Renderer::C565(0x0000U), 120U);
    E72Renderer::DrawTextVertCentered(canvas, node.x + 6, node.y, node.h, tree.TextOf(node.text0),
                                      ink, E72FontFace::Soft16, 108);
    const std::string_view mid = tree.TextOf(node.text1);
    if (!mid.empty())
    {
        const std::int32_t cx = (node.i0 != 0) ? (node.x + 206) : (node.x + node.w / 2);
        E72Renderer::DrawTextVertCentered(canvas, cx, node.y, node.h, mid, ink, E72FontFace::Time14,
                                          106, E72TextAlign::Center);
    }
    E72Renderer::DrawTextVertCentered(canvas, node.x + node.w - 6, node.y, node.h,
                                      tree.TextOf(node.text2), ink, E72FontFace::Soft16, 108,
                                      E72TextAlign::End);
}

void PaintAnalogClock(const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const std::int32_t w = (node.w >= 80) ? node.w : 58;
    const std::int32_t h = (node.h >= 80) ? node.h : 57;
    E72Renderer::FillRoundRect(canvas, node.x, node.y, w, h, 4, E72Renderer::C565(0xFFFFU));
    const std::int32_t midH = (h - 2) / 2;
    E72Renderer::FillRoundGradV(canvas, node.x + 1, node.y + 1, w - 2, midH, 3,
                                E72Renderer::C565(0xB576U), E72Renderer::C565(0x52AAU));
    E72Renderer::FillRoundGradV(canvas, node.x + 1, node.y + 1 + midH, w - 2, (h - 2) - midH, 3,
                                E72Renderer::C565(0x4A29U), E72Renderer::C565(0x39C8U));
    const std::int32_t cx = node.x + w / 2;
    const std::int32_t cy = node.y + h / 2;
    const std::int32_t scale = (w >= 80) ? 38 : 24;
    for (std::size_t i = 0U; i < 12U; ++i)
    {
        const std::int32_t sz = ((i % 3U) == 0U) ? ((w >= 80) ? 5 : 4) : 2;
        const std::int32_t tx = (kTickX[i] * scale) / 24;
        const std::int32_t ty = (kTickY[i] * scale) / 24;
        E72Renderer::FillRect(canvas, cx + tx - sz / 2, cy + ty - sz / 2, sz, sz,
                              E72Renderer::C565(0xFFFFU));
    }
    const std::size_t hIdx = static_cast<std::size_t>(node.i0) % 12U;
    const std::size_t mIdx = (static_cast<std::size_t>(node.i1) / 5U) % 12U;
    E72Renderer::DrawLine(canvas, cx, cy, cx + (kTickX[hIdx] * scale) / 48,
                          cy + (kTickY[hIdx] * scale) / 48, E72Renderer::C565(0xFFFFU), 3);
    E72Renderer::DrawLine(canvas, cx, cy, cx + (kTickX[mIdx] * scale * 3) / 96,
                          cy + (kTickY[mIdx] * scale * 3) / 96, E72Renderer::C565(0xFFFFU), 2);
    E72Renderer::FillRoundRect(canvas, cx - 2, cy - 2, 4, 4, 2, E72Renderer::C565(0xFFFFU));
}

} // namespace

void DrawBevelBox(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                  std::int32_t h, std::int32_t radius, ColorRgb565 top, ColorRgb565 bottom,
                  ColorRgb565 border) noexcept
{
    E72Renderer::FillRoundRect(canvas, x, y, w, h, radius, border);
    E72Renderer::FillRoundGradV(canvas, x + 1, y + 1, w - 2, h - 2,
                                std::max<std::int32_t>(radius - 1, 0), top, bottom);
}

const E72ThemePalette& PaletteFor(E72ThemeId id) noexcept
{
    const auto idx =
        std::min<std::size_t>(static_cast<std::size_t>(id), graphics::e72::kE72Themes.size() - 1U);
    return graphics::e72::kE72Themes[idx];
}

void DrawWallpaper(Rgb565Canvas& canvas, E72ThemeId themeId) noexcept
{
    const auto& th = PaletteFor(themeId);
    constexpr std::int32_t kDx = 222 - 64;
    constexpr std::int32_t kDy = -43 - 274;
    constexpr std::int32_t kLenSq = kDx * kDx + kDy * kDy;
    for (std::int32_t y = 0; y < 240; ++y)
    {
        auto row = canvas.MutableRowPixels(static_cast<std::uint16_t>(y));
        const std::int32_t baseDot = (y - 274) * kDy;
        for (std::int32_t x = 0; x < 320; ++x)
        {
            const std::int32_t t =
                std::clamp<std::int32_t>((((x - 64) * kDx + baseDot) * 256) / kLenSq, 0, 256);
            const std::int32_t k = (t <= 184) ? ((t * 256) / 184) : (((t - 184) * 256) / 72);
            const std::uint8_t* a = (t <= 184) ? th.baseRgb : th.metalRgb;
            const std::uint8_t* b = (t <= 184) ? th.metalRgb : th.sheenRgb;
            const std::int32_t g = (((43 * x + 37 * y + 3 * x * y) % 11) - 5) / 3;
            row[static_cast<std::size_t>(x)] = Pack565(a[0] + (((b[0] - a[0]) * k) >> 8) + g,
                                                       a[1] + (((b[1] - a[1]) * k) >> 8) + g,
                                                       a[2] + (((b[2] - a[2]) * k) >> 8) + g);
        }
    }
}

void DrawSelectionCard(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                       std::int32_t h, const E72ThemePalette& theme, std::uint8_t alpha) noexcept
{
    if (w < 6 || h < 6 || alpha == 0U)
    {
        return;
    }
    E72Renderer::FillRoundRect(canvas, x, y, w, h, 4, E72Renderer::C565(theme.rim), alpha);
    E72Renderer::FillRoundRect(canvas, x + 1, y + 1, w - 2, h - 2, 3,
                               E72Renderer::C565(theme.inner), alpha);
    const std::int32_t mid = (h - 4) / 2;
    E72Renderer::FillRoundGradV(canvas, x + 2, y + 2, w - 4, mid, 2, E72Renderer::C565(0xFFFFU),
                                E72Renderer::C565(0xFFDFU), alpha);
    E72Renderer::FillRoundGradV(canvas, x + 2, y + 2 + mid, w - 4, (h - 4) - mid, 2,
                                E72Renderer::C565(0xFFDFU), E72Renderer::C565(theme.bottom), alpha);
}

void DrawDottedLine(Rgb565Canvas& canvas, std::int32_t x0, std::int32_t x1, std::int32_t y,
                    ColorRgb565 color) noexcept
{
    if (y < 0 || y >= canvas.Height())
    {
        return;
    }
    auto row = canvas.MutableRowPixels(static_cast<std::uint16_t>(y));
    const std::int32_t ex = std::min<std::int32_t>(x1, canvas.Width());
    for (std::int32_t x = std::max<std::int32_t>(x0, 0); x < ex; x += 2)
    {
        row[static_cast<std::size_t>(x)] = color.raw();
    }
}

void DrawScrollbar(Rgb565Canvas& canvas, const E72ThemePalette& theme, std::int32_t x,
                   std::int32_t y, std::int32_t h, std::size_t visible, std::size_t total,
                   std::size_t first) noexcept
{
    if (total == 0U || h < 8)
    {
        return;
    }
    E72Renderer::FillRoundRect(canvas, x, y, 6, h, 3, E72Renderer::C565(0xAD55U), 153U);
    const std::size_t vis = std::min(visible, total);
    const std::int32_t th = std::max<std::int32_t>(
        12, static_cast<std::int32_t>((static_cast<std::size_t>(h) * vis) / total));
    const std::size_t maxF = (total > vis) ? (total - vis) : 1U;
    const std::int32_t ty =
        y + static_cast<std::int32_t>((static_cast<std::size_t>(h - th) * std::min(first, maxF)) /
                                      maxF);
    E72Renderer::FillRoundRect(canvas, x, ty, 6, th, 3,
                               theme.isLight ? E72Renderer::C565(0x630DU)
                                             : E72Renderer::C565(0xFFFFU));
}

void PaintChromeNode(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    switch (node.kind)
    {
    case UiNodeKind::StatusHeader:
        PaintStatusHeader(tree, node, canvas);
        break;
    case UiNodeKind::SoftKeyBar:
        PaintSoftKeyBar(tree, node, canvas);
        break;
    case UiNodeKind::Scrollbar:
        DrawScrollbar(canvas, th, node.x, node.y, node.h, static_cast<std::size_t>(node.i0),
                      static_cast<std::size_t>(node.i1), static_cast<std::size_t>(node.i2));
        break;
    case UiNodeKind::DottedDivider:
        DrawDottedLine(canvas, node.x, node.x + node.w, node.y, E72Renderer::C565(th.dots));
        break;
    case UiNodeKind::SelectionCard:
        DrawSelectionCard(canvas, node.x, node.y, node.w, node.h, th, node.alpha);
        break;
    case UiNodeKind::AnalogClock:
        PaintAnalogClock(node, canvas);
        break;
    default:
        PaintMenuNode(tree, node, canvas);
        break;
    }
}

} // namespace gbx::api::user_interface::tree::detail
