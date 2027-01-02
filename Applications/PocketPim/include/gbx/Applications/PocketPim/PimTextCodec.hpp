// Gearbox6 OS — Markdown notes and plain text tasks.
#pragma once
#include "gbx/Applications/PocketPim/PimCodecText.hpp"

namespace gbx::apps::pocket_pim::codec
{
struct TextCodec
{
    [[nodiscard]] static Size SerializeNotesMarkdown(const Model& pim, std::span<char> out) noexcept
    {
        Writer w{out};
        for (std::size_t i = 0; i < pim.GetNoteCount(); ++i)
        {
            const auto n = pim.GetNoteAt(i);
            // The length delimits even bodies containing a Markdown horizontal rule.
            w.write("# ")
                .write(n->title.view())
                .write("\n@day=")
                .write_u64(n->updatedDayKey)
                .write(" bytes=")
                .write_u64(n->body.size())
                .write("\n")
                .write(n->body.view())
                .write("\n---\n");
        }
        return Finish(w);
    }

    [[nodiscard]] static Status ParseNotesMarkdown(Text text, Model& pim) noexcept
    {
        while (!text.empty())
        {
            const auto heading = Line(text);
            if (heading.empty())
            {
                continue;
            }
            const auto meta = Line(text);
            if (!heading.starts_with("# ") || !meta.starts_with("@day="))
            {
                return StatusCode::InvalidArgument;
            }
            const auto fields = meta.substr(5);
            const auto split = fields.find(" bytes=");
            std::uint32_t day{};
            if (!Number(fields.substr(0, split), day))
            {
                return StatusCode::InvalidArgument;
            }
            std::size_t length{};
            if (split == Text::npos)
            {
                length = text.find("\n---\n");
            }
            else if (!Number(fields.substr(split + 7), length, 191))
            {
                return StatusCode::InvalidArgument;
            }
            if (length > text.size() || !text.substr(length).starts_with("\n---\n"))
            {
                return StatusCode::InvalidArgument;
            }
            const auto id = pim.AddNote(heading.substr(2), text.substr(0, length), day);
            if (!id)
            {
                return id.error();
            }
            text.remove_prefix(length + 5);
        }
        return Status::ok();
    }

    [[nodiscard]] static Size SerializeTasksTxt(const Model& pim, std::span<char> out) noexcept
    {
        Writer w{out};
        for (std::size_t i = 0; i < pim.GetTaskCount(); ++i)
        {
            const auto t = pim.GetTaskAt(i);
            w.write(t->completed ? "[x] P" : "[ ] P")
                .write_u64(t->priority)
                .write(" ")
                .write_u64(t->dueDayKey)
                .write(" ");
            Escape(w, t->title.view());
            w.write_char('\t');
            Escape(w, t->body.view());
            w.write_char('\n');
        }
        return Finish(w);
    }

    [[nodiscard]] static Status ParseTasksTxt(Text text, Model& pim) noexcept
    {
        while (!text.empty())
        {
            const auto line = Line(text);
            if (line.empty())
            {
                continue;
            }
            const bool done = line.starts_with("[x] P") || line.starts_with("[X] P");
            if (line.size() < 10 || (!done && !line.starts_with("[ ] P")) || line[6] != ' ')
            {
                return StatusCode::InvalidArgument;
            }
            std::uint8_t priority{};
            std::uint32_t due{};
            const auto end = line.find(' ', 7);
            if (end == Text::npos || !Number(line.substr(5, 1), priority, 3) ||
                !Number(line.substr(7, end - 7), due))
            {
                return StatusCode::InvalidArgument;
            }
            const auto content = line.substr(end + 1);
            const auto sep = content.find('\t');
            TaskItem t{};
            if (sep == Text::npos)
            {
                if (!t.title.assign(content))
                {
                    return StatusCode::BufferTooSmall;
                }
            }
            else if (!Decode(content.substr(0, sep), t.title) ||
                     !Decode(content.substr(sep + 1), t.body))
            {
                return StatusCode::InvalidArgument;
            }
            const auto id = pim.AddTask(t.title.view(), priority, due, t.body.view());
            if (!id)
            {
                return id.error();
            }
            if (done)
            {
                const auto status = pim.SetTaskCompleted(*id, true);
                if (!status.is_ok())
                {
                    return status;
                }
            }
        }
        return Status::ok();
    }
};
} // namespace gbx::apps::pocket_pim::codec
