// Gearbox6 OS — note-only persistence for completed assistant replies.
#pragma once
#include <memory>

#include "DesktopShellCommsLive.hpp"
#include "gbx/Applications/PocketPim/PimStorageSync.hpp"

namespace gbx::apps::desktop_shell::views::live_comms
{
struct AiNotes
{
    pocket_pim::PimNotebookModel notebook{};
    std::array<char, pocket_pim::PimStorageSync::kNotesBufferBytes> data{};

    SV Save(DesktopShell& shell, const ai_assistant::AiSessionModel& session) noexcept
    {
        auto* ctx = shell.LiveContext();
        if (!ctx || !ctx->pimPort)
        {
            return "Note storage unavailable";
        }
        for (std::size_t i = session.TurnCount(); i > 0; --i)
        {
            const auto* turn = session.GetTurnAt(i - 1);
            if (turn && turn->role == ai_assistant::AiRole::Assistant &&
                turn->state == ai_assistant::AiTurnState::Complete && !turn->text.empty())
            {
                return Append(*ctx->pimPort, turn->text.view(), shell.LiveClock());
            }
        }
        return "No completed reply";
    }

    SV Append(pocket_pim::IPimStoragePort& port, SV reply,
              const LiveWallClockSnapshot& clock) noexcept
    {
        using namespace pocket_pim;
        constexpr auto path = PimStorageSync::kNotesPath;
        if (reply.empty() || reply.size() > 191)
        {
            return "Reply does not fit";
        }
        const auto n = port.ReadFile(path, data);
        if (!n && n.error().code() != foundation::StatusCode::NotFound)
        {
            return "Cannot read notes";
        }
        const auto size = n ? *n : 0;
        if (size >= data.size())
        {
            return "Notes full";
        }
        std::destroy_at(&notebook);
        std::construct_at(&notebook);
        const SV original{data.data(), size};
        if (!PimFormatCodec::ParseNotesMarkdown(original, notebook).is_ok())
            return "Check notes file";
        const auto count = notebook.GetNoteCount();
        if (count >= PimNotebookModel::kMaxNotes)
        {
            return "Notes full";
        }
        // Preserve the original bytes. Refuse a partial last note or a lossy Markdown round trip.
        if (size && !original.ends_with("\n---\n"))
        {
            return "Check notes file";
        }
        const auto day = clock.synced ? clock.year * 10000U + clock.month * 100U + clock.day : 0U;
        std::destroy_at(&notebook);
        std::construct_at(&notebook);
        if (!notebook.AddNote("AI reply", reply, day))
        {
            return "Note unavailable";
        }
        const auto len =
            PimFormatCodec::SerializeNotesMarkdown(notebook, std::span{data}.subspan(size));
        if (!len || *len >= data.size() - size)
        {
            return "Notes full";
        }
        std::destroy_at(&notebook);
        std::construct_at(&notebook);
        const SV output{data.data(), size + *len};
        if (!PimFormatCodec::ParseNotesMarkdown(output, notebook).is_ok())
            return "Check notes file";
        const auto note = notebook.GetNoteAt(count);
        if (notebook.GetNoteCount() != count + 1 || !note || note->body.view() != reply ||
            note->updatedDayKey != day)
        {
            return "Unsupported note format";
        }
        return port.WriteFile(path, output).is_ok() ? "Saved as Note" : "Note write failed";
    }
};
} // namespace gbx::apps::desktop_shell::views::live_comms
