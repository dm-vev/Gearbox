// Gearbox6 OS — Pocket PIM bounded records.
#include "gbx/Applications/PocketPim/PimNotebookModel.hpp"
#include "gbx/Api/System/TimeZone.hpp"
#include "gbx/Foundation/AsciiText.hpp"

namespace gbx::apps::pocket_pim
{
using foundation::Status;
using foundation::StatusCode;
using IdResult = foundation::Expected<std::uint32_t>;
using Text = std::string_view;
namespace
{
bool ValidText(Text text) noexcept
{
    while (!text.empty())
    {
        const auto point = foundation::utf8::decode_one(text);
        if (!point.valid || !point.codepoint)
        {
            return false;
        }
        text.remove_prefix(point.byte_length);
    }
    return true;
}

bool ValidTitle(Text text) noexcept
{
    return ValidText(text) && !foundation::AsciiText::TrimWhitespace(text).empty() &&
           text.find_first_of("\r\n") == Text::npos;
}
bool Valid(const Contact& c) noexcept
{
    return ValidTitle(c.name.view()) && ValidText(c.email.view()) && ValidText(c.notes.view()) &&
           ValidText(c.phone.view()) && ValidText(c.mesh.view()) && ValidText(c.group.view()) &&
           ValidText(c.handle.view());
}
bool Valid(const Note& n) noexcept
{
    return ValidTitle(n.title.view()) && ValidText(n.body.view()) &&
           (n.updatedDayKey <= 7 || PimNotebookModel::ValidDay(n.updatedDayKey));
}
bool Valid(const TaskItem& t) noexcept
{
    return ValidTitle(t.title.view()) && ValidText(t.body.view()) && t.priority >= 1 &&
           t.priority <= 3 && (t.dueDayKey <= 7 || PimNotebookModel::ValidDay(t.dueDayKey));
}
bool Valid(const CalendarEvent& e) noexcept
{
    // Legacy fixtures use weekday keys. New UI entries always carry a full civil date.
    return ValidTitle(e.title.view()) && ValidText(e.notes.view()) &&
           ValidText(e.category.view()) && e.durationMinutes && e.startMinute < 1440 &&
           ((e.dayKey && e.dayKey <= 7) || PimNotebookModel::ValidDay(e.dayKey));
}
template <class T, std::size_t N>
[[nodiscard]] IdResult Insert(std::array<T, N>& entries, std::size_t& count, std::uint32_t& next,
                              T& item) noexcept
{
    if (!Valid(item))
    {
        return Status{StatusCode::InvalidArgument};
    }
    if (count >= N || next == UINT32_MAX)
    {
        return Status{StatusCode::OutOfMemory};
    }
    item.id = next++;
    entries[count++] = item;
    return item.id;
}
template <class T, std::size_t N>
[[nodiscard]] Status Replace(std::array<T, N>& entries, std::size_t count, const T& item) noexcept
{
    if (!Valid(item))
    {
        return StatusCode::InvalidArgument;
    }
    for (std::size_t i = 0; i < count; ++i)
    {
        if (entries[i].id == item.id)
        {
            entries[i] = item;
            return Status::ok();
        }
    }
    return StatusCode::NotFound;
}
} // namespace

bool PimNotebookModel::ValidDay(std::uint32_t key) noexcept
{
    const auto month = static_cast<std::uint8_t>(key / 100 % 100);
    const auto day = key % 100;
    return key >= 10000101 && key <= 99991231 && month >= 1 && month <= 12 && day &&
           day <= api::system::CivilDateTime::days_in_month(static_cast<int>(key / 10000), month);
}

IdResult PimNotebookModel::AddContact(Text name, Text handle, Text phone, Text email, Text notes,
                                      Text mesh, Text group) noexcept
{
    Contact item{};
    if (!item.name.assign(name) || !item.handle.assign(handle) || !item.phone.assign(phone) ||
        !item.email.assign(email) || !item.notes.assign(notes) || !item.mesh.assign(mesh) ||
        !item.group.assign(group))
    {
        return Status{StatusCode::BufferTooSmall};
    }
    return Insert(m_contacts, m_contactCount, m_nextId, item);
}

Status PimNotebookModel::UpdateContact(const Contact& contact) noexcept
{
    return Replace(m_contacts, m_contactCount, contact);
}

IdResult PimNotebookModel::AddNote(Text title, Text body, std::uint32_t dayKey) noexcept
{
    Note item{};
    if (!item.title.assign(title) || !item.body.assign(body))
    {
        return Status{StatusCode::BufferTooSmall};
    }
    item.updatedDayKey = dayKey;
    return Insert(m_notes, m_noteCount, m_nextId, item);
}

Status PimNotebookModel::UpdateNote(std::uint32_t id, Text title, Text body,
                                    std::uint32_t day) noexcept
{
    Note item{};
    item.id = id;
    if (!item.title.assign(title) || !item.body.assign(body))
    {
        return StatusCode::BufferTooSmall;
    }
    item.updatedDayKey = day;
    return Replace(m_notes, m_noteCount, item);
}

IdResult PimNotebookModel::AddTask(Text title, std::uint8_t priority, std::uint32_t dueDayKey,
                                   Text body) noexcept
{
    TaskItem item{};
    if (!item.title.assign(title) || !item.body.assign(body))
    {
        return Status{StatusCode::BufferTooSmall};
    }
    item.priority = priority;
    item.dueDayKey = dueDayKey;
    return Insert(m_tasks, m_taskCount, m_nextId, item);
}

Status PimNotebookModel::UpdateTask(const TaskItem& task) noexcept
{
    return Replace(m_tasks, m_taskCount, task);
}

IdResult PimNotebookModel::AddEvent(std::uint32_t dayKey, std::uint16_t startMin,
                                    std::uint16_t durationMinutes, Text title, Text category,
                                    Text notes) noexcept
{
    CalendarEvent item{};
    if (!item.title.assign(title) || !item.category.assign(category) || !item.notes.assign(notes))
    {
        return Status{StatusCode::BufferTooSmall};
    }
    item.dayKey = dayKey;
    item.startMinute = startMin;
    item.durationMinutes = durationMinutes;
    return Insert(m_events, m_eventCount, m_nextId, item);
}

Status PimNotebookModel::UpdateEvent(const CalendarEvent& event) noexcept
{
    return Replace(m_events, m_eventCount, event);
}

std::size_t PimNotebookModel::SearchAll(std::string_view q, std::span<SearchHit> out) const noexcept
{
    using foundation::AsciiText;
    std::size_t n = 0U;
    auto push = [&](SearchItemKind k, std::uint32_t id)
    {
        if (n < out.size())
        {
            out[n++] = SearchHit{k, id};
        }
    };
    for (std::size_t i = 0U; i < m_contactCount; ++i)
    {
        const auto& c = m_contacts[i];
        if (AsciiText::ContainsIgnoreCase(c.name.view(), q) ||
            AsciiText::ContainsIgnoreCase(c.handle.view(), q) ||
            AsciiText::ContainsIgnoreCase(c.phone.view(), q) ||
            AsciiText::ContainsIgnoreCase(c.email.view(), q) ||
            AsciiText::ContainsIgnoreCase(c.notes.view(), q))
        {
            push(SearchItemKind::Contact, c.id);
        }
    }
    for (std::size_t i = 0U; i < m_noteCount; ++i)
    {
        if (AsciiText::ContainsIgnoreCase(m_notes[i].title.view(), q) ||
            AsciiText::ContainsIgnoreCase(m_notes[i].body.view(), q))
        {
            push(SearchItemKind::Note, m_notes[i].id);
        }
    }
    for (std::size_t i = 0U; i < m_taskCount; ++i)
    {
        if (AsciiText::ContainsIgnoreCase(m_tasks[i].title.view(), q) ||
            AsciiText::ContainsIgnoreCase(m_tasks[i].body.view(), q))
        {
            push(SearchItemKind::Task, m_tasks[i].id);
        }
    }
    for (std::size_t i = 0U; i < m_eventCount; ++i)
    {
        if (AsciiText::ContainsIgnoreCase(m_events[i].title.view(), q) ||
            AsciiText::ContainsIgnoreCase(m_events[i].notes.view(), q) ||
            AsciiText::ContainsIgnoreCase(m_events[i].category.view(), q))
        {
            push(SearchItemKind::Event, m_events[i].id);
        }
    }
    return n;
}

} // namespace gbx::apps::pocket_pim
