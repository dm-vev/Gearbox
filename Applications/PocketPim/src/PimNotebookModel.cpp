/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   PimNotebookModel.cpp
 *
 * Implementation of PIM CRUD operations, case-insensitive search, and atomic
 * CRC-32 checkpoint save/restore for `PimNotebookModel`.
 */

#include "gbx/Applications/PocketPim/PimNotebookModel.hpp"

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::apps::pocket_pim
{
namespace
{
constexpr std::size_t kHdrBytes = foundation::CheckpointHeader::kEncodedBytes;
using foundation::Status;
using foundation::StatusCode;

[[nodiscard]] bool WriteRecords(foundation::BinaryWriter& w, const PimNotebookModel& m) noexcept
{
    bool ok = true;
    for (std::size_t i = 0U; ok && i < m.GetContactCount(); ++i)
    {
        const auto c = *m.GetContactAt(i);
        ok = w.WriteU32(c.id).is_ok() && w.WriteLengthPrefixedString(c.name.view()).is_ok() &&
             w.WriteLengthPrefixedString(c.handle.view()).is_ok() &&
             w.WriteLengthPrefixedString(c.phone.view()).is_ok();
    }
    for (std::size_t i = 0U; ok && i < m.GetNoteCount(); ++i)
    {
        const auto n = *m.GetNoteAt(i);
        ok = w.WriteU32(n.id).is_ok() && w.WriteLengthPrefixedString(n.title.view()).is_ok() &&
             w.WriteLengthPrefixedString(n.body.view()).is_ok() &&
             w.WriteU32(n.updatedDayKey).is_ok();
    }
    for (std::size_t i = 0U; ok && i < m.GetTaskCount(); ++i)
    {
        const auto t = *m.GetTaskAt(i);
        ok = w.WriteU32(t.id).is_ok() && w.WriteLengthPrefixedString(t.title.view()).is_ok() &&
             w.WriteU8(t.priority).is_ok() && w.WriteU32(t.dueDayKey).is_ok() &&
             w.WriteU8(t.completed ? 1U : 0U).is_ok();
    }
    for (std::size_t i = 0U; ok && i < m.GetEventCount(); ++i)
    {
        const auto e = *m.GetEventAt(i);
        ok = w.WriteU32(e.id).is_ok() && w.WriteU32(e.dayKey).is_ok() &&
             w.WriteU16(e.startMinute).is_ok() && w.WriteU16(e.durationMinutes).is_ok() &&
             w.WriteLengthPrefixedString(e.title.view()).is_ok();
    }
    return ok;
}

[[nodiscard]] bool ReadContactsNotes(foundation::BinaryReader& r,
                                     std::array<Contact, PimNotebookModel::kMaxContacts>& contacts,
                                     std::array<Note, PimNotebookModel::kMaxNotes>& notes,
                                     std::size_t nc, std::size_t nn) noexcept
{
    for (std::size_t i = 0U; i < nc; ++i)
    {
        const auto id = r.ReadU32();
        const auto n = r.ReadLengthPrefixedString(), h = r.ReadLengthPrefixedString();
        const auto p = r.ReadLengthPrefixedString();
        if (!id || !n || !h || !p)
        {
            return false;
        }
        contacts[i].id = *id;
        (void)contacts[i].name.assign(*n);
        (void)contacts[i].handle.assign(*h);
        (void)contacts[i].phone.assign(*p);
    }
    for (std::size_t i = 0U; i < nn; ++i)
    {
        const auto id = r.ReadU32();
        const auto t = r.ReadLengthPrefixedString(), b = r.ReadLengthPrefixedString();
        const auto d = r.ReadU32();
        if (!id || !t || !b || !d)
        {
            return false;
        }
        notes[i].id = *id;
        (void)notes[i].title.assign(*t);
        (void)notes[i].body.assign(*b);
        notes[i].updatedDayKey = *d;
    }
    return true;
}

[[nodiscard]] bool ReadTasksEvents(foundation::BinaryReader& r,
                                   std::array<TaskItem, PimNotebookModel::kMaxTasks>& tasks,
                                   std::array<CalendarEvent, PimNotebookModel::kMaxEvents>& events,
                                   std::size_t nt, std::size_t ne) noexcept
{
    for (std::size_t i = 0U; i < nt; ++i)
    {
        const auto id = r.ReadU32();
        const auto t = r.ReadLengthPrefixedString();
        const auto pr = r.ReadU8();
        const auto due = r.ReadU32();
        const auto dn = r.ReadU8();
        if (!id || !t || !pr || !due || !dn || *pr < 1U || *pr > 3U || *dn > 1U)
        {
            return false;
        }
        tasks[i].id = *id;
        (void)tasks[i].title.assign(*t);
        tasks[i].priority = *pr;
        tasks[i].dueDayKey = *due;
        tasks[i].completed = (*dn != 0U);
    }
    for (std::size_t i = 0U; i < ne; ++i)
    {
        const auto id = r.ReadU32(), day = r.ReadU32();
        const auto st = r.ReadU16(), dur = r.ReadU16();
        const auto t = r.ReadLengthPrefixedString();
        if (!id || !day || !st || !dur || !t || *st >= 1440U || *dur == 0U)
        {
            return false;
        }
        events[i].id = *id;
        events[i].dayKey = *day;
        events[i].startMinute = *st;
        events[i].durationMinutes = *dur;
        (void)events[i].title.assign(*t);
    }
    return true;
}
} // namespace

foundation::Expected<std::uint32_t> PimNotebookModel::AddContact(std::string_view name,
                                                                 std::string_view handle,
                                                                 std::string_view phone) noexcept
{
    if (name.empty() || m_contactCount >= kMaxContacts)
    {
        return foundation::unexpected(
            Status{name.empty() ? StatusCode::InvalidArgument : StatusCode::OutOfMemory});
    }
    Contact& c = m_contacts[m_contactCount++];
    c.id = m_nextId++;
    (void)c.name.assign(name);
    (void)c.handle.assign(handle);
    (void)c.phone.assign(phone);
    return c.id;
}

foundation::Expected<std::uint32_t> PimNotebookModel::AddNote(std::string_view title,
                                                              std::string_view body,
                                                              std::uint32_t dayKey) noexcept
{
    if (title.empty() || m_noteCount >= kMaxNotes)
    {
        return foundation::unexpected(
            Status{title.empty() ? StatusCode::InvalidArgument : StatusCode::OutOfMemory});
    }
    Note& n = m_notes[m_noteCount++];
    n.id = m_nextId++;
    (void)n.title.assign(title);
    (void)n.body.assign(body);
    n.updatedDayKey = dayKey;
    return n.id;
}

foundation::Expected<std::uint32_t> PimNotebookModel::AddTask(std::string_view title,
                                                              std::uint8_t priority,
                                                              std::uint32_t dueDayKey) noexcept
{
    if (title.empty() || priority < 1U || priority > 3U)
    {
        return foundation::unexpected(Status{StatusCode::InvalidArgument});
    }
    if (m_taskCount >= kMaxTasks)
    {
        return foundation::unexpected(Status{StatusCode::OutOfMemory});
    }
    TaskItem& t = m_tasks[m_taskCount++];
    t.id = m_nextId++;
    (void)t.title.assign(title);
    t.priority = priority;
    t.dueDayKey = dueDayKey;
    return t.id;
}

foundation::Expected<std::uint32_t> PimNotebookModel::AddEvent(std::uint32_t dayKey,
                                                               std::uint16_t startMin,
                                                               std::uint16_t durationMinutes,
                                                               std::string_view title) noexcept
{
    if (title.empty() || startMin >= 1440U || durationMinutes == 0U)
    {
        return foundation::unexpected(Status{StatusCode::InvalidArgument});
    }
    if (m_eventCount >= kMaxEvents)
    {
        return foundation::unexpected(Status{StatusCode::OutOfMemory});
    }
    CalendarEvent& e = m_events[m_eventCount++];
    e.id = m_nextId++;
    e.dayKey = dayKey;
    e.startMinute = startMin;
    e.durationMinutes = durationMinutes;
    (void)e.title.assign(title);
    return e.id;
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
            AsciiText::ContainsIgnoreCase(c.phone.view(), q))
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
        if (AsciiText::ContainsIgnoreCase(m_tasks[i].title.view(), q))
        {
            push(SearchItemKind::Task, m_tasks[i].id);
        }
    }
    for (std::size_t i = 0U; i < m_eventCount; ++i)
    {
        if (AsciiText::ContainsIgnoreCase(m_events[i].title.view(), q))
        {
            push(SearchItemKind::Event, m_events[i].id);
        }
    }
    return n;
}

foundation::Expected<std::size_t>
PimNotebookModel::SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    if (destination.size() < kHdrBytes)
    {
        return foundation::unexpected(Status{StatusCode::BufferTooSmall});
    }
    foundation::BinaryWriter w{destination.subspan(kHdrBytes)};
    const bool ok = w.WriteU32(m_nextId).is_ok() &&
                    w.WriteU8(static_cast<std::uint8_t>(m_contactCount)).is_ok() &&
                    w.WriteU8(static_cast<std::uint8_t>(m_noteCount)).is_ok() &&
                    w.WriteU8(static_cast<std::uint8_t>(m_taskCount)).is_ok() &&
                    w.WriteU8(static_cast<std::uint8_t>(m_eventCount)).is_ok() &&
                    WriteRecords(w, *this);
    const auto crc =
        ok ? foundation::Crc32::Compute(destination.subspan(kHdrBytes, w.BytesWritten())) : 0U;
    foundation::BinaryWriter h{destination.subspan(0U, kHdrBytes)};
    if (!ok || !h.WriteU32(kCheckpointMagic).is_ok() || !h.WriteU32(kSchemaVersion).is_ok() ||
        !h.WriteU32(static_cast<std::uint32_t>(w.BytesWritten())).is_ok() ||
        !h.WriteU32(crc).is_ok())
    {
        return foundation::unexpected(ok ? h.GetStatus() : w.GetStatus());
    }
    return kHdrBytes + w.BytesWritten();
}

Status PimNotebookModel::RestoreCheckpoint(std::span<const std::uint8_t> env) noexcept
{
    const auto pl = foundation::CheckpointEnvelope::Verify(kCheckpointMagic, kSchemaVersion, env);
    if (!pl.has_value())
    {
        return pl.error();
    }
    foundation::BinaryReader r{pl.value()};
    const auto nextId = r.ReadU32();
    const auto nc = r.ReadU8(), nn = r.ReadU8(), nt = r.ReadU8(), ne = r.ReadU8();
    if (!nextId || !nc || !nn || !nt || !ne || *nc > kMaxContacts || *nn > kMaxNotes ||
        *nt > kMaxTasks || *ne > kMaxEvents)
    {
        return Status{StatusCode::CheckpointCorrupt};
    }
    // Stage decoded records in `cand` so corrupt checkpoints cannot partially overwrite state.
    PimNotebookModel cand{};
    cand.m_nextId = *nextId;
    cand.m_contactCount = *nc;
    cand.m_noteCount = *nn;
    cand.m_taskCount = *nt;
    cand.m_eventCount = *ne;
    if (!ReadContactsNotes(r, cand.m_contacts, cand.m_notes, *nc, *nn) ||
        !ReadTasksEvents(r, cand.m_tasks, cand.m_events, *nt, *ne) || !r.IsAtEnd())
    {
        return Status{StatusCode::CheckpointCorrupt};
    }
    *this = cand;
    return Status::ok();
}
} // namespace gbx::apps::pocket_pim
