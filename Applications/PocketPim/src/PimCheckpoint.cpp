/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   PimCheckpoint.cpp
 *
 * Atomic CRC-32 checkpoint save/restore for `PimNotebookModel`.
 */

#include "gbx/Applications/PocketPim/PimNotebookModel.hpp"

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
             w.WriteLengthPrefixedString(c.phone.view()).is_ok() &&
             w.WriteLengthPrefixedString(c.email.view()).is_ok() &&
             w.WriteLengthPrefixedString(c.notes.view()).is_ok() &&
             w.WriteLengthPrefixedString(c.mesh.view()).is_ok() &&
             w.WriteLengthPrefixedString(c.group.view()).is_ok();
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
             w.WriteU8(t.completed ? 1U : 0U).is_ok() &&
             w.WriteLengthPrefixedString(t.body.view()).is_ok();
    }
    for (std::size_t i = 0U; ok && i < m.GetEventCount(); ++i)
    {
        const auto e = *m.GetEventAt(i);
        ok = w.WriteU32(e.id).is_ok() && w.WriteU32(e.dayKey).is_ok() &&
             w.WriteU16(e.startMinute).is_ok() && w.WriteU16(e.durationMinutes).is_ok() &&
             w.WriteLengthPrefixedString(e.title.view()).is_ok() &&
             w.WriteLengthPrefixedString(e.category.view()).is_ok() &&
             w.WriteLengthPrefixedString(e.notes.view()).is_ok();
    }
    return ok;
}

using Reader = foundation::BinaryReader;
template <class T> bool ReadText(Reader& r, T& out) noexcept
{
    const auto text = r.ReadLengthPrefixedString();
    return text && out.assign(*text);
}
bool Read(Reader& r, Contact& c, bool legacy) noexcept
{
    return ReadText(r, c.name) && !c.name.empty() && ReadText(r, c.handle) &&
           ReadText(r, c.phone) &&
           (legacy || (ReadText(r, c.email) && ReadText(r, c.notes) && ReadText(r, c.mesh) &&
                       ReadText(r, c.group)));
}
bool Read(Reader& r, Note& n, bool) noexcept
{
    if (!ReadText(r, n.title) || n.title.empty() || !ReadText(r, n.body))
    {
        return false;
    }
    const auto day = r.ReadU32();
    if (!day)
    {
        return false;
    }
    n.updatedDayKey = *day;
    return true;
}
bool Read(Reader& r, TaskItem& t, bool legacy) noexcept
{
    if (!ReadText(r, t.title) || t.title.empty())
    {
        return false;
    }
    const auto priority = r.ReadU8();
    const auto due = r.ReadU32();
    const auto done = r.ReadU8();
    if (!priority || *priority < 1 || *priority > 3 || !due || !done || *done > 1)
    {
        return false;
    }
    t.priority = *priority;
    t.dueDayKey = *due;
    t.completed = *done != 0;
    return legacy || ReadText(r, t.body);
}
bool Read(Reader& r, CalendarEvent& e, bool legacy) noexcept
{
    const auto day = r.ReadU32();
    const auto start = r.ReadU16(), duration = r.ReadU16();
    if (!day || !start || *start >= 1440 || !duration || !*duration)
    {
        return false;
    }
    e.dayKey = *day;
    e.startMinute = *start;
    e.durationMinutes = *duration;
    return ReadText(r, e.title) && !e.title.empty() &&
           (legacy || (ReadText(r, e.category) && ReadText(r, e.notes)));
}

template <class T, std::size_t N>
bool Decode(Reader& r, std::array<T, N>& out, std::size_t count, std::uint32_t next, bool legacy,
            bool apply) noexcept
{
    for (std::size_t i = 0; i < count; ++i)
    {
        T item{};
        const auto id = r.ReadU32();
        if (!id || !*id || *id >= next || !Read(r, item, legacy))
        {
            return false;
        }
        item.id = *id;
        if (apply)
        {
            out[i] = item;
        }
    }
    return true;
}
} // namespace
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
    auto pl = foundation::CheckpointEnvelope::Verify(kCheckpointMagic, kSchemaVersion, env);
    const bool legacy = !pl && pl.error().code() == StatusCode::CheckpointVersionMismatch;
    if (legacy)
    {
        pl = foundation::CheckpointEnvelope::Verify(kCheckpointMagic, 1U, env);
    }
    if (!pl)
    {
        return pl.error();
    }
    Reader r{*pl};
    const auto next = r.ReadU32();
    const auto nc = r.ReadU8(), nn = r.ReadU8(), nt = r.ReadU8(), ne = r.ReadU8();
    if (!next || !*next || !nc || !nn || !nt || !ne || *nc > kMaxContacts || *nn > kMaxNotes ||
        *nt > kMaxTasks || *ne > kMaxEvents)
    {
        return StatusCode::CheckpointCorrupt;
    }
    // First validate the whole immutable envelope, then replay it one record at a time.
    auto decode = [&](Reader input, bool apply)
    {
        return Decode(input, m_contacts, *nc, *next, legacy, apply) &&
               Decode(input, m_notes, *nn, *next, legacy, apply) &&
               Decode(input, m_tasks, *nt, *next, legacy, apply) &&
               Decode(input, m_events, *ne, *next, legacy, apply) && input.IsAtEnd();
    };
    if (!decode(r, false) || !decode(r, true))
    {
        return StatusCode::CheckpointCorrupt;
    }
    m_nextId = *next;
    m_contactCount = *nc;
    m_noteCount = *nn;
    m_taskCount = *nt;
    m_eventCount = *ne;
    return Status::ok();
}
} // namespace gbx::apps::pocket_pim
