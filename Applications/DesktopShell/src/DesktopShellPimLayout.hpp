// Fixed E72 screen coordinates. Only the active application changes the shell header.
#pragma once
#include "gbx/Api/System/TimeZone.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/PocketPim/PimNotebookModel.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views::pim_layout
{
using namespace api::user_interface::tree;
using Model = pocket_pim::PimNotebookModel;
using Text = std::string_view;

inline void Frame(UiBuilder& b, NodeId body, Text title, E72IconId icon = E72IconId::Count) noexcept
{
    auto& tree = b.Tree();
    const auto header = tree.Node(tree.Root()).firstChild;
    if (header != kInvalidNode && tree.Node(header).kind == UiNodeKind::StatusHeader)
    {
        auto& status = tree.Node(header);
        status.fixedH = 21;
        status.text0 = tree.InternText(title);
        if (icon != E72IconId::Count)
        {
            status.flags |= kFlagAccent;
            status.icon = icon;
        }
        tree.Node(body).fixedH = 198;
        tree.Node(body).hMode = UiSizeMode::Fixed;
    }
}

// The host fixtures use weekday keys 1..7. Storage can also carry full YYYYMMDD dates.
struct Week
{
    using DateTime = api::system::CivilDateTime;
    std::int64_t monday;
    explicit Week(const LiveWallClockSnapshot& clock) noexcept
        : monday(DateTime::days_from_civil(clock.year, clock.month, clock.day) -
                 (clock.weekday + 6U) % 7U)
    {
    }
    DateTime Date(unsigned day) const noexcept { return DateTime::civil_from_days(monday + day); }
    int Index(std::uint32_t key) const noexcept
    {
        if (key <= 7U)
        {
            return static_cast<int>(key) - 1;
        }
        const auto year = static_cast<int>(key / 10000U);
        const auto month = static_cast<std::uint8_t>(key / 100U % 100U);
        const auto day = static_cast<std::uint8_t>(key % 100U);
        if (!Model::ValidDay(key))
        {
            return -1;
        }
        return static_cast<int>(DateTime::days_from_civil(year, month, day) - monday);
    }
};

using Hits = std::array<std::size_t, Model::kMaxEvents>;
inline std::size_t Events(const Model& model, const Week& week, int day, Hits& hits) noexcept
{
    std::size_t count = 0;
    for (std::size_t i = 0; i < model.GetEventCount(); ++i)
    {
        const auto event = model.GetEventAt(i);
        if (event && week.Index(event->dayKey) == day)
        {
            hits[count++] = i;
        }
    }
    return count;
}

inline void Contacts(UiBuilder& b, NodeId body, const Model& model,
                     std::span<const std::size_t> hits, std::size_t cursor, Text query) noexcept
{
    const auto first = cursor > 4 ? cursor - 4 : 0;
    for (auto i = first; i < hits.size() && i < first + 5; ++i)
    {
        const auto contact = model.GetContactAt(hits[i]);
        if (!contact)
        {
            continue;
        }
        const auto y = static_cast<std::int16_t>(28 + 30 * (i - first));
        const auto row = b.AddAbsolute(body, UiNodeKind::ListRow, 2, y, 307, 30);
        auto& item = b.Tree().Node(row);
        item.flags |= i == cursor ? kFlagSelected : kFlagNone;
        // Retain selectable ListRow bounds for gesture dispatch. The label owns the baseline.
        const auto label = b.AddAbsolute(row, UiNodeKind::Label, 36, y, 265, 30);
        auto& text = b.Tree().Node(label);
        text.font = E72FontFace::Row17;
        text.flags |= kFlagAccent;
        if (i == cursor)
        {
            text.flags |= kFlagSelected;
        }
        b.SetTexts(label, contact->name.view());
    }
    auto& bar = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 311, 27, 6, 152));
    bar.i0 = 5;
    bar.i1 = static_cast<int>(std::max<std::size_t>(5, hits.size()));
    bar.i2 = static_cast<int>(first);
    const auto search = b.AddAbsolute(body, UiNodeKind::SearchBar, 0, 189, 320, 30);
    b.SetTexts(search, query);
    auto& input = b.Tree().Node(search);
    input.flags |= kFlagAccent;
    if (!hits.empty())
    {
        const auto y = 28 + 30 * static_cast<int>(cursor - first);
        auto& avatar = b.Tree().Node(
            b.AddAbsolute(body, UiNodeKind::Icon, 262, y >= 118 ? y - 51 : y + 32, 50, 51));
        avatar.icon = E72IconId::Contacts;
        avatar.flags |= kFlagExpanded;
    }
}

inline void WeekNumbers(UiBuilder& b, NodeId body, const Week& week, unsigned day) noexcept
{
    const auto first =
        week.monday - 7 * std::max(0, (week.Date(day).day + 5 - static_cast<int>(day)) / 7);
    for (int i = 0; i < 6; ++i)
    {
        // ISO weeks belong to the year of their Thursday.
        const auto thursday = Week::DateTime::civil_from_days(first + 7 * i + 3);
        std::array<char, 4> buffer{};
        const auto label = b.AddAbsolute(body, UiNodeKind::Label, 0, 43 + i * 29, 21, 29);
        auto& text = b.Tree().Node(label);
        text.font = E72FontFace::Small13;
        text.flags |= kFlagDarkBg;
        text.align = E72TextAlign::Center;
        b.SetTexts(
            label,
            foundation::BufferWriter{buffer}.write_u64((thursday.yearday - 1) / 7 + 1).view());
    }
}

inline CalendarEventItem Block(const pocket_pim::CalendarEvent& event, unsigned day, unsigned start,
                               Text title) noexcept
{
    // Store the clipped pixel extent, so non-round minutes retain their exact position.
    const int offset = static_cast<int>(event.startMinute) - static_cast<int>(start) * 60;
    const int y = std::clamp(offset * 34 / 60, 0, 198);
    const int end = std::clamp((offset + event.durationMinutes) * 34 / 60, 0, 198);
    const int height =
        offset < 198 * 60 / 34 && offset + event.durationMinutes > 0 ? std::max(1, end - y) : 0;
    return {static_cast<std::uint8_t>(y), static_cast<std::uint8_t>(height), 0x4BF6, title,
            static_cast<std::uint8_t>(day)};
}

inline void Calendar(UiBuilder& b, NodeId body, const Model& model, const Week& week, unsigned day,
                     std::span<const std::size_t> hits, std::size_t cursor, std::uint8_t mode,
                     unsigned hour) noexcept
{
    auto& sc = SharedScratch();
    auto& overlay = sc.calOverlay;
    overlay = {.weekMode = mode, .activeDay = static_cast<std::uint8_t>(day)};
    auto& grid = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::CalendarGrid, 0, 21, 320, 198));
    grid.userData = &overlay;
    const auto date = week.Date(day);
    grid.i1 = date.day;
    grid.i2 = Week::DateTime::days_in_month(date.year, date.month);
    if (mode == 3)
    {
        WeekNumbers(b, body, week, day);
    }
    if (!hits.empty())
    {
        const auto current = model.GetEventAt(hits[cursor]);
        if (current)
        {
            const unsigned selected = current->startMinute / 60;
            hour = selected < 6 || selected > 10 ? selected : std::clamp(hour, 6U, 10U);
        }
    }
    const unsigned start =
        hour >= 6 && hour <= 10 ? 6 : std::clamp<int>(static_cast<int>(hour) - 3, 0, 19);
    const std::size_t visible = mode == 3 ? 4 : 8;
    const auto first = cursor >= visible ? cursor + 1 - visible : 0;
    // Reserve the first slots for the selected day, even in a busy week.
    for (std::size_t i = first; i < hits.size() && i < first + visible; ++i)
    {
        const auto event = model.GetEventAt(hits[i]);
        if (!event)
        {
            continue;
        }
        if (i == cursor)
        {
            grid.i0 = overlay.eventCount;
        }
        auto& line = sc.lines[overlay.eventCount];
        std::array<char, 64> buf{};
        const unsigned h = event->startMinute / 60, m = event->startMinute % 60;
        (void)line.assign(foundation::BufferWriter{buf}
                              .write(h < 10 ? "0" : "")
                              .write_u64(h)
                              .write(m < 10 ? ":0" : ":")
                              .write_u64(m)
                              .write(" ")
                              .write(event->title.view())
                              .view());
        auto& item = overlay.events[overlay.eventCount++];
        item = Block(*event, day, start, line.view());
    }
    if (mode <= 1)
    {
        grid.i1 = std::clamp<unsigned>(hour, 0, 23);
        grid.i2 = static_cast<int>(start);
    }
    if (mode != 1)
    {
        return;
    }
    for (std::size_t i = 0; i < model.GetEventCount() && overlay.eventCount < overlay.events.size();
         ++i)
    {
        const auto event = model.GetEventAt(i);
        const int d = event ? week.Index(event->dayKey) : -1;
        if (d >= 0 && d < 7 && d != static_cast<int>(day))
        {
            overlay.events[overlay.eventCount++] = Block(*event, d, start, {});
        }
    }
}
} // namespace gbx::apps::desktop_shell::views::pim_layout
