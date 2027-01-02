// Shared dialog selection, scoped search and menu actions.
#pragma once
#include "DesktopShellCommsLive.hpp"

namespace gbx::apps::desktop_shell::views::telegram_detail
{
inline void SaveTelegram(DesktopShell& sh, TelegramViewState& st) noexcept
{
    if (!st.live)
        return;
    auto* box = sh.ActiveStateAs<live_comms::TelegramLiveBox>();
    if (!live_comms::Persist(sh, *sh.LiveContext()->telegram, box->ckpt))
        st.notice = "Cache write failed";
}

inline void OpenThread(DesktopShell& sh, TelegramViewState& st, std::int64_t id,
                       std::int64_t target = 0) noexcept
{
    if (!st.Controller().SelectDialog(id).is_ok())
        return;
    st.fromSearch = st.searchMode;
    if (st.fromSearch)
        st.searchCursor = sh.ActiveCursor();
    else
        st.listCursor = sh.ActiveCursor();
    st.inThread = true;
    st.searchMode = st.optionsOpen = false;
    st.threadScroll = 0;
    st.reply = 0;
    st.inputLen = 0;
    st.input[0] = 0;
    sh.SetActiveCursor(0);
    const auto* draft = st.Controller().FindDraft(id);
    if (st.forwarding)
    {
        if (draft)
            st.notice = "Draft exists";
        else if (st.Controller().SaveDraft(id, st.forwarded.view()).is_ok())
            st.inputLen = foundation::BufferWriter{st.input}.write(st.forwarded.view()).size();
        else
            st.notice = "Cannot save forwarded draft";
        st.forwarding = false;
    }
    if (draft)
    {
        st.inputLen = foundation::BufferWriter{st.input}.write(draft->text.view()).size();
        st.reply = draft->replyToMessageId;
    }
    if (target)
    {
        std::array<const tg::TelegramMessage*, tg::TelegramChatController::kMaxMessages> rows{};
        const auto n = CollectThreadMessages(st.Controller(), id, rows);
        for (std::size_t i = 0; i < n; ++i)
            if (rows[i]->messageId == target)
                st.threadScroll = n - i - 1;
    }
    SaveTelegram(sh, st);
}

inline void OpenSearch(DesktopShell& sh, TelegramViewState& st, std::int64_t id,
                       bool scoped) noexcept
{
    if (!st.searchMode && !st.inThread)
        st.listCursor = sh.ActiveCursor();
    st.searchMode = true;
    st.searchTab = scoped ? 1 : 0;
    st.scope = id;
    st.inThread = false;
    st.Controller().CloseDialog();
    sh.SetActiveCursor(0);
}

inline void ExecListOption(DesktopShell& sh, TelegramViewState& st) noexcept
{
    auto& ctrl = st.Controller();
    std::array<const tg::TelegramDialog*, tg::TelegramChatController::kMaxDialogs> dlgs{};
    const auto n = CollectDialogs(ctrl, dlgs);
    auto index = n ? std::min(sh.ActiveCursor(), n - 1) : 0;
    auto id = n ? dlgs[index]->dialogId : 0;
    std::int64_t target = 0;
    if (st.searchMode)
    {
        std::array<tg::SearchMatch, tg::TelegramChatController::kMaxMessages> hits{};
        const auto count = Search(st, hits);
        const auto& hit = hits[count ? std::min(sh.ActiveCursor(), count - 1) : 0];
        id = count ? hit.dialogId : 0;
        target = hit.messageId;
        index = 0;
        while (index < n && dlgs[index]->dialogId != id)
            ++index;
    }
    const auto p = st.optionsCursor;
    if (p == 1)
        return OpenSearch(sh, st, id, false);
    const auto* d = ctrl.FindDialog(id);
    if (!d)
    {
        st.notice = "No chat selected";
        return;
    }
    if (p == 0)
        return OpenThread(sh, st, id, target);
    if (p == 2 || p == 3)
    {
        if (!n)
        {
            st.notice = "No chats in folder";
            return;
        }
        index = index == n ? (p == 2 ? n - 1 : 0) : (index + (p == 2 ? n - 1 : 1)) % n;
        if (!st.searchMode)
            sh.SetActiveCursor(index);
        return OpenThread(sh, st, dlgs[index]->dialogId);
    }
    if (p == 4)
        (void)ctrl.SetDialogMuted(id, !d->muted);
    else if (p == 5)
        (void)ctrl.SetDialogPinned(id, !d->pinned);
    else
        (void)ctrl.ClearDraft(id);
    SaveTelegram(sh, st);
}

inline void ExecTelegramOption(DesktopShell& sh, TelegramViewState& st) noexcept
{
    const auto p = st.optionsCursor;
    st.optionsOpen = false;
    if (!st.inThread)
        return ExecListOption(sh, st);
    auto& ctrl = st.Controller();
    const auto id = ctrl.ActiveDialogId();
    const auto* d = ctrl.FindDialog(id);
    if (!d)
    {
        st.notice = "No chat selected";
        return;
    }
    if (p <= 1)
    {
        std::array<const tg::TelegramMessage*, tg::TelegramChatController::kMaxMessages> rows{};
        const auto count = CollectThreadMessages(ctrl, id, rows);
        if (!count)
        {
            st.notice = "No cached message";
            return;
        }
        const auto& m = *rows[count - 1 - std::min(st.threadScroll, count - 1)];
        if (p == 0)
        {
            st.reply = m.messageId;
            st.notice = "Reply to last visible message";
            return;
        }
        st.forwarded = m.text;
        st.forwarding = true;
        st.inThread = false;
        ctrl.CloseDialog();
        sh.SetActiveCursor(st.listCursor);
        st.notice = "Choose chat, then confirm send";
    }
    else if (p == 2 || p == 3)
    {
        OpenSearch(sh, st, id, p == 2);
    }
    else if (p == 4)
        (void)ctrl.SetDialogMuted(id, !d->muted);
    else if (p == 5)
        (void)ctrl.SetDialogPinned(id, !d->pinned);
    else if (!ctrl.DeleteDialog(id))
        st.notice = "Pending messages";
    else
    {
        st.inThread = false;
        sh.SetActiveCursor(0);
    }
    SaveTelegram(sh, st);
}
} // namespace gbx::apps::desktop_shell::views::telegram_detail
