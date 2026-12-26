/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: PocketPim
 * File:   PimFormatCodec.hpp
 *
 * Zero-heap open-format codecs for `/sd/pim/`: vCard (`.vcf`) contacts,
 * iCalendar (`.ics`) events, Markdown (`.md`) notes, and plain-text (`.txt`)
 * task lists.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Zero static mutable `.bss`/`.data`; caller provides output spans.
 *   - Round-trip safe for Contacts, Calendar Events, Notes, and Tasks.
 *
 * Concurrency:
 *   - Stateless pure codec functions.
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/PocketPim/PimNotebookModel.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::pocket_pim
{

/// @brief Open-format serializer/parser for vCard, iCalendar, Markdown, and Task text files.
class PimFormatCodec
{
public:
    [[nodiscard]] static foundation::Expected<std::size_t>
    SerializeVCard(const PimNotebookModel& pim, std::span<char> out) noexcept
    {
        std::size_t pos = 0U;
        for (std::size_t i = 0U; i < pim.GetContactCount(); ++i)
        {
            const auto c = pim.GetContactAt(i);
            if (!c.has_value())
            {
                break;
            }
            if (!Append(out, pos, "BEGIN:VCARD\nVERSION:3.0\nFN:") ||
                !Append(out, pos, c->name.view()) || !Append(out, pos, "\nNICKNAME:") ||
                !Append(out, pos, c->handle.view()) || !Append(out, pos, "\nTEL:") ||
                !Append(out, pos, c->phone.view()) || !Append(out, pos, "\nEND:VCARD\n"))
                return foundation::unexpected(
                    foundation::Status{foundation::StatusCode::BufferTooSmall});
        }
        return pos;
    }

    [[nodiscard]] static foundation::Expected<std::size_t>
    SerializeICal(const PimNotebookModel& pim, std::span<char> out) noexcept
    {
        std::size_t pos = 0U;
        if (!Append(out, pos, "BEGIN:VCALENDAR\nVERSION:2.0\n"))
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::BufferTooSmall});
        for (std::size_t i = 0U; i < pim.GetEventCount(); ++i)
        {
            const auto e = pim.GetEventAt(i);
            if (!e.has_value())
                break;
            if (!Append(out, pos, "BEGIN:VEVENT\nDAY:") || !AppendUint(out, pos, e->dayKey) ||
                !Append(out, pos, "\nMIN:") || !AppendUint(out, pos, e->startMinute) ||
                !Append(out, pos, "\nDUR:") || !AppendUint(out, pos, e->durationMinutes) ||
                !Append(out, pos, "\nSUMMARY:") || !Append(out, pos, e->title.view()) ||
                !Append(out, pos, "\nEND:VEVENT\n"))
                return foundation::unexpected(
                    foundation::Status{foundation::StatusCode::BufferTooSmall});
        }
        return Append(out, pos, "END:VCALENDAR\n") ? foundation::Expected<std::size_t>{pos}
                                                   : foundation::unexpected(foundation::Status{
                                                         foundation::StatusCode::BufferTooSmall});
    }

    [[nodiscard]] static foundation::Expected<std::size_t>
    SerializeNotesMarkdown(const PimNotebookModel& pim, std::span<char> out) noexcept
    {
        std::size_t pos = 0U;
        for (std::size_t i = 0U; i < pim.GetNoteCount(); ++i)
        {
            const auto n = pim.GetNoteAt(i);
            if (!n.has_value())
            {
                break;
            }
            if (!Append(out, pos, "# ") || !Append(out, pos, n->title.view()) ||
                !Append(out, pos, "\n@day=") || !AppendUint(out, pos, n->updatedDayKey) ||
                !Append(out, pos, "\n") || !Append(out, pos, n->body.view()) ||
                !Append(out, pos, "\n---\n"))
                return foundation::unexpected(
                    foundation::Status{foundation::StatusCode::BufferTooSmall});
        }
        return pos;
    }

    [[nodiscard]] static foundation::Expected<std::size_t>
    SerializeTasksTxt(const PimNotebookModel& pim, std::span<char> out) noexcept
    {
        std::size_t pos = 0U;
        for (std::size_t i = 0U; i < pim.GetTaskCount(); ++i)
        {
            const auto t = pim.GetTaskAt(i);
            if (!t.has_value())
            {
                break;
            }
            if (!Append(out, pos, t->completed ? "[x] P" : "[ ] P") ||
                !AppendUint(out, pos, t->priority) || !Append(out, pos, " ") ||
                !AppendUint(out, pos, t->dueDayKey) || !Append(out, pos, " ") ||
                !Append(out, pos, t->title.view()) || !Append(out, pos, "\n"))
                return foundation::unexpected(
                    foundation::Status{foundation::StatusCode::BufferTooSmall});
        }
        return pos;
    }

    static void ParseVCard(std::string_view text, PimNotebookModel& pim) noexcept
    {
        std::size_t cur = 0U;
        foundation::StaticString<31U> name{}, handle{};
        foundation::StaticString<23U> phone{};
        bool inCard = false;
        while (cur < text.size())
        {
            const auto line = NextLine(text, cur);
            if (line == "BEGIN:VCARD")
            {
                inCard = true;
                name.clear();
                handle.clear();
                phone.clear();
            }
            else if (line == "END:VCARD" && inCard)
            {
                if (!name.view().empty())
                {
                    (void)pim.AddContact(name.view(), handle.view(), phone.view());
                }
                inCard = false;
            }
            else if (inCard && line.starts_with("FN:"))
            {
                (void)name.assign(line.substr(3U));
            }
            else if (inCard && line.starts_with("NICKNAME:"))
            {
                (void)handle.assign(line.substr(9U));
            }
            else if (inCard && line.starts_with("TEL:"))
            {
                (void)phone.assign(line.substr(4U));
            }
        }
    }

    static void ParseICal(std::string_view text, PimNotebookModel& pim,
                          void (*onAlarm)(void*, std::uint32_t, std::uint32_t, std::uint16_t,
                                          std::string_view) = nullptr,
                          void* alarmCtx = nullptr) noexcept
    {
        std::size_t cur = 0U;
        std::uint32_t day = 0U;
        std::uint16_t min = 0U;
        std::uint16_t dur = 30U;
        foundation::StaticString<39U> title{};
        bool inEv = false;
        while (cur < text.size())
        {
            const auto line = NextLine(text, cur);
            if (line == "BEGIN:VEVENT")
            {
                inEv = true;
                day = 0U;
                min = 0U;
                dur = 30U;
                title.clear();
            }
            else if (line == "END:VEVENT" && inEv)
            {
                if (!title.view().empty() && dur > 0U && min < 1440U)
                {
                    const auto id = pim.AddEvent(day, min, dur, title.view());
                    if (id.has_value() && onAlarm != nullptr)
                    {
                        onAlarm(alarmCtx, id.value(), day, min, title.view());
                    }
                }
                inEv = false;
            }
            else if (inEv && line.starts_with("DAY:"))
            {
                day = ParseUint(line.substr(4U));
            }
            else if (inEv && line.starts_with("MIN:"))
            {
                min = static_cast<std::uint16_t>(ParseUint(line.substr(4U)));
            }
            else if (inEv && line.starts_with("DUR:"))
            {
                dur = static_cast<std::uint16_t>(ParseUint(line.substr(4U)));
            }
            else if (inEv && line.starts_with("SUMMARY:"))
            {
                (void)title.assign(line.substr(8U));
            }
        }
    }

    static void ParseNotesMarkdown(std::string_view text, PimNotebookModel& pim) noexcept
    {
        std::size_t cur = 0U;
        foundation::StaticString<31U> title{};
        foundation::StaticString<191U> body{};
        std::uint32_t day = 0U;
        bool active = false;
        while (cur < text.size())
        {
            const auto line = NextLine(text, cur);
            if (line == "---")
            {
                if (active && !title.view().empty())
                {
                    (void)pim.AddNote(title.view(), body.view(), day);
                }
                active = false;
                title.clear();
                body.clear();
                day = 0U;
            }
            else if (!active && line.starts_with("# "))
            {
                (void)title.assign(line.substr(2U));
                active = true;
            }
            else if (active && line.starts_with("@day="))
            {
                day = ParseUint(line.substr(5U));
            }
            else if (active)
            {
                if (!body.view().empty())
                {
                    (void)body.append_char('\n');
                }
                (void)body.append(line);
            }
        }
        if (active && !title.view().empty())
        {
            (void)pim.AddNote(title.view(), body.view(), day);
        }
    }

    static void ParseTasksTxt(std::string_view text, PimNotebookModel& pim) noexcept
    {
        std::size_t cur = 0U;
        while (cur < text.size())
        {
            const auto line = NextLine(text, cur);
            if (line.size() < 9U || line[0] != '[' || line[2] != ']' || line[4] != 'P')
            {
                continue;
            }
            const bool done = (line[1] == 'x' || line[1] == 'X');
            const auto prio = static_cast<std::uint8_t>(
                std::clamp<std::uint32_t>(static_cast<std::uint32_t>(line[5] - '0'), 1U, 3U));
            const std::size_t sp1 = line.find(' ', 7U);
            if (sp1 == std::string_view::npos)
            {
                continue;
            }
            const std::uint32_t due = ParseUint(line.substr(7U, sp1 - 7U));
            const std::string_view title =
                foundation::AsciiText::TrimWhitespace(line.substr(sp1 + 1U));
            if (const auto id = pim.AddTask(title, prio, due); id.has_value() && done)
            {
                (void)pim.SetTaskCompleted(id.value(), true);
            }
        }
    }

private:
    static bool Append(std::span<char> out, std::size_t& pos, std::string_view sv) noexcept
    {
        if (pos + sv.size() > out.size())
        {
            return false;
        }
        std::copy_n(sv.data(), sv.size(), out.data() + pos);
        pos += sv.size();
        return true;
    }

    static bool AppendUint(std::span<char> out, std::size_t& pos, std::uint32_t v) noexcept
    {
        foundation::StaticString<16U> s{};
        return s.append_unsigned(v) && Append(out, pos, s.view());
    }

    static std::string_view NextLine(std::string_view text, std::size_t& cursor) noexcept
    {
        const std::size_t end = text.find('\n', cursor);
        const std::string_view line = (end == std::string_view::npos)
                                          ? text.substr(cursor)
                                          : text.substr(cursor, end - cursor);
        cursor = (end == std::string_view::npos) ? text.size() : (end + 1U);
        return foundation::AsciiText::TrimWhitespace(line);
    }

    static std::uint32_t ParseUint(std::string_view s) noexcept
    {
        std::uint32_t val = 0U;
        for (const char ch : s)
        {
            if (ch < '0' || ch > '9')
            {
                break;
            }
            val = val * 10U + static_cast<std::uint32_t>(ch - '0');
        }
        return val;
    }
};

} // namespace gbx::apps::pocket_pim
