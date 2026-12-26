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
using api::graphics::e72::E72FontFace;
using api::graphics::e72::E72IconId;
using api::graphics::e72::E72IconSize;
using api::user_interface::tree::kInvalidNode;

constexpr std::uint8_t kSearchTab = 3U;
constexpr std::size_t kPageRows = 4U;

struct TelegramViewState
{
    tg::TelegramChatController ctrl{};
    std::uint8_t tab{0U};
    bool inThread{false};
    std::array<char, 96U> input{};
    std::size_t inputLen{0U};
    std::array<char, 40U> searchQuery{};
    std::size_t searchLen{0U};
};

void AddChatHdr(UiBuilder& b, NodeId body, std::int16_t h, std::string_view title,
                std::string_view meta) noexcept
{
    if (const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, h, UiSizeMode::Fixed);
        hdr != kInvalidNode)
    {
        b.Tree().Node(hdr).icon = E72IconId::Telegram;
        b.SetTexts(hdr, title, meta);
    }
}

void AddTgRow(UiBuilder& b, NodeId list, std::string_view title, std::string_view badge, bool sel,
              bool large) noexcept
{
    const NodeId r = b.AddNode(list, UiNodeKind::ListRow, 36, UiSizeMode::Fixed);
    if (r == kInvalidNode)
    {
        return;
    }
    auto& rn = b.Tree().Node(r);
    rn.icon = E72IconId::Telegram;
    rn.iconSize = large ? E72IconSize::S32 : E72IconSize::S16;
    rn.font = large ? E72FontFace::Row17 : E72FontFace::Title16;
    rn.i0 = 1;
    rn.i1 = 1;
    if (sel)
    {
        rn.flags |= api::user_interface::tree::kFlagSelected;
    }
    b.SetTexts(r, title, badge);
}

std::size_t CollectDialogs(const tg::TelegramChatController& ctrl,
                           std::span<const tg::TelegramDialog*> out) noexcept
{
    const std::uint16_t folder = ctrl.ActiveFolderId();
    std::size_t count = 0U;
    for (int pass = 0; pass < 2; ++pass)
    {
        for (std::size_t i = 0U; i < ctrl.DialogCount() && count < out.size(); ++i)
        {
            const auto* dlg = ctrl.DialogAt(i);
            if (dlg != nullptr && dlg->pinned == (pass == 0) &&
                (folder == 0U || dlg->folderId == folder))
            {
                out[count++] = dlg;
            }
        }
    }
    return count;
}

std::string_view ReceiptLabel(tg::DeliveryReceipt receipt, bool outgoing) noexcept
{
    static constexpr std::array<std::string_view, 5U> kLabels{"WAIT", "SEND", "OK", "READ", "FAIL"};
    const auto idx = static_cast<std::size_t>(receipt);
    return (outgoing && idx < kLabels.size()) ? kLabels[idx] : "IN";
}

void FormatBadge(const tg::TelegramDialog& dlg, std::span<char, 20U> out) noexcept
{
    foundation::BufferWriter w{out};
    if (dlg.pinned || dlg.muted)
    {
        w.write(dlg.pinned ? "P" : "M").write(dlg.unreadCount > 0U ? " " : "");
    }
    if (dlg.unreadCount > 0U)
    {
        w.write_u64(dlg.unreadCount);
    }
    else if (!dlg.pinned && !dlg.muted)
    {
        w.write(dlg.hasQueuedOutbox ? "OUT" : "OK");
    }
}

void OpenThread(DesktopShell& shell, TelegramViewState& st, std::int64_t id) noexcept
{
    if (st.ctrl.SelectDialog(id).is_ok())
    {
        st.inThread = true;
        st.input[0U] = '\0';
        st.inputLen = 0U;
        shell.SetActiveCursor(0U);
    }
}

void BuildDialogList(const DesktopShell& shell, const TelegramViewState& st, UiBuilder& b,
                     NodeId body) noexcept
{
    AddTabStrip(b, body, {"All", "Work", "Mesh", "Search"}, st.tab);
    std::array<char, 28U> meta{};
    foundation::BufferWriter hw{meta};
    hw.write_u64(st.ctrl.TotalUnmutedUnread()).write(" unread");
    AddChatHdr(b, body, 26, "Telegram", hw.view());
    std::array<const tg::TelegramDialog*, tg::TelegramChatController::kMaxDialogs> dlgs{};
    const std::size_t total = CollectDialogs(st.ctrl, dlgs);
    const std::size_t cur = (total > 0U) ? std::min(shell.ActiveCursor(), total - 1U) : 0U;
    const std::size_t first = (cur >= kPageRows) ? (cur - kPageRows + 1U) : 0U;
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    for (std::size_t r = 0U; r < kPageRows && (first + r) < total; ++r)
    {
        std::array<char, 20U> badge{};
        FormatBadge(*dlgs[first + r], badge);
        AddTgRow(b, list, dlgs[first + r]->title.view(), badge.data(), (first + r) == cur, true);
    }
    if (total > kPageRows)
    {
        if (const NodeId sb = b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 74, 6, 138);
            sb != kInvalidNode)
        {
            b.Tree().Node(sb).i0 = static_cast<std::int32_t>(kPageRows);
            b.Tree().Node(sb).i1 = static_cast<std::int32_t>(total);
            b.Tree().Node(sb).i2 = static_cast<std::int32_t>(first);
        }
    }
}

void BuildThread(const TelegramViewState& st, UiBuilder& b, NodeId body) noexcept
{
    const auto* dlg = st.ctrl.FindDialog(st.ctrl.ActiveDialogId());
    const bool saved = (dlg != nullptr && dlg->kind == tg::DialogKind::SavedMessages);
    AddChatHdr(b, body, 24, dlg ? dlg->title.view() : "Chat",
               saved ? "Saved · Local" : "MTProto · Online");
    const NodeId feed = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    std::array<const tg::TelegramMessage*, tg::TelegramChatController::kMaxMessages> msgs{};
    std::size_t total = 0U;
    for (std::size_t i = 0U; dlg != nullptr && i < st.ctrl.MessageCount() && total < msgs.size();
         ++i)
    {
        if (const auto* m = st.ctrl.MessageAt(i); m != nullptr && m->dialogId == dlg->dialogId)
        {
            msgs[total++] = m;
        }
    }
    for (std::size_t i = (total > kPageRows) ? (total - kPageRows) : 0U; i < total; ++i)
    {
        const auto* msg = msgs[i];
        std::array<char, 20U> meta{};
        foundation::BufferWriter mw{meta};
        const auto mins = static_cast<std::uint64_t>(msg->messageId % 60LL);
        mw.write(mins < 10U ? "18:0" : "18:")
            .write_u64(mins)
            .write(" ")
            .write(ReceiptLabel(msg->receipt, msg->outgoing));
        b.SetTexts(b.AddNode(feed, UiNodeKind::ChatMessage, 36, UiSizeMode::Fixed),
                   msg->outgoing ? "You" : msg->sender.view(), mw.view(), msg->text.view());
    }
    std::array<char, 108U> inpBuf{};
    foundation::BufferWriter iw{inpBuf};
    iw.write("Msg> ").write({st.input.data(), st.inputLen}).write("_");
    b.SetTexts(b.AddNode(body, UiNodeKind::TextInput, 24, UiSizeMode::Fixed), iw.view());
}

void BuildSearch(const DesktopShell& shell, const TelegramViewState& st, UiBuilder& b,
                 NodeId body) noexcept
{
    AddTabStrip(b, body, {"All", "Work", "Mesh", "Search"}, st.tab);
    const std::string_view q{st.searchQuery.data(), st.searchLen};
    std::array<char, 48U> qBuf{};
    foundation::BufferWriter qw{qBuf};
    qw.write(q.empty() ? "Search chats..." : q).write(q.empty() ? "" : "_");
    b.SetTexts(b.AddNode(body, UiNodeKind::SearchBar, 26, UiSizeMode::Fixed), qw.view());
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    std::array<tg::SearchMatch, tg::TelegramChatController::kMaxMessages> hits{};
    const std::size_t n = q.empty() ? 0U : st.ctrl.SearchLocal(q, hits);
    if (n == 0U)
    {
        const std::string_view hint = q.empty() ? "Type to filter dialogs & msgs" : "No matches";
        b.SetTexts(b.AddNode(list, UiNodeKind::ListRow, 36, UiSizeMode::Fixed), hint, "");
        return;
    }
    const std::size_t cur = std::min(shell.ActiveCursor(), n - 1U);
    const std::size_t first = (cur >= kPageRows) ? (cur - kPageRows + 1U) : 0U;
    for (std::size_t r = 0U; r < kPageRows && (first + r) < n; ++r)
    {
        const auto& m = hits[first + r];
        const auto* dlg = st.ctrl.FindDialog(m.dialogId);
        const auto* msg = m.isDialogTitle ? nullptr : st.ctrl.FindMessage(m.messageId);
        const std::string_view txt =
            m.isDialogTitle ? (dlg ? dlg->title.view() : "") : (msg ? msg->text.view() : "");
        AddTgRow(b, list, txt, m.isDialogTitle ? "CHAT" : "MSG", (first + r) == cur, false);
    }
}

void HandleSearchInput(DesktopShell& shell, TelegramViewState& st,
                       const ShellInputEvent& ev) noexcept
{
    if (EditLineInput(st.searchQuery.data(), st.searchQuery.size(), st.searchLen, ev))
    {
        shell.SetActiveCursor(0U);
        return;
    }
    std::array<tg::SearchMatch, tg::TelegramChatController::kMaxMessages> hits{};
    const std::size_t n =
        (st.searchLen > 0U) ? st.ctrl.SearchLocal({st.searchQuery.data(), st.searchLen}, hits) : 0U;
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        StepCursor(shell, ev.key, n);
    }
    else if (ev.key == ShellKey::Enter && n > 0U)
    {
        OpenThread(shell, st, hits[std::min(shell.ActiveCursor(), n - 1U)].dialogId);
    }
}

void HandleListInput(DesktopShell& shell, TelegramViewState& st, const ShellInputEvent& ev) noexcept
{
    std::array<const tg::TelegramDialog*, tg::TelegramChatController::kMaxDialogs> dlgs{};
    const std::size_t n = CollectDialogs(st.ctrl, dlgs);
    const std::size_t cur = (n > 0U) ? std::min(shell.ActiveCursor(), n - 1U) : 0U;
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        StepCursor(shell, ev.key, n);
    }
    else if (ev.key == ShellKey::Enter && n > 0U)
    {
        OpenThread(shell, st, dlgs[cur]->dialogId);
    }
    else if (ev.key == ShellKey::Char && n > 0U && (ev.ascii == 'p' || ev.ascii == 'P'))
    {
        (void)st.ctrl.SetDialogPinned(dlgs[cur]->dialogId, !dlgs[cur]->pinned);
    }
    else if (ev.key == ShellKey::Char && n > 0U && (ev.ascii == 'm' || ev.ascii == 'M'))
    {
        (void)st.ctrl.SetDialogMuted(dlgs[cur]->dialogId, !dlgs[cur]->muted);
    }
}

} // namespace

void InitTelegramView(DesktopShell& shell, std::uint64_t /*nowMs*/) noexcept
{
    auto& c = shell.EmplaceActiveState<TelegramViewState>()->ctrl;
    (void)c.AddFolder(1U, "Work");
    (void)c.AddFolder(2U, "Mesh");
    (void)c.AddDialog(101LL, 1U, tg::DialogKind::DirectUser, "Relay Ops", true, false);
    (void)c.AddDialog(102LL, 2U, tg::DialogKind::Group, "T-Deck Builders", true, false);
    (void)c.AddDialog(103LL, 2U, tg::DialogKind::Group, "Field Dispatch", false, false);
    (void)c.AddDialog(104LL, 1U, tg::DialogKind::Channel, "Gearbox News", false, true);
    (void)c.AddDialog(105LL, 0U, tg::DialogKind::SavedMessages, "Saved Notes", false, false);
    (void)c.IngestIncoming(101LL, "Ops", "Bridge online, RTT 18ms.");
    if (const auto id = c.QueueOutgoing(101LL, "Copy, switching to EU868."); id.has_value())
    {
        (void)c.UpdateReceipt(*id, tg::DeliveryReceipt::Read);
    }
    (void)c.IngestIncoming(101LL, "Ops", "Telemetry check at 19:00.");
    (void)c.IngestIncoming(102LL, "Mika", "New E72 font build ready");
    (void)c.IngestIncoming(102LL, "Den", "Flash test OK on T-Deck+");
    (void)c.IngestIncoming(103LL, "Base-01", "Scout-3 moved to ridge");
    (void)c.IngestIncoming(104LL, "Gearbox", "v0.6 UI tree landed");
    if (const auto id = c.QueueOutgoing(105LL, "EU868 Ch0 freq 869.525"); id.has_value())
    {
        (void)c.UpdateReceipt(*id, tg::DeliveryReceipt::Delivered);
    }
    (void)c.SelectFolder(0U);
}

void HandleTelegramInput(DesktopShell& shell, const ShellInputEvent& ev,
                         std::uint64_t /*nowMs*/) noexcept
{
    auto* st = shell.ActiveStateAs<TelegramViewState>();
    if (st == nullptr || (!st->inThread && ev.key == ShellKey::Back))
    {
        if (ev.key == ShellKey::Back)
        {
            shell.ReturnHome();
        }
        return;
    }
    if (st->inThread)
    {
        if (ev.key == ShellKey::Back)
        {
            st->inThread = false;
            shell.SetActiveCursor(0U);
        }
        else if (!EditLineInput(st->input.data(), st->input.size(), st->inputLen, ev) &&
                 ev.key == ShellKey::Enter && st->inputLen > 0U)
        {
            (void)st->ctrl.QueueOutgoing(st->ctrl.ActiveDialogId(),
                                         {st->input.data(), st->inputLen});
            st->input[0U] = '\0';
            st->inputLen = 0U;
        }
        return;
    }
    if (ev.key == ShellKey::Left || ev.key == ShellKey::Right || ev.key == ShellKey::Tab)
    {
        st->tab = static_cast<std::uint8_t>((st->tab + (ev.key == ShellKey::Left ? 3U : 1U)) % 4U);
        (void)st->ctrl.SelectFolder((st->tab == 1U) ? 1U : ((st->tab == 2U) ? 2U : 0U));
        shell.SetActiveCursor(0U);
        return;
    }
    st->tab == kSearchTab ? HandleSearchInput(shell, *st, ev) : HandleListInput(shell, *st, ev);
}

void BuildTelegramNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = shell.ActiveStateAs<TelegramViewState>();
    if (st == nullptr)
    {
        AddChatHdr(b, body, 26, "Telegram", "OFF");
        return;
    }
    if (st->inThread)
    {
        BuildThread(*st, b, body);
        return;
    }
    st->tab == kSearchTab ? BuildSearch(shell, *st, b, body) : BuildDialogList(shell, *st, b, body);
}

} // namespace gbx::apps::desktop_shell::views
