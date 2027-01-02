// Gearbox6 OS — civil-date calendar navigation and appointment editing.
#include "DesktopShellPimState.hpp"
#include "gbx/Api/UserInterface/UiCalendarLayout.hpp"

namespace gbx::apps::desktop_shell::views
{
std::string_view FormatWeekDayDate(const LiveWallClockSnapshot&, std::uint8_t,
                                   std::span<char, 28>) noexcept;
namespace pim
{
namespace
{
LiveWallClockSnapshot Clock(std::int64_t day) noexcept
{
    const auto date = Date::civil_from_days(day);
    LiveWallClockSnapshot clock{};
    clock.year = static_cast<std::uint16_t>(date.year);
    clock.month = date.month;
    clock.day = date.day;
    clock.weekday = date.weekday;
    return clock;
}

std::uint8_t Weekday(std::int64_t day) noexcept
{
    return static_cast<std::uint8_t>((Date::weekday_from_days(day) + 6U) % 7U);
}

Text Time(std::span<char> buffer, unsigned minutes) noexcept
{
    return foundation::BufferWriter{buffer}
        .write(minutes < 600 ? "0" : "")
        .write_u64(minutes / 60)
        .write(minutes % 60 < 10 ? ":0" : ":")
        .write_u64(minutes % 60)
        .view();
}

bool ParseTime(Text text, std::uint16_t& minute) noexcept
{
    const bool colon = text.size() == 5 && text[2] == ':';
    if (!colon && text.size() != 4)
    {
        return false;
    }
    unsigned h{}, m{};
    if (!pocket_pim::codec::Number(text.substr(0, 2), h, 23) ||
        !pocket_pim::codec::Number(text.substr(text.size() - 2), m, 59))
    {
        return false;
    }
    minute = static_cast<std::uint16_t>(h * 60 + m);
    return true;
}
} // namespace

std::size_t Events(const State& st, Hits& hits) noexcept
{
    const auto clock = Clock(st.selectedDay);
    const auto n =
        pim_layout::Events(st.model, pim_layout::Week{clock}, Weekday(st.selectedDay), hits);
    std::sort(hits.begin(), hits.begin() + static_cast<std::ptrdiff_t>(n),
              [&](std::size_t a, std::size_t b)
              {
                  const auto x = st.model.GetEventAt(a)->startMinute;
                  const auto y = st.model.GetEventAt(b)->startMinute;
                  return x == y ? a < b : x < y;
              });
    return n;
}

bool Navigate(State& st, Key key, char ch) noexcept
{
    if (key == Key::Left || key == Key::Right || ch == '+' || ch == '-')
    {
        const int delta = ch == '+' ? 7 : ch == '-' ? -7 : key == Key::Left ? -1 : 1;
        const auto next = st.selectedDay + delta;
        if (Model::ValidDay(DayKey(Date::civil_from_days(next))))
        {
            st.selectedDay = next;
            st.Cursor() = 0;
        }
        return true;
    }
    if (ch == 'd' || ch == 'w' || ch == 'a' || ch == 'm')
    {
        const std::uint8_t mode = ch == 'w' ? 1 : ch == 'a' ? 2 : ch == 'm' ? 3 : 0;
        st.mode = st.mode == mode ? 0 : mode;
        return true;
    }
    return false;
}

void EventForm(State& st, std::size_t index) noexcept
{
    const auto e = st.model.GetEventAt(index).value_or(pocket_pim::CalendarEvent{});
    st.editingId = e.id;
    st.count = 6;
    std::array<char, 8> time{};
    auto& f = st.fields;
    f[0].Set("Title", e.title.view(), e.title.capacity());
    f[1].Number("YYYYMMDD", DayKey(Date::civil_from_days(st.selectedDay)), 8);
    f[2].Set("HH:MM", Time(time, e.id ? e.startMinute : 540), 5);
    f[2].replace = true;
    f[3].Number("Minutes", e.durationMinutes, 5);
    f[4].Set("Category", e.category.view(), e.category.capacity());
    f[5].Set("Notes", e.notes.view(), e.notes.capacity(), true);
}

void SaveEvent(DesktopShell& sh, State& st) noexcept
{
    const auto& f = st.fields;
    pocket_pim::CalendarEvent e{};
    e.id = st.editingId;
    using pocket_pim::codec::Number;
    if (!Number(f[1].Value(), e.dayKey) || !Model::ValidDay(e.dayKey))
    {
        st.notice = "Invalid date · YYYYMMDD";
        return;
    }
    if (!ParseTime(f[2].Value(), e.startMinute) ||
        !Number(f[3].Value(), e.durationMinutes, UINT16_MAX) || !e.durationMinutes)
    {
        st.notice = "Check time and duration";
        return;
    }
    if (!e.title.assign(f[0].Value()) || !e.category.assign(f[4].Value()) ||
        !e.notes.assign(f[5].Value()))
    {
        st.notice = "Event field too long";
        return;
    }
    st.pending = st.model;
    const auto status =
        e.id ? st.pending.UpdateEvent(e)
             : Created(st.pending.AddEvent(e.dayKey, e.startMinute, e.durationMinutes,
                                           e.title.view(), e.category.view(), e.notes.view()));
    if (!st.Publish(sh, status))
    {
        return;
    }
    st.selectedDay = Date::days_from_civil(static_cast<int>(e.dayKey / 10000),
                                           static_cast<std::uint8_t>(e.dayKey / 100 % 100),
                                           static_cast<std::uint8_t>(e.dayKey % 100));
    Hits hits{};
    const auto n = Events(st, hits);
    const auto id = e.id ? e.id : st.model.GetEventAt(st.model.GetEventCount() - 1)->id;
    for (std::size_t i = 0; i < n; ++i)
    {
        if (st.model.GetEventAt(hits[i])->id == id)
        {
            st.Cursor() = i;
        }
    }
}

namespace
{
namespace layout = api::user_interface::tree::calendar_layout;
using Overlay = api::user_interface::tree::CalendarOverlayData;
using Grid = api::user_interface::tree::UiNode;

int DayDelta(const Grid& grid, const Overlay& data, int x, int y) noexcept
{
    if (data.weekMode == 1)
    {
        for (int day = 0; day < 7; ++day)
            if (x >= layout::Column(day, data.activeDay) &&
                x < layout::Column(day + 1, data.activeDay))
                return day - data.activeDay;
    }
    if (data.weekMode == 3 && x >= 22 && x < 176 && y >= layout::kMonthRows[0])
    {
        int row = 0;
        while (row < 5 && y >= layout::kMonthRows[row + 1])
            ++row;
        const int day = 1 + 7 * row + (x - 22) / 22 - layout::FirstColumn(data.activeDay, grid.i1);
        if (day >= 1 && day <= grid.i2)
            return day - grid.i1;
    }
    return 0;
}

int EventAt(const Overlay& data, int x, int y) noexcept
{
    if (data.weekMode == 2)
        return (y - 21) / 22;
    if (data.weekMode == 3)
        return x >= 180 && x < 316 && y >= 43 && (y - 43) % 43 < 42 ? (y - 43) / 43 : -1;
    const bool week = data.weekMode == 1;
    const int left = week ? layout::Column(data.activeDay, data.activeDay) + 4 : 41;
    const int right = week ? layout::Column(data.activeDay + 1, data.activeDay) - 4 : 298;
    if (x < left || x >= right)
        return -1;
    // The last painted event owns an overlap.
    for (int i = data.eventCount - 1; i >= 0; --i)
    {
        const auto& event = data.events[i];
        const int top = (week ? 40 : 21) + event.slot;
        if (event.day == data.activeDay && event.span && y >= top &&
            y < top + std::max(1, event.span - 1))
            return i;
    }
    return -1;
}
} // namespace

void TapCalendar(DesktopShell& sh, State& st, const Grid& grid, int x, int y,
                 std::uint64_t nowMs) noexcept
{
    const auto* data = static_cast<const Overlay*>(grid.userData);
    if (!data || data->activeDay >= 7 || data->eventCount > data->events.size())
        return;
    const bool preview = data->weekMode == 1 && x >= 10 && x < 310 && y >= 79 && y < 131 &&
                         grid.i0 >= 0 && grid.i0 < data->eventCount &&
                         data->events[grid.i0].day == data->activeDay;
    const int delta = preview ? 0 : DayDelta(grid, *data, x, y);
    if (delta)
    {
        if (Model::ValidDay(DayKey(Date::civil_from_days(st.selectedDay + delta))))
        {
            st.selectedDay += delta;
            st.selection[3] = 0;
            sh.SetActiveCursor(0);
        }
        return;
    }
    const int target = preview ? grid.i0 : EventAt(*data, x, y);
    if (target < 0 || target >= data->eventCount)
        return;
    // The grid holds only the visible events. Move relative to the painted selection.
    for (int i = grid.i0; i != target; i += i < target ? 1 : -1)
        sh.HandleInput({i < target ? Key::Down : Key::Up, 0, true}, nowMs);
    sh.HandleInput({Key::Enter, 0, true}, nowMs);
}

void ShowCalendar(const DesktopShell& sh, const State& st, UiBuilder& b, NodeId body) noexcept
{
    const auto clock = Clock(st.selectedDay);
    const auto day = Weekday(st.selectedDay);
    Hits hits{};
    const auto count = Events(st, hits);
    std::array<char, 28> date{};
    pim_layout::Frame(b, body, FormatWeekDayDate(clock, day, date));
    pim_layout::Calendar(b, body, st.model, pim_layout::Week{clock}, day, {hits.data(), count},
                         Step(st.selection[3], Key::None, count), st.mode, sh.LiveClock().hour);
    if (!count && (!st.model.GetEventCount() || (st.mode != 1 && st.mode != 3)))
    {
        Message(b, body, "No events · N to create");
    }
}
} // namespace pim
} // namespace gbx::apps::desktop_shell::views
