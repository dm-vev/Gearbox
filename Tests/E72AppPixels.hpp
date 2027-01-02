// RGB565 assertions for the E72 shell's application views.
#pragma once
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include <algorithm>
#include <array>

namespace e72_pixels
{
using namespace gbx::api::user_interface::tree;
using gbx::api::graphics::Rectangle;
using gbx::api::graphics::Rgb565Canvas;
using Frame = std::array<std::uint16_t, 320 * 240>;
using K = UiNodeKind;
constexpr std::uint16_t kSentinel = 0x1234;

inline NodeId Find(const UiTree& tree, K kind)
{
    for (NodeId i = 0; i < tree.NodeCount(); ++i)
    {
        if (tree.Node(i).kind == kind)
            return i;
    }
    return kInvalidNode;
}

inline bool ReadableTabs(const UiNode& n, const Frame& frame)
{
    const auto* tabs = static_cast<const TabStripData*>(n.userData);
    if (!tabs || tabs->count < 2 || tabs->count > tabs->labels.size() ||
        tabs->active >= tabs->count)
        return false;
    const int w = n.w / tabs->count;
    for (unsigned i = 0; i < tabs->count; ++i)
    {
        const bool active = i == tabs->active;
        const int x = n.x + static_cast<int>(i) * w;
        unsigned ink{};
        for (int y = n.y + 3; y < n.y + n.h - 3; ++y)
        {
            for (int col = x + 3; col < x + w - 3; ++col)
            {
                const int green = (frame[y * 320 + col] >> 5) & 63;
                ink += (active || detail::PaletteFor(n.theme).isLight) ? green < 24 : green > 40;
            }
        }
        if (ink <= 5 || (active && frame[(n.y + 3) * 320 + x + 4] < 0xE000))
            return false;
    }
    return true;
}

// Check the complete glyph mask against the paper before accepting a clipped render.
inline bool ReaderText(const UiTree& tree, const Frame& frame, Frame& scratch)
{
    using R = gbx::api::graphics::e72::E72Renderer;
    Rgb565Canvas canvas{scratch, 320, 240};
    bool seen = false;
    for (NodeId id = 0; id < tree.NodeCount(); ++id)
    {
        const auto& n = tree.Node(id);
        const auto text = tree.TextOf(n.text0);
        if (n.kind != K::Label || n.font != E72FontFace::Title16 || text.empty())
            continue;
        if (n.h < R::LineHeight(n.font) || n.y < 0 || n.y + n.h > 240 || n.x < 0 || n.w <= 0 ||
            n.x + n.w > 320)
            return false;
        scratch.fill(detail::PaletteFor(n.theme).paper);
        R::DrawTextVertCentered(canvas, n.x, n.y, n.h, text, R::C565(0), n.font, n.w);
        for (int y = n.y; y < n.y + n.h; ++y)
        {
            const int start = 320 * y + n.x;
            if (!std::equal(scratch.begin() + start, scratch.begin() + start + n.w,
                            frame.begin() + start))
                return false;
        }
        seen = true;
    }
    return seen;
}

inline bool SmsIcon(const Frame& frame, const Frame& wallpaper, Frame& scratch)
{
    using namespace gbx::api::graphics::e72;
    scratch = wallpaper;
    Rgb565Canvas canvas{scratch, 320, 240};
    E72Renderer::FillRectAlpha(canvas, 0, 0, 320, 21, E72Renderer::C565(0xFFFF), 8);
    E72Renderer::DrawIcon(canvas, E72IconId::Messaging, E72IconSize::S16, 32, 2);
    for (int y = 0; y < 21; ++y)
    {
        const int start = y * 320 + 32;
        if (!std::equal(scratch.begin() + start, scratch.begin() + start + 20,
                        frame.begin() + start))
            return false;
    }
    return true;
}

inline bool MatchesDamage(const UiTree& tree, const Frame& full, Frame& scratch, Rectangle band)
{
    scratch.fill(kSentinel);
    Rgb565Canvas canvas{scratch, 320, 240};
    UiRenderPipeline::RenderRegion(tree, canvas, band);
    for (int y = 0; y < 240; ++y)
    {
        for (int x = 0; x < 320; ++x)
        {
            const int i = y * 320 + x;
            const bool dirty =
                x >= band.left() && x < band.right() && y >= band.top() && y < band.bottom();
            if (scratch[i] != (dirty ? full[i] : kSentinel))
                return false;
        }
    }
    return true;
}

// A later opaque sibling can hide an overdraw on full paints. Paint the widget
// alone with the entire canvas exposed, so either edge of its box can fail.
inline bool Contained(const UiTree& tree, NodeId id, Frame& scratch)
{
    UiTree single = tree;
    single.SetRoot(id);
    auto& n = single.Node(id);
    if (n.x < 0 || n.y < 0 || n.w < 0 || n.h < 0 || n.x + n.w > 320 || n.y + n.h > 240)
        return false;
    n.firstChild = kInvalidNode;
    scratch.fill(kSentinel);
    Rgb565Canvas canvas{scratch, 320, 240};
    UiRenderPipeline::Render(single, canvas);
    for (int y = 0; y < 240; ++y)
    {
        const auto row = scratch.begin() + y * 320;
        const auto outside = [](auto p) { return p != kSentinel; };
        if (y < n.y || y >= n.y + n.h)
        {
            if (std::any_of(row, row + 320, outside))
                return false;
        }
        else if (std::any_of(row, row + n.x, outside) ||
                 std::any_of(row + n.x + n.w, row + 320, outside))
            return false;
    }
    return true;
}

inline int Ink(const Frame& frame, Rectangle box, std::uint16_t color)
{
    int count{};
    for (int y = box.top(); y < box.bottom(); ++y)
    {
        const auto row = frame.begin() + y * 320;
        count += static_cast<int>(std::count(row + box.left(), row + box.right(), color));
    }
    return count;
}

inline bool MeshStatus(const UiTree& tree, const Frame& frame, std::string_view expected)
{
    const auto tabs = Find(tree, K::TabStrip), status = Find(tree, K::InfoRow);
    if (tabs == kInvalidNode || status == kInvalidNode)
        return false;
    const auto& strip = tree.Node(tabs);
    const auto& row = tree.Node(status);
    if (row.y < strip.y + strip.h || row.y < 0 || row.y + row.h > 240 || row.h < 3 || row.x < 0 ||
        row.x + row.w > 320 || row.w <= 126 || tree.TextOf(row.text1) != expected)
        return false;
    // Sample the glyphs below the live tabs, excluding the dotted row separator.
    const int top = row.y + 1, bottom = row.y + row.h - 1;
    const auto protocol = Rectangle::from_ltrb(row.x + 8, top, row.x + 108, bottom);
    const auto message = Rectangle::from_ltrb(row.x + 120, top, row.x + row.w - 6, bottom);
    const auto& palette = detail::PaletteFor(row.theme);
    return Ink(frame, protocol, palette.dots) > 20 && Ink(frame, message, palette.ink) > 20;
}

// The storage card changes from a theme gradient to a light surface on focus.
// Check the title and usage separately so a visible rim cannot mask lost text.
inline bool StorageLabels(const UiTree& tree, const Frame& frame)
{
    unsigned cards{};
    for (NodeId i = 0; i < tree.NodeCount(); ++i)
    {
        const auto& n = tree.Node(i);
        if (n.kind != K::ProgressBar || !(n.flags & kFlagExpanded))
            continue;
        if (n.x < 0 || n.y < 0 || n.x + n.w > 320 || n.y + n.h > 240 || n.w < 32 || n.h < 34)
            return false;
        const auto& palette = detail::PaletteFor(n.theme);
        const auto ink = (n.flags & kFlagSelected) ? palette.selected : palette.ink;
        const int middle = n.x + n.w / 2;
        const auto title = Rectangle::from_ltrb(n.x + 12, n.y + 2, middle, n.y + 19);
        const auto usage = Rectangle::from_ltrb(middle, n.y + 2, n.x + n.w - 12, n.y + 19);
        if (Ink(frame, title, ink) < 20 || Ink(frame, usage, ink) < 20)
            return false;
        ++cards;
    }
    return cards == 2;
}

inline bool HasFocus(const UiTree& tree, const Frame& frame, K kind, int expected = -1)
{
    int selected{}, index{};
    for (NodeId i = 0; i < tree.NodeCount(); ++i)
    {
        const auto& n = tree.Node(i);
        if (n.kind != kind)
            continue;
        if (n.flags & kFlagSelected)
        {
            const auto& palette = detail::PaletteFor(n.theme);
            const int at = n.y * 320 + n.x + n.w / 2;
            if ((expected >= 0 && expected != index) || n.y < 0 || n.y >= 239 || n.x < 0 ||
                n.w < 8 || n.x + n.w > 320 || frame[at] != palette.rim ||
                frame[at + 320] != palette.inner)
                return false;
            ++selected;
        }
        ++index;
    }
    return selected == 1;
}
} // namespace e72_pixels
