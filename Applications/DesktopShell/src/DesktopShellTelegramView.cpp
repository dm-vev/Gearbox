#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>
#include <span>

#include "gbx/Applications/TelegramCommunicator/TelegramChatController.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

namespace tg = telegram_communicator;
using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using SV = std::string_view;

constexpr std::size_t kPageRows = 4U;
constexpr std::array<SV, 7U> kTgOpts{"Reply",     "Forward",      "Voice note", "Attach from SD",
                                     "Mute chat", "Contact info", "Delete chat"};
constexpr std::array<SV, 4U> kDialogTimes{"10:09", "10:02", "9:48", "9:31"};

struct TelegramViewState
{
    tg::TelegramChatController ctrl{};
    std::uint8_t tab{0U}, searchTab{0U};
    bool inThread{false}, searchMode{false}, optionsOpen{false};
    std::size_t optionsCursor{0U}, inputLen{0U}, searchLen{0U};
    std::array<char, 96U> input{};
    std::array<char, 40U> searchQuery{};
};

std::uint16_t AvatarForDialog(std::int64_t dialogId) noexcept
{
    return static_cast<std::uint16_t>(std::clamp<std::int64_t>(dialogId - 101LL, 0LL, 3LL));
}

void AddTgRow(UiBuilder& b, NodeId p, std::uint16_t avatarIdx, SV t0, SV t1, SV t2, bool sel,
              std::int32_t pill) noexcept
{
    const NodeId r = b.AddNode(p, UiNodeKind::ListRow, 42, UiSizeMode::Fixed);
    auto& rn = b.Tree().Node(r);
    rn.font = E72FontFace::Bold14;
    rn.i0 = 1;
    rn.i1 = 2;
    rn.i2 = pill;
    rn.customColor = avatarIdx;
    rn.flags |= static_cast<std::uint8_t>(kFlagDarkBg | (sel ? kFlagSelected : kFlagNone) |
                                          (pill > 0 ? kFlagAccent : kFlagNone));
    b.SetTexts(r, t0, t1, t2);
}

std::size_t CollectDialogs(const tg::TelegramChatController& ctrl,
                           std::span<const tg::TelegramDialog*> out) noexcept
{
    const std::uint16_t folder = ctrl.ActiveFolderId();
    std::size_t n = 0U;
    for (int pass = 0; pass < 2; ++pass)
    {
        for (std::size_t i = 0U; i < ctrl.DialogCount() && n < out.size(); ++i)
        {
            if (const auto* d = ctrl.DialogAt(i);
                d && d->pinned == (pass == 0) && (folder == 0U || d->folderId == folder))
            {
                out[n++] = d;
            }
        }
    }
    return n;
}

void OpenThread(DesktopShell& shell, TelegramViewState& st, std::int64_t id) noexcept
{
    if (st.ctrl.SelectDialog(id).is_ok())
    {
        st.inThread = true;
        st.searchMode = st.optionsOpen = false;
        st.input[0U] = '\0';
        st.inputLen = 0U;
        shell.SetActiveCursor(0U);
    }
}

void BuildDialogList(const DesktopShell& shell, const TelegramViewState& st, UiBuilder& b,
                     NodeId body) noexcept
{
    AddTabStrip(b, body, {"All", "Work", "Channels"}, st.tab, false);
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    std::array<const tg::TelegramDialog*, tg::TelegramChatController::kMaxDialogs> dlgs{};
    const std::size_t total = CollectDialogs(st.ctrl, dlgs);
    const std::size_t cur = total ? std::min(shell.ActiveCursor(), total - 1U) : 0U;
    const std::size_t first = (cur >= kPageRows) ? (cur - kPageRows + 1U) : 0U;
    for (std::size_t r = 0U; r < kPageRows && (first + r) < total; ++r)
    {
        const auto& d = *dlgs[first + r];
        const auto av = AvatarForDialog(d.dialogId);
        const std::int32_t unread = d.muted ? 0
                                            : ((d.dialogId == 102LL && d.unreadCount == 1U)
                                                   ? 12
                                                   : static_cast<std::int32_t>(d.unreadCount));
        AddTgRow(b, paper, av, d.title.view(), d.muted ? "Muted" : kDialogTimes[av],
                 d.lastPreview.view(), (first + r) == cur, unread);
    }
}

void BuildThread(const TelegramViewState& st, UiBuilder& b, NodeId body) noexcept
{
    const auto* dlg = st.ctrl.FindDialog(st.ctrl.ActiveDialogId());
    std::array<char, 48U> hBuf{};
    const SV title = dlg ? foundation::BufferWriter{hBuf}
                               .write(dlg->title.view())
                               .write(dlg->kind == tg::DialogKind::DirectUser ? " · online" : "")
                               .view()
                         : SV{"Alexey · online"};
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 25, UiSizeMode::Fixed);
    auto& hn = b.Tree().Node(hdr);
    hn.flags |= kFlagDarkBg;
    hn.i0 = dlg ? static_cast<std::int32_t>(AvatarForDialog(dlg->dialogId)) : 0;
    b.SetTexts(hdr, title, (dlg && dlg->muted) ? "Muted" : "");
    const NodeId feed = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    std::array<const tg::TelegramMessage*, tg::TelegramChatController::kMaxMessages> msgs{};
    std::size_t total = 0U;
    for (std::size_t i = 0U; dlg && i < st.ctrl.MessageCount() && total < msgs.size(); ++i)
    {
        if (const auto* m = st.ctrl.MessageAt(i); m && m->dialogId == dlg->dialogId)
        {
            msgs[total++] = m;
        }
    }
    for (std::size_t i = (total > kPageRows) ? (total - kPageRows) : 0U; i < total; ++i)
    {
        const auto* msg = msgs[i];
        const NodeId row = b.AddNode(feed, UiNodeKind::ChatMessage, 34, UiSizeMode::Fixed);
        b.Tree().Node(row).flags |=
            static_cast<std::uint8_t>(kFlagExpanded | (msg->outgoing ? kFlagAccent : kFlagNone));
        std::array<char, 12U> tBuf{};
        const auto mOff = static_cast<std::uint64_t>((5LL + msg->messageId) % 60LL);
        b.SetTexts(row, msg->outgoing ? "You" : msg->sender.view(),
                   foundation::BufferWriter{tBuf}
                       .write(mOff < 10U ? "10:0" : "10:")
                       .write_u64(mOff)
                       .view(),
                   msg->text.view());
    }
    const NodeId inp = b.AddNode(body, UiNodeKind::TextInput, 30, UiSizeMode::Fixed);
    b.Tree().Node(inp).flags |= static_cast<std::uint8_t>(kFlagSelected | kFlagAccent);
    b.SetTexts(inp, {st.input.data(), st.inputLen}, "Write a message...");
}

void BuildSearch(const DesktopShell& shell, const TelegramViewState& st, UiBuilder& b,
                 NodeId body) noexcept
{
    AddTabStrip(b, body, {"Global", "In chat"}, st.searchTab, false);
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    const SV q{st.searchQuery.data(), st.searchLen};
    std::array<tg::SearchMatch, tg::TelegramChatController::kMaxMessages> hits{};
    const std::size_t n = st.ctrl.SearchLocal(q.empty() ? "relay" : q, hits);
    const std::size_t cur = n ? std::min(shell.ActiveCursor(), n - 1U) : 0U;
    const std::size_t first = (cur >= 3U) ? (cur - 2U) : 0U;
    for (std::size_t r = 0U; r < 3U && (first + r) < n; ++r)
    {
        const auto& hit = hits[first + r];
        const auto* dlg = st.ctrl.FindDialog(hit.dialogId);
        const auto* msg = hit.isDialogTitle ? nullptr : st.ctrl.FindMessage(hit.messageId);
        AddTgRow(b, paper, dlg ? AvatarForDialog(dlg->dialogId) : 3U,
                 dlg ? dlg->title.view() : "Chat", hit.isDialogTitle ? "CHAT" : "10:07",
                 msg ? msg->text.view() : "Matching dialog", (first + r) == cur, 0);
    }
    const NodeId sb = b.AddNode(body, UiNodeKind::SearchBar, 26, UiSizeMode::Fixed);
    b.Tree().Node(sb).flags |= kFlagSelected;
    b.SetTexts(sb, q, "Search relay...");
}

void ExecTgOption(DesktopShell& shell, TelegramViewState& st) noexcept
{
    const std::size_t p = st.optionsCursor;
    st.optionsOpen = false;
    std::array<const tg::TelegramDialog*, tg::TelegramChatController::kMaxDialogs> dlgs{};
    const std::size_t n = CollectDialogs(st.ctrl, dlgs);
    const std::int64_t tid =
        st.inThread ? st.ctrl.ActiveDialogId()
                    : (n ? dlgs[std::min(shell.ActiveCursor(), n - 1U)]->dialogId : 101LL);
    const auto* d = st.ctrl.FindDialog(tid);
    if (p == 0U && !st.inThread)
    {
        return OpenThread(shell, st, tid);
    }
    if (p == 1U)
    {
        st.searchMode = true;
        st.inThread = false;
        return shell.SetActiveCursor(0U);
    }
    if ((p == 2U || p == 3U) && st.inThread)
    {
        (void)st.ctrl.QueueOutgoing(tid, p == 2U ? "[Voice note 0:04]" : "[SD: relay_log.txt]");
    }
    else if ((p == 4U || p == 5U) && d)
    {
        p == 4U ? static_cast<void>(st.ctrl.SetDialogMuted(tid, !d->muted))
                : static_cast<void>(st.ctrl.SetDialogPinned(tid, !d->pinned));
    }
    else if (p == 6U)
    {
        (void)st.ctrl.ClearDraft(tid);
        st.inThread = false;
    }
}

void HandleSearchOrList(DesktopShell& shell, TelegramViewState& st,
                        const ShellInputEvent& ev) noexcept
{
    const auto k = ev.key;
    if (st.searchMode)
    {
        if (k == ShellKey::Left || k == ShellKey::Right || k == ShellKey::Tab)
        {
            st.searchTab = static_cast<std::uint8_t>((st.searchTab + 1U) % 2U);
            return;
        }
        if (EditLineInput(st.searchQuery.data(), st.searchQuery.size(), st.searchLen, ev))
        {
            shell.SetActiveCursor(0U);
            return;
        }
        std::array<tg::SearchMatch, tg::TelegramChatController::kMaxMessages> hits{};
        const SV q{st.searchQuery.data(), st.searchLen};
        const std::size_t n = st.ctrl.SearchLocal(q.empty() ? "relay" : q, hits);
        (k == ShellKey::Enter && n)
            ? OpenThread(shell, st, hits[std::min(shell.ActiveCursor(), n - 1U)].dialogId)
            : StepCursor(shell, k, n);
        return;
    }
    if (k == ShellKey::Left || k == ShellKey::Right || k == ShellKey::Tab)
    {
        st.tab = static_cast<std::uint8_t>((st.tab + (k == ShellKey::Left ? 2U : 1U)) % 3U);
        (void)st.ctrl.SelectFolder(st.tab == 1U ? 1U : (st.tab == 2U ? 2U : 0U));
        shell.SetActiveCursor(0U);
        return;
    }
    if (k == ShellKey::Char && (ev.ascii == '/' || (ev.ascii | 32) == 's'))
    {
        st.searchMode = true;
        shell.SetActiveCursor(0U);
        return;
    }
    std::array<const tg::TelegramDialog*, tg::TelegramChatController::kMaxDialogs> dlgs{};
    const std::size_t n = CollectDialogs(st.ctrl, dlgs);
    const std::size_t cur = n ? std::min(shell.ActiveCursor(), n - 1U) : 0U;
    (k == ShellKey::Enter && n)
        ? OpenThread(shell, st, dlgs[cur]->dialogId)
        : ((k == ShellKey::Char && n && (ev.ascii | 32) == 'm')
               ? static_cast<void>(st.ctrl.SetDialogMuted(dlgs[cur]->dialogId, !dlgs[cur]->muted))
               : StepCursor(shell, k, n));
}

} // namespace

void InitTelegramView(DesktopShell& shell, std::uint64_t /*nowMs*/) noexcept
{
    auto& c = shell.EmplaceActiveState<TelegramViewState>()->ctrl;
    (void)c.AddFolder(1U, "Work");
    (void)c.AddFolder(2U, "Channels");
    (void)c.AddDialog(101LL, 1U, tg::DialogKind::DirectUser, "Alexey", false, false);
    (void)c.AddDialog(102LL, 1U, tg::DialogKind::Group, "Relay crew", false, false);
    (void)c.AddDialog(103LL, 0U, tg::DialogKind::DirectUser, "Nina", false, false);
    (void)c.AddDialog(104LL, 2U, tg::DialogKind::Channel, "Telegram", false, false);
    const auto q1 = c.QueueOutgoing(101LL, "Can you hear me?");
    (void)c.UpdateReceipt(q1.has_value() ? *q1 : 0LL, tg::DeliveryReceipt::Read);
    (void)c.IngestIncoming(101LL, "Alexey", "No. Is the relay on?");
    const auto q2 = c.QueueOutgoing(101LL, "It is now. Try channel 3.");
    (void)c.UpdateReceipt(q2.has_value() ? *q2 : 0LL, tg::DeliveryReceipt::Read);
    (void)c.IngestIncoming(101LL, "Alexey", "Loud and clear!");
    (void)c.IngestIncoming(102LL, "Mira", "Mira: Meet at the north gate.");
    (void)c.IngestIncoming(103LL, "Nina", "I left the relay at the cabin.");
    (void)c.IngestIncoming(103LL, "Nina", "I sent you the route.");
    (void)c.SelectDialog(103LL);
    (void)c.IngestIncoming(104LL, "Telegram", "New sign-in on your laptop.");
    (void)c.SelectFolder(0U);
}

void HandleTelegramInput(DesktopShell& shell, const ShellInputEvent& ev,
                         std::uint64_t /*nowMs*/) noexcept
{
    auto* st = shell.ActiveStateAs<TelegramViewState>();
    if (!st)
    {
        return;
    }
    const auto k = ev.key;
    if (st->optionsOpen)
    {
        (k == ShellKey::Back || k == ShellKey::Menu)
            ? static_cast<void>(st->optionsOpen = false)
            : (k == ShellKey::Enter
                   ? ExecTgOption(shell, *st)
                   : (k == ShellKey::Up || k == ShellKey::Down
                          ? static_cast<void>(
                                st->optionsCursor =
                                    (st->optionsCursor + (k == ShellKey::Up ? 6U : 1U)) % 7U)
                          : static_cast<void>(0)));
        return;
    }
    if (k == ShellKey::Menu ||
        (!st->inThread && !st->searchMode && k == ShellKey::Char && (ev.ascii | 32) == 'o'))
    {
        st->optionsOpen = true;
        st->optionsCursor = 0U;
    }
    else if (k == ShellKey::Back)
    {
        st->inThread
            ? static_cast<void>(st->inThread = false)
            : (st->searchMode ? static_cast<void>(st->searchMode = false) : shell.ReturnHome());
        shell.SetActiveCursor(0U);
    }
    else if (st->inThread)
    {
        if (!EditLineInput(st->input.data(), st->input.size(), st->inputLen, ev) &&
            k == ShellKey::Enter && st->inputLen > 0U)
        {
            (void)st->ctrl.QueueOutgoing(st->ctrl.ActiveDialogId(),
                                         {st->input.data(), st->inputLen});
            st->input[0U] = '\0';
            st->inputLen = 0U;
        }
    }
    else
    {
        HandleSearchOrList(shell, *st, ev);
    }
}

void BuildTelegramNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    if (const auto* st = shell.ActiveStateAs<TelegramViewState>(); st)
    {
        st->inThread ? BuildThread(*st, b, body)
                     : (st->searchMode ? BuildSearch(shell, *st, b, body)
                                       : BuildDialogList(shell, *st, b, body));
        if (st->optionsOpen)
        {
            AddPopupOverlay(b, body, kTgOpts, st->optionsCursor, 4, 163);
        }
    }
}

} // namespace gbx::apps::desktop_shell::views
