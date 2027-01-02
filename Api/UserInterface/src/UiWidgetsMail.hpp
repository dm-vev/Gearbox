// Fixed E72 inbox and editor geometry. All text comes from the UI tree.
#pragma once
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"
#include <algorithm>

namespace gbx::api::user_interface::tree::detail::mail
{
using R = graphics::e72::E72Renderer;
using F = E72FontFace;
using Canvas = graphics::Rgb565Canvas;
using Text = std::string_view;

inline void Filter(const UiTree& tree, const UiNode& node, Canvas& canvas) noexcept
{
    const auto ink = R::C565(0);
    if (node.flags & kFlagExpanded)
    {
        const int y = node.y;
        R::FillRect(canvas, 25, y, 192, 32, R::C565(0xFFDF));
        R::FillRect(canvas, 25, y, 1, 32, ink);
        R::FillRect(canvas, 216, y, 1, 32, ink);
        if (node.flags & kFlagSelected)
        {
            DrawBevelBox(canvas, 25, y, 192, 25, 2, R::C565(0xEF5D), R::C565(0xCE59), ink);
        }
        R::DrawIcon(canvas, E72IconId::Email, E72IconSize::S16, 30, y + 5);
        R::DrawText(canvas, 50, y + 19, tree.TextOf(node.text0), ink, F::Title16, 161);
        return;
    }
    R::FillRoundGradV(canvas, 0, 21, 320, 27, 0, R::C565(0x5ACA), R::C565(0x2124));
    R::DrawIcon(canvas, E72IconId::Email, E72IconSize::S22, 1, 23);
    for (int x : {25, 165})
    {
        DrawBevelBox(canvas, x, 24, 130, 20, 2, R::C565(0xFFFF), R::C565(0xFFDF), ink);
        R::DrawText(canvas, x + 4, 40, tree.TextOf(x == 25 ? node.text0 : node.text1), ink,
                    F::Title16, 108);
        for (int i = 0; i < 5; ++i)
        {
            R::FillRect(canvas, x + 115 + i, 32 + i, 9 - 2 * i, 1, ink);
        }
    }
    R::StrokeRoundRect(canvas, 300, 28, 15, 15, 7, R::C565(0xFFFF));
}

inline void Group(const UiTree& tree, const UiNode& node, Canvas& canvas) noexcept
{
    const int y = node.y;
    const auto ink = R::C565(0);
    if (node.flags & kFlagSelected)
    {
        R::FillRoundGradV(canvas, 0, y, 311, 23, 0, R::C565(0xEF5D), R::C565(0xBD97));
    }
    else
    {
        R::FillRect(canvas, 0, y, 311, 23, R::C565(0xDEFC));
    }
    R::FillRect(canvas, 0, y + 22, 311, 1, R::C565(0x9492));
    R::StrokeRoundRect(canvas, 6, y + 6, 10, 10, 1, ink);
    R::FillRect(canvas, 8, y + 10, 6, 1, ink);
    R::DrawText(canvas, 21, y + 17, tree.TextOf(node.text0), ink, F::Title16, 288);
}

inline void Item(const UiTree& tree, const UiNode& node, Canvas& canvas) noexcept
{
    const int y = node.y;
    const bool unread = (node.i0 == 0 || node.i0 == 3), attach = node.flags & kFlagActive;
    if (node.flags & kFlagSelected)
    {
        DrawSelectionCard(canvas, 0, y, 311, 46, PaletteFor(node.theme));
    }
    const auto ink = R::C565(0);
    R::DrawIcon(canvas, unread ? E72IconId::Messaging : E72IconId::Email, E72IconSize::S16, 3,
                y + 4);
    if (node.i0 >= 2)
    {
        R::DrawText(canvas, 6, y + 39, "*", ink, F::Bold14);
    }
    R::DrawText(canvas, 21, y + 17, tree.TextOf(node.text0), ink, unread ? F::Bold14 : F::Title16,
                204);
    R::DrawTextRight(canvas, 308, y + 17, tree.TextOf(node.text1), ink, F::Title16, 81);
    R::DrawText(canvas, 21, y + 40, tree.TextOf(node.text2), R::C565(0x4208), F::Title16,
                attach ? 260 : 285);
    if (attach)
    {
        DrawPaperclipGlyph(canvas, 289, y + 23);
    }
    R::FillRect(canvas, 0, y + 45, 311, 1, R::C565(0xAD55));
}

inline void Row(const UiTree& tree, const UiNode& node, Canvas& canvas) noexcept
{
    const auto clip = canvas.ClipRect();
    canvas.SetClipRect(clip.intersection(graphics::Rectangle{0, 48, 311, 171}));
    if (node.kind == UiNodeKind::MailItemRow)
    {
        Item(tree, node, canvas);
    }
    else
    {
        Group(tree, node, canvas);
    }
    canvas.SetClipRect(clip);
}

inline void WriteLines(Canvas& canvas, Text text, int x, int y, int width, int count,
                       graphics::ColorRgb565 ink, bool cursor) noexcept
{
    std::array<Text, 6> lines{};
    int last = 0;
    while (!text.empty())
    {
        std::size_t length = 1;
        while (length < text.size() &&
               R::MeasureText(text.substr(0, length + 1), F::Title16) < width)
        {
            ++length;
        }
        if (length < text.size())
        {
            const auto space = text.substr(0, length).rfind(' ');
            if (space != Text::npos)
            {
                length = space + 1;
            }
        }
        // Keep a multibyte glyph together at the wrap boundary.
        while (length < text.size() && (static_cast<unsigned char>(text[length]) & 0xC0) == 0x80)
        {
            ++length;
        }
        lines[last % count] = text.substr(0, length);
        text.remove_prefix(length);
        last += !text.empty();
    }
    for (int i = std::max(0, last - count + 1); i <= last; ++i, y += 24)
    {
        const auto line = lines[i % count];
        R::DrawText(canvas, x, y, line, ink, F::Title16, width);
        if (cursor && i == last)
        {
            R::FillRect(
                canvas,
                x + std::min<int>(width - 1, static_cast<int>(R::MeasureText(line, F::Title16))),
                y - 15, 1, 19, ink);
        }
    }
}

inline void Sms(const UiTree& tree, const UiNode& node, Canvas& canvas) noexcept
{
    const auto& theme = PaletteFor(node.theme);
    const auto ink = R::C565(theme.ink);
    R::DrawText(canvas, 1, 45, "To:", ink, F::Title16, 52);
    WriteLines(canvas, tree.TextOf(node.text0), 56, 45, 250, 1, ink, !(node.flags & kFlagSelected));
    for (int y = 98; y <= 218; y += 24)
    {
        R::FillRect(canvas, 3, y, 304, 1, ink);
    }
    WriteLines(canvas, tree.TextOf(node.text1), 1, 94, 305, 6, ink, node.flags & kFlagSelected);
    DrawScrollbar(canvas, theme, 311, 27, 189, 6, 6, 0);
}

inline void Editor(const UiTree& tree, const UiNode& node, Canvas& canvas) noexcept
{
    const auto ink = R::C565(0);
    const bool selected = node.flags & kFlagSelected;
    const auto value = tree.TextOf(node.text0);
    if (node.flags & kFlagExpanded)
    {
        R::FillRect(canvas, 35, node.y, 257, 23, R::C565(0xFFFF));
        R::StrokeRoundRect(canvas, 35, node.y, 257, 23, 0, R::C565(0x7BEF));
        R::FillRect(canvas, 36, node.y + 1, 255, 22,
                    selected ? graphics::ColorRgb565::from_hex(0x06C7CB) : R::C565(0xFFFF));
        R::DrawText(canvas, 39, node.y + 18, value, ink, F::Title16, 248);
    }
    else if (node.i0 == 3)
    {
        WriteLines(canvas, value, 3, node.y + 14, 306, node.h > 60 ? 3 : 2, ink, selected);
    }
    else
    {
        if (node.i0 == 0)
        {
            R::FillRect(canvas, 0, 21, 312, 166, R::C565(0xEF5D));
        }
        R::DrawText(canvas, 2, node.y + 18, tree.TextOf(node.text1), ink, F::Title16, 290);
        DrawBevelBox(canvas, 35, node.y + 23, 257, 26, 1, R::C565(0xFFFF), R::C565(0xFFDF),
                     selected ? ink : R::C565(0xCE59));
        WriteLines(canvas, value, 37, node.y + 43, 252, 1, ink, selected);
    }
}
} // namespace gbx::api::user_interface::tree::detail::mail
