// E72 fixed-resolution calendar, contact and search painters.
#pragma once
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"
#include "gbx/Foundation/Format.hpp"
#include <algorithm>
#include <array>

namespace gbx::api::user_interface::tree::detail::organizer
{
using R = graphics::e72::E72Renderer;
using F = E72FontFace;
using Canvas = graphics::Rgb565Canvas;
using Text = std::string_view;

inline void Contact(const UiTree& tree, const UiNode& node, Canvas& canvas) noexcept
{
    const bool selected = node.flags & kFlagSelected;
    const auto& palette = PaletteFor(node.theme);
    const auto ink = R::C565(selected ? palette.selected : palette.ink);
    R::DrawText(canvas, node.x, node.y + 23, tree.TextOf(node.text0), ink, F::Row17, 222);
    if (selected)
    {
        for (int i = 0; i < 6; ++i)
        {
            R::FillRect(canvas, 294 + i, node.y + 10 + i, 2, 12 - i * 2, ink);
        }
    }
}

inline void Avatar(const UiNode& node, Canvas& canvas) noexcept
{
    DrawBevelBox(canvas, node.x, node.y, 50, 51, 2, R::C565(0xFFDF), R::C565(0xCE59),
                 R::C565(0x4208));
    R::DrawIcon(canvas, E72IconId::Contacts, E72IconSize::S44, node.x + 3, node.y + 3);
}

inline void Search(const UiTree& tree, const UiNode& node, Canvas& canvas) noexcept
{
    const auto ink = R::C565(0);
    R::FillRect(canvas, 0, 189, 320, 30, R::C565(0xFFFF));
    R::StrokeRoundRect(canvas, 26, 190, 239, 27, 1, R::C565(0x630C));
    R::DrawIconScaled(canvas, E72IconId::SearchGlass, E72IconSize::S24, 19, 204, 277);
    const auto query = tree.TextOf(node.text0);
    const int end = R::DrawText(canvas, 39, 210, query, ink, F::Title16, 222);
    R::FillRect(canvas, std::min(262, 39 + end), 194, 1, 19, ink);
    R::DrawTextCentered(canvas, 296, 210, "Abc", ink, F::Small13, 39);
}

inline void Agenda(const UiNode& node, const CalendarOverlayData& data, Canvas& canvas) noexcept
{
    const auto& palette = PaletteFor(node.theme);
    R::FillRect(canvas, 0, 21, 320, 198, R::C565(0xEF5D));
    for (int i = 0; i < data.eventCount; ++i)
    {
        const int y = 21 + i * 22;
        if (i == node.i0)
        {
            DrawSelectionCard(canvas, 0, y, 320, 22, palette);
        }
        R::DrawText(canvas, 3, y + 17, data.events[i].title, R::C565(0), F::Title16, 314);
    }
}

inline void Month(const UiNode& node, const CalendarOverlayData& data, Canvas& canvas) noexcept
{
    const auto ink = R::C565(0);
    const int first = (data.activeDay + 36 - node.i1) % 7;
    constexpr int rows[]{43, 72, 102, 131, 160, 190, 219};
    constexpr Text days[]{"M", "T", "W", "T", "F", "S", "S"};
    R::FillRect(canvas, 0, 21, 320, 198, R::C565(0xFFFF));
    R::FillRect(canvas, 132, 21, 44, 198, R::C565(0xDEDB));
    for (int i = 0; i < 7; ++i)
    {
        R::DrawTextCentered(canvas, 33 + 22 * i, 37, days[i], ink, F::Title16, 20);
        R::FillRect(canvas, 22 + i * 22, 43, 1, 176, R::C565(0xC638));
        R::FillRect(canvas, 22, rows[i] - 1, 154, 1, R::C565(0xC638));
    }
    for (int d = 1; d <= node.i2; ++d)
    {
        const int i = first + d - 1, x = 22 + (i % 7) * 22, y = rows[i / 7];
        if (d == node.i1)
        {
            DrawSelectionCard(canvas, x, y, 22, rows[i / 7 + 1] - y, PaletteFor(node.theme));
        }
        std::array<char, 4> buf{};
        R::DrawTextCentered(canvas, x + 11, y + 20,
                            foundation::BufferWriter{buf}.write_u64(d).view(), ink, F::Small13, 21);
    }
    for (int i = 0; i < std::min<int>(4, data.eventCount); ++i)
    {
        const auto text = data.events[i].title;
        const int y = 43 + i * 43;
        R::FillRect(canvas, 180, y, 136, 42, R::C565(i == node.i0 ? 0xCE59 : 0xEF5D));
        R::DrawText(canvas, 183, y + 17, text.substr(0, 5), ink, F::Title16, 130);
        R::DrawText(canvas, 183, y + 35, text.substr(std::min<std::size_t>(6, text.size())), ink,
                    F::Small13, 130);
    }
}

inline void Hours(Canvas& canvas, int top, int start) noexcept
{
    R::FillRect(canvas, 0, top, 38, 219 - top, R::C565(0xEF7D));
    R::FillRect(canvas, 38, top, 1, 219 - top, R::C565(0x8410));
    for (int y = top, h = start; y < 219; y += 34, ++h)
    {
        std::array<char, 10> buf{};
        const auto label = foundation::BufferWriter{buf}
                               .write_u64(h % 12 ? h % 12 : 12)
                               .write(h < 12 ? " am" : " pm")
                               .view();
        R::DrawTextRight(canvas, 36, y + 14, label, R::C565(0), F::Small13, 36);
        R::FillRect(canvas, 0, y + 33, 320, 1, R::C565(0x8410));
    }
}

inline int Column(int day, int active) noexcept
{
    constexpr int edges[]{38, 66, 93, 121, 150, 178, 206, 233};
    return edges[day] + (day > active ? 82 : 0);
}

inline void Week(Canvas& canvas, const CalendarOverlayData& data) noexcept
{
    constexpr Text days[]{"M", "T", "W", "T", "F", "S", "S"};
    constexpr Text names[]{"Monday", "Tuesday",  "Wednesday", "Thursday",
                           "Friday", "Saturday", "Sunday"};
    R::FillRect(canvas, 0, 21, 320, 19, R::C565(0xEF5D));
    for (int i = 0; i <= 7; ++i)
    {
        const int x = Column(i, data.activeDay);
        R::FillRect(canvas, x, 40, 1, 179, R::C565(0x8410));
        if (i == data.activeDay)
        {
            const int width = Column(i + 1, data.activeDay) - x;
            R::FillRect(canvas, x, 23, width, 196, R::C565(0));
            R::FillRect(canvas, x + 4, 41, width - 8, 178, R::C565(0xFFFF));
            R::DrawTextCentered(canvas, x + width / 2, 37, names[i], R::C565(0xFFFF), F::Title16,
                                width - 6);
        }
        else if (i < 7)
        {
            R::DrawTextCentered(canvas, x + 14, 37, days[i], R::C565(0), F::Title16, 26);
        }
    }
}

inline void Schedule(const UiNode& node, const CalendarOverlayData& data, Canvas& canvas) noexcept
{
    const bool week = data.weekMode == 1;
    const int top = week ? 40 : 21;
    const int hour = node.i1;
    const int start = node.i2;
    R::FillRect(canvas, 0, 21, 320, 198, R::C565(0xFFFF));
    Hours(canvas, top, start);
    if (week)
    {
        Week(canvas, data);
    }
    else
    {
        DrawBevelBox(canvas, 41, top + 1 + 34 * (hour - start), 276, 32, 1, R::C565(0xFFDF),
                     R::C565(0xC5F8), R::C565(0x39C7));
    }
    for (int i = 0; i < data.eventCount; ++i)
    {
        const auto& event = data.events[i];
        const int y = top + event.slot;
        const int h = std::max(1, event.span - 1);
        if (event.span == 0 || y >= 219 || event.day >= 7)
        {
            continue;
        }
        const int x = week ? Column(event.day, data.activeDay) + 4 : 41;
        const int w = week ? Column(event.day + 1, data.activeDay) - x - 4 : 257;
        R::FillRect(canvas, x, y, w, h, R::C565(event.color565));
        if (!week && h >= 14 && event.title.size() >= 6)
        {
            R::DrawTextCentered(canvas, 169, y + 14, event.title.substr(6), R::C565(0xFFFF),
                                F::Small13, w - 6);
        }
    }
    if (week && node.i0 < data.eventCount && data.events[node.i0].day == data.activeDay)
    {
        const auto text = data.events[node.i0].title;
        R::FillRect(canvas, 10, 79, 300, 52, R::C565(0x4BF6));
        R::StrokeRoundRect(canvas, 10, 79, 300, 52, 1, R::C565(0x2129));
        R::DrawText(canvas, 15, 101, text.substr(0, 5), R::C565(0xFFFF), F::Title16, 290);
        R::DrawText(canvas, 15, 122, text.substr(std::min<std::size_t>(6, text.size())),
                    R::C565(0xFFFF), F::Title16, 290);
    }
}

inline void Calendar(const UiNode& node, Canvas& canvas) noexcept
{
    const auto& data = *static_cast<const CalendarOverlayData*>(node.userData);
    if (data.activeDay >= 7 || data.eventCount > data.events.size() || node.i0 < 0)
    {
        return;
    }
    const auto clip = canvas.ClipRect();
    canvas.SetClipRect(clip.intersection(graphics::Rectangle{0, 21, 320, 198}));
    if (data.weekMode == 2)
    {
        Agenda(node, data, canvas);
    }
    else if (data.weekMode == 3)
    {
        Month(node, data, canvas);
    }
    else
    {
        Schedule(node, data, canvas);
    }
    canvas.SetClipRect(clip);
}
} // namespace gbx::api::user_interface::tree::detail::organizer
