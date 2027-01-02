#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "DesktopShellTelegramActions.hpp"
#include "DesktopShellTelegramState.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace telegram_detail;

using live_comms::DispatchTelegramOutgoing;

void HandleTelegramOptions(DesktopShell& sh, TelegramViewState& st, ShellKey k) noexcept
{
    if (k == ShellKey::Back || k == ShellKey::Menu)
    {
        st.optionsOpen = false;
    }
    else if (k == ShellKey::Enter)
    {
        if (st.optionsCursor == 7 && sh.LiveContext() && sh.LiveContext()->telegramAuthAction)
        {
            auto& ctx = *sh.LiveContext();
            const bool logout = ctx.telegramAuth.state == TelegramAuthState::Authorized;
            st.qrMode = !logout;
            st.optionsOpen = false;
            (void)ctx.telegramAuthAction(ctx.hostCtx, logout ? 4U : 1U, {});
        }
        else
            ExecTelegramOption(sh, st);
    }
    else if (k == ShellKey::Up || k == ShellKey::Down)
    {
        const auto count =
            !st.inThread && sh.LiveContext() && sh.LiveContext()->telegramAuthAction ? 8U : 7U;
        st.optionsCursor = (st.optionsCursor + (k == ShellKey::Up ? count - 1U : 1U)) % count;
    }
}

void HandleSearchOrList(DesktopShell& sh, TelegramViewState& st, const ShellInputEvent& ev) noexcept
{
    const auto k = ev.key;
    if (st.searchMode)
    {
        if (!ev.edit.apply && (k == ShellKey::Left || k == ShellKey::Right || k == ShellKey::Tab))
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
        const auto id = count ? list[std::min(sh.ActiveCursor(), count - 1)]->dialogId : 0;
        return OpenSearch(sh, st, id, false);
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

void HandleTelegramInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* box = sh.ActiveStateAs<live_comms::TelegramLiveBox>();
    if (box == nullptr)
    {
        return;
    }
    auto* st = &box->state;
    if (st->qrMode)
    {
        if (auto* ctx = sh.LiveContext();
            ctx && ctx->telegramAuth.state == TelegramAuthState::Authorized)
            st->qrMode = false;
        else if (HandleTelegramQrInput(sh, *st, ev, nowMs))
            return;
    }
    st->notice = {};
    const auto k = ev.key;
    if (st->optionsOpen)
    {
        return HandleTelegramOptions(sh, *st, k);
    }
    if (k == ShellKey::Menu ||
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
            st->searchMode = st->fromSearch;
            return sh.SetActiveCursor(st->fromSearch ? st->searchCursor : st->listCursor);
        }
        else if (st->forwarding)
            st->forwarding = false;
        else if (st->searchMode)
        {
            st->searchMode = false;
            return sh.SetActiveCursor(st->listCursor);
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
