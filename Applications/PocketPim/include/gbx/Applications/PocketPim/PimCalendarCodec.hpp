// Gearbox6 OS — calendar file with legacy DAY/MIN/DUR support.
#pragma once
#include "gbx/Applications/PocketPim/PimCodecText.hpp"

namespace gbx::apps::pocket_pim::codec
{
struct CalendarCodec
{
    using Alarm = void (*)(void*, std::uint32_t, std::uint32_t, std::uint16_t, Text);

    [[nodiscard]] static Size SerializeICal(const Model& pim, std::span<char> out) noexcept
    {
        Writer w{out};
        w.write("BEGIN:VCALENDAR\nVERSION:2.0\n");
        for (std::size_t i = 0; i < pim.GetEventCount(); ++i)
        {
            const auto e = pim.GetEventAt(i);
            w.write("BEGIN:VEVENT\nDAY:")
                .write_u64(e->dayKey)
                .write("\nMIN:")
                .write_u64(e->startMinute)
                .write("\nDUR:")
                .write_u64(e->durationMinutes)
                .write("\nSUMMARY:");
            Escape(w, e->title.view());
            w.write("\nCATEGORIES:");
            Escape(w, e->category.view());
            w.write("\nDESCRIPTION:");
            Escape(w, e->notes.view());
            w.write("\nEND:VEVENT\n");
        }
        w.write("END:VCALENDAR\n");
        return Finish(w);
    }

    static bool Event(Text& text, CalendarEvent& e) noexcept
    {
        e.startMinute = UINT16_MAX;
        e.durationMinutes = 0;
        while (!text.empty())
        {
            const auto line = Line(text);
            if (line == "END:VEVENT")
            {
                return true;
            }
            if (line.starts_with("DAY:") && Number(line.substr(4), e.dayKey))
            {
                continue;
            }
            if (line.starts_with("MIN:") && Number(line.substr(4), e.startMinute, 1439))
            {
                continue;
            }
            if (line.starts_with("DUR:") && Number(line.substr(4), e.durationMinutes, UINT16_MAX))
            {
                continue;
            }
            if (line.starts_with("SUMMARY:") && Decode(line.substr(8), e.title))
            {
                continue;
            }
            if (line.starts_with("CATEGORIES:") && Decode(line.substr(11), e.category))
            {
                continue;
            }
            if (line.starts_with("DESCRIPTION:") && Decode(line.substr(12), e.notes))
            {
                continue;
            }
            return false;
        }
        return false;
    }

    [[nodiscard]] static Status ParseICal(Text text, Model& pim, Alarm alarm = nullptr,
                                          void* ctx = nullptr) noexcept
    {
        const bool wrapped = text.starts_with("BEGIN:VCALENDAR");
        if (wrapped && Line(text) != "BEGIN:VCALENDAR")
        {
            return StatusCode::InvalidArgument;
        }
        while (!text.empty())
        {
            const auto line = Line(text);
            if (line.empty() || (wrapped && line == "VERSION:2.0"))
            {
                continue;
            }
            if (wrapped && line == "END:VCALENDAR" && text.empty())
            {
                return Status::ok();
            }
            CalendarEvent e{};
            if (line != "BEGIN:VEVENT" || !Event(text, e))
            {
                return StatusCode::InvalidArgument;
            }
            const auto id = pim.AddEvent(e.dayKey, e.startMinute, e.durationMinutes, e.title.view(),
                                         e.category.view(), e.notes.view());
            if (!id)
            {
                return id.error();
            }
            if (alarm)
            {
                alarm(ctx, *id, e.dayKey, e.startMinute, e.title.view());
            }
        }
        if (wrapped)
        {
            return StatusCode::InvalidArgument;
        }
        return Status::ok();
    }
};
} // namespace gbx::apps::pocket_pim::codec
