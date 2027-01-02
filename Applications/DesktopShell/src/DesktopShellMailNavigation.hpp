// Mail folder navigation, live actions and persistence.
#pragma once
#include "DesktopShellMailLayout.hpp"

namespace gbx::apps::desktop_shell::views::mail_detail
{
inline void MailOption(DesktopShell& sh, InboxState& st, const MailMessage* msg,
                       std::uint32_t id) noexcept
{
    auto& binding = *sh.LiveContext()->mail;
    const auto action = st.optionsCursor;
    if (action == 7)
    {
        st.folders = true;
        st.folderCursor = st.folderIdx;
        return;
    }
    if (action == 6)
    {
        st.notice = binding.RequestSync() ? "Sync requested" : "Sync unavailable";
        return;
    }
    if (action == 1 || (action == 3 && st.Model().GetDraft().active))
    {
        if (st.Model().GetDraft().active)
            ResumeDraft(st);
        else
            st.notice = "No draft";
        return;
    }
    if (action == 3 || ((action == 0 || action == 2) && msg))
    {
        if (st.Model().GetDraft().active)
        {
            st.notice = "Finish or delete your draft";
            return;
        }
        StartCompose(st, action == 3 ? nullptr : msg, action == 2);
        if (msg && action != 3)
            (void)SaveDraft(sh, st);
        return;
    }
    if (action == 4 && msg)
        (void)st.Model().SetRead(id, !msg->IsRead());
    else if (action == 5)
    {
        if (st.folderIdx == 4)
            st.Model().ClearDraft();
        else if (st.folderIdx == 2)
        {
            const auto* q = st.Model().QueuedAt(sh.ActiveCursor());
            if (!q || !binding.Cancel(q->queueId))
            {
                st.notice = "Cannot cancel";
                return;
            }
        }
        else if (!msg || !st.Model().DeleteMessage(id))
        {
            st.notice = "No message";
            return;
        }
        sh.SetActiveDetailOpen(false);
        sh.SetActiveCursor(0);
    }
    else
    {
        st.notice = "Select a message";
        return;
    }
    (void)live_comms::Persist(sh, binding, st.ckpt);
}
inline void NavigateMail(DesktopShell& shell, InboxState* st, const ShellInputEvent& ev,
                         const MailMessage* cur, std::uint32_t id, std::size_t n) noexcept
{
    const auto k = ev.key;
    if (Pending(*st) && k != ShellKey::Char)
    {
        if (k == ShellKey::Enter && st->folderIdx == 4 && PendingCount(*st))
            ResumeDraft(*st);
        else if (k == ShellKey::Up || k == ShellKey::Down)
            StepCursor(shell, k, PendingCount(*st));
        else if (k == ShellKey::Enter)
            st->notice = "Awaiting bridge confirmation";
        else if (k == ShellKey::Left || k == ShellKey::Tab || k == ShellKey::Right)
        {
            st->folderIdx = (st->folderIdx + (k == ShellKey::Left ? 4 : 1)) % 5;
            shell.SetActiveCursor(0);
        }
    }
    else if (k == ShellKey::Char)
    {
        const char lc = static_cast<char>(ev.ascii | 32);
        if (lc == 'f' || (!st->live && lc == 's'))
        {
            st->folders = lc == 'f';
            st->folderCursor = st->folderIdx;
            st->sms = lc == 's';
            return;
        }
        if (st->live && (lc == 'c' || lc == 'r'))
        {
            st->optionsCursor = lc == 'c' ? 3 : 0;
            return MailOption(shell, *st, cur, id);
        }
        lc == 'c' ? StartCompose(*st, nullptr, false)
                  : (lc == 'r' && cur
                         ? StartCompose(*st, cur, false)
                         : (ev.ascii == '*' && cur ? static_cast<void>(st->Model().ToggleStar(id))
                                                   : static_cast<void>(0)));
    }
    else if (shell.ActiveDetailOpen())
    {
        (k == ShellKey::Down && cur &&
         st->readerScroll + 5U < ReaderLines(cur->snippet.view()).count)
            ? static_cast<void>(++st->readerScroll)
        : (k == ShellKey::Up && st->readerScroll > 0U) ? static_cast<void>(--st->readerScroll)
                                                       : static_cast<void>(0);
    }
    else
    {
        (k == ShellKey::Left || k == ShellKey::Right || k == ShellKey::Tab)
            ? (st->folderIdx = static_cast<std::uint8_t>(
                   (st->folderIdx + (k == ShellKey::Left ? (st->live ? 4U : 3U) : 1U)) %
                   (st->live ? 5U : 4U)),
               shell.SetActiveCursor(0U))
            : ((k == ShellKey::Enter && cur)
                   ? (static_cast<void>(st->Model().SetRead(id, true)), st->readerScroll = 0U,
                      shell.SetActiveDetailOpen(true))
                   : StepCursor(shell, k, n));
    }
    if (st->live && cur && (k == ShellKey::Enter || (k == ShellKey::Char && ev.ascii == '*')))
    {
        (void)live_comms::Persist(shell, *shell.LiveContext()->mail, st->ckpt);
    }
}
} // namespace gbx::apps::desktop_shell::views::mail_detail
