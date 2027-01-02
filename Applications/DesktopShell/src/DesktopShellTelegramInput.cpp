#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "DesktopShellCommsLive.hpp"
#include "DesktopShellTelegramState.hpp"
#include "gbx/Api/System/TimeZone.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace telegram_detail;
using SV = std::string_view;

using live_comms::DispatchTelegramOutgoing;

void SaveTelegram(DesktopShell& sh, TelegramViewState& st) noexcept
{
    if (!st.live)
        return;
    auto* box = sh.ActiveStateAs<live_comms::TelegramLiveBox>();
    if (!live_comms::Persist(sh, *sh.LiveContext()->telegram, box->ckpt))
        st.notice = "Cache write failed";
}

void OpenThread(DesktopShell& sh, TelegramViewState& st, std::int64_t id,
                std::int64_t target = 0) noexcept
{
    if (!st.Controller().SelectDialog(id).is_ok())
        return;
    st.inThread = true;
    st.searchMode = st.optionsOpen = false;
    st.threadScroll = 0;
    st.reply = 0;
    st.inputLen = 0;
    sh.SetActiveCursor(0);
    const auto* draft = st.Controller().FindDraft(id);
    if (st.forwarding)
    {
        if (draft)
            st.notice = "Draft exists";
        else
        {
            st.inputLen = foundation::BufferWriter{st.input}.write(st.forwarded.view()).size();
            (void)st.Controller().SaveDraft(id, st.forwarded.view());
        }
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

void ExecTelegramOption(DesktopShell& sh, TelegramViewState& st) noexcept
{
    const auto p = st.optionsCursor;
    st.optionsOpen = false;
    auto& ctrl = st.Controller();
    std::array<const tg::TelegramDialog*, tg::TelegramChatController::kMaxDialogs> dlgs{};
    const auto n = CollectDialogs(ctrl, dlgs);
    const auto id = st.inThread ? ctrl.ActiveDialogId()
                                : (n ? dlgs[std::min(sh.ActiveCursor(), n - 1)]->dialogId : 0);
    const auto* d = ctrl.FindDialog(id);
    if (!d)
    {
        st.notice = "No chat selected";
        return;
    }
    if (p <= 1)
    {
        if (!st.inThread)
            OpenThread(sh, st, id);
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
        st.notice = "Choose chat, then confirm send";
    }
    else if (p == 2 || p == 3)
    {
        st.searchMode = true;
        st.searchTab = p == 2 ? 1 : 0;
        st.scope = id;
        st.inThread = false;
        ctrl.CloseDialog();
        sh.SetActiveCursor(0);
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

void HandleTelegramOptions(DesktopShell& sh, TelegramViewState& st, ShellKey k) noexcept
{
    if (k == ShellKey::Back || k == ShellKey::Menu)
    {
        st.optionsOpen = false;
    }
    else if (k == ShellKey::Enter)
    {
        ExecTelegramOption(sh, st);
    }
    else if (k == ShellKey::Up || k == ShellKey::Down)
    {
        st.optionsCursor = (st.optionsCursor + (k == ShellKey::Up ? 6U : 1U)) % 7U;
    }
}

void HandleSearchOrList(DesktopShell& sh, TelegramViewState& st, const ShellInputEvent& ev) noexcept
{
    const auto k = ev.key;
    if (st.searchMode)
    {
        if (k == ShellKey::Left || k == ShellKey::Right || k == ShellKey::Tab)
        {
            sh.SetActiveCursor(0);
            st.searchTab = static_cast<std::uint8_t>((st.searchTab + 1U) % 2U);
            return;
        }
        if (EditLineInput(st.searchQuery.data(), st.searchQuery.size(), st.searchLen, ev))
        {
            sh.SetActiveCursor(0U);
            return;
        }
        std::array<tg::SearchMatch, tg::TelegramChatController::kMaxMessages> hits{};
        const auto n = Search(st, hits);
        if (k == ShellKey::Enter && n > 0U)
        {
            const auto& hit = hits[std::min(sh.ActiveCursor(), n - 1)];
            OpenThread(sh, st, hit.dialogId, hit.messageId);
        }
        else
        {
            StepCursor(sh, k, n);
        }
        return;
    }
    if (k == ShellKey::Left || k == ShellKey::Right || k == ShellKey::Tab)
    {
        const auto count = st.Controller().FolderCount() + 1;
        st.tab = (st.tab + (k == ShellKey::Left ? count - 1 : 1)) % count;
        (void)st.Controller().SelectFolder(st.tab ? st.Controller().FolderAt(st.tab - 1)->folderId
                                                  : 0);
        SaveTelegram(sh, st);
        sh.SetActiveCursor(0U);
        return;
    }
    if (k == ShellKey::Char && (ev.ascii == '/' || (ev.ascii | 32) == 's'))
    {
        std::array<const tg::TelegramDialog*, tg::TelegramChatController::kMaxDialogs> list{};
        const auto count = CollectDialogs(st.Controller(), list);
        st.scope = count ? list[std::min(sh.ActiveCursor(), count - 1)]->dialogId : 0;
        st.searchTab = 0;
        st.searchMode = true;
        sh.SetActiveCursor(0U);
        return;
    }
    std::array<const tg::TelegramDialog*, tg::TelegramChatController::kMaxDialogs> dlgs{};
    const std::size_t n = CollectDialogs(st.Controller(), dlgs);
    const std::size_t cur = n ? std::min(sh.ActiveCursor(), n - 1U) : 0U;
    if (k == ShellKey::Enter && n > 0U)
    {
        OpenThread(sh, st, dlgs[cur]->dialogId);
    }
    else if (k == ShellKey::Char && n > 0U && (ev.ascii | 32) == 'm')
    {
        (void)st.Controller().SetDialogMuted(dlgs[cur]->dialogId, !dlgs[cur]->muted);
        SaveTelegram(sh, st);
    }
    else
    {
        StepCursor(sh, k, n);
        if (auto* ctx = sh.LiveContext(); ctx != nullptr && ctx->telegram != nullptr &&
                                          (k == ShellKey::Up || k == ShellKey::Down))
        {
            ctx->telegram->ScrollDialogs(k == ShellKey::Up ? -1 : 1);
        }
    }
}

} // namespace

static void HandleThread(DesktopShell& sh, TelegramViewState* st,
                         const ShellInputEvent& ev) noexcept
{
    const auto k = ev.key;
    if (st->inThread)
    {
        if (k == ShellKey::Up || k == ShellKey::Down)
        {
            std::array<const tg::TelegramMessage*, tg::TelegramChatController::kMaxMessages> msgs{};
            const std::size_t total =
                CollectThreadMessages(st->Controller(), st->Controller().ActiveDialogId(), msgs);
            const std::size_t maxSc = (total > kPageRows) ? (total - kPageRows) : 0U;
            st->threadScroll = (k == ShellKey::Up)
                                   ? std::min(st->threadScroll + 1U, maxSc)
                                   : ((st->threadScroll > 0U) ? (st->threadScroll - 1U) : 0U);
            if (auto* ctx = sh.LiveContext(); ctx != nullptr && ctx->telegram != nullptr)
            {
                ctx->telegram->ScrollMessages(k == ShellKey::Up ? -1 : 1);
            }
        }
        else if (EditLineInput(st->input.data(), st->input.size(), st->inputLen, ev))
        {
            if (st->inputLen > 127 || !st->Controller()
                                           .SaveDraft(st->Controller().ActiveDialogId(),
                                                      {st->input.data(), st->inputLen}, st->reply)
                                           .is_ok())
                st->notice = "Draft too long";
            else
                SaveTelegram(sh, *st);
        }
        else if (k == ShellKey::Enter && st->inputLen)
        {
            if (!DispatchTelegramOutgoing(sh, *st, st->Controller().ActiveDialogId(),
                                          {st->input.data(), st->inputLen}))
            {
                return;
            }
            st->threadScroll = 0U;
            st->reply = 0;
            st->inputLen = 0U;
            st->input[0U] = '\0';
        }
        return;
    }
}

void HandleTelegramInput(DesktopShell& sh, const ShellInputEvent& ev,
                         std::uint64_t /*nowMs*/) noexcept
{
    auto* box = sh.ActiveStateAs<live_comms::TelegramLiveBox>();
    if (box == nullptr)
    {
        return;
    }
    auto* st = &box->state;
    st->notice = {};
    const auto k = ev.key;
    if (st->optionsOpen)
    {
        return HandleTelegramOptions(sh, *st, k);
    }
    if ((!st->searchMode && k == ShellKey::Menu) ||
        (!st->inThread && !st->searchMode && k == ShellKey::Char && (ev.ascii | 32) == 'o'))
    {
        st->optionsOpen = true;
        st->optionsCursor = 0U;
        return;
    }
    if (k == ShellKey::Back)
    {
        if (st->inThread)
        {
            st->Controller().CloseDialog();
            SaveTelegram(sh, *st);
            st->inThread = false;
        }
        else if (st->forwarding)
            st->forwarding = false;
        else if (st->searchMode)
        {
            st->searchMode = false;
        }
        else
        {
            sh.ReturnHome();
        }
        sh.SetActiveCursor(0U);
        return;
    }
    if (st->inThread)
        return HandleThread(sh, st, ev);
    HandleSearchOrList(sh, *st, ev);
}

} // namespace gbx::apps::desktop_shell::views
