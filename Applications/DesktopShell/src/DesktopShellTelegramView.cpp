#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "DesktopShellCommsLive.hpp"
#include "DesktopShellTelegramState.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using namespace telegram_detail;
using SV = std::string_view;

constexpr std::array<SV, 5U> kDialogTimes{"10:09", "10:02", "9:48", "9:31", "9:15"};

struct DialogSeed
{
    std::int64_t id;
    std::uint16_t folder;
    tg::DialogKind kind;
    SV title;
};

struct MessageSeed
{
    std::int64_t dialogId;
    bool outgoing;
    SV sender;
    SV text;
};

constexpr std::array<DialogSeed, 5U> kDialogSeeds{{
    {101LL, 1U, tg::DialogKind::DirectUser, "Alexey"},
    {102LL, 1U, tg::DialogKind::Group, "Relay crew"},
    {103LL, 0U, tg::DialogKind::DirectUser, "Nina"},
    {104LL, 2U, tg::DialogKind::Channel, "Telegram"},
    {105LL, 1U, tg::DialogKind::Group, "Base Camp"},
}};

constexpr std::array<MessageSeed, 9U> kMessageSeeds{{
    {101LL, true, "", "Checking ridge antenna."},
    {101LL, false, "Alexey", "Copy, battery at 86%."},
    {101LL, true, "", "Can you hear me?"},
    {101LL, false, "Alexey", "No. Is the relay on?"},
    {101LL, true, "", "It is now. Try channel 3."},
    {101LL, false, "Alexey", "Loud and clear!"},
    {102LL, false, "Mira", "Mira: Meet at the north gate."},
    {104LL, false, "Telegram", "New sign-in on your laptop."},
    {105LL, false, "Ops", "Weather window clear till 18:00."},
}};

std::uint16_t AvatarForDialog(std::int64_t id) noexcept
{
    return static_cast<std::uint16_t>(std::clamp<std::int64_t>(id - 101LL, 0LL, 3LL));
}

void AddTelegramScrollbar(UiBuilder& b, NodeId body, std::int16_t y, std::int16_t h,
                          std::size_t total, std::size_t pos) noexcept
{
    if (const NodeId sb = b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, y, 6, h);
        sb != kInvalidNode)
    {
        auto& n = b.Tree().Node(sb);
        n.i0 = static_cast<std::int32_t>(kPageRows);
        n.i1 = std::max<std::int32_t>(static_cast<std::int32_t>(total), 4);
        n.i2 = static_cast<std::int32_t>(pos);
    }
}

void AddTelegramRow(UiBuilder& b, NodeId p, std::uint16_t av, SV t0, SV t1, SV t2, bool sel,
                    std::int32_t pill) noexcept
{
    const NodeId r = b.AddNode(p, UiNodeKind::ListRow, 42, UiSizeMode::Fixed);
    auto& rn = b.Tree().Node(r);
    rn.font = E72FontFace::Bold14;
    rn.i0 = 1;
    rn.i1 = av == UINT16_MAX ? 1 : 2;
    if (av == UINT16_MAX)
    {
        rn.icon = E72IconId::Telegram;
        rn.iconSize = E72IconSize::S24;
    }
    rn.i2 = pill;
    rn.customColor = av;
    rn.flags |= static_cast<std::uint8_t>(kFlagDarkBg | (sel ? kFlagSelected : kFlagNone) |
                                          (pill > 0 ? kFlagAccent : kFlagNone));
    b.SetTexts(r, t0, t1, t2);
}

void BuildDialogList(const DesktopShell& sh, const TelegramViewState& st, UiBuilder& b,
                     NodeId body) noexcept
{
    const auto* ctx = sh.LiveContext();
    const bool isLive = (ctx != nullptr && ctx->telegram != nullptr);
    AddTabStrip(b, body, {"All"}, st.tab, false);
    auto& tabs = SharedScratch().tabs;
    for (std::size_t i = 0; i < st.Controller().FolderCount() && tabs.count < tabs.labels.size();
         ++i)
        tabs.labels[tabs.count++] = st.Controller().FolderAt(i)->title.view();
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    std::array<const tg::TelegramDialog*, tg::TelegramChatController::kMaxDialogs> dlgs{};
    const std::size_t total = CollectDialogs(st.Controller(), dlgs);
    if (isLive && total == 0U)
    {
        const NodeId empty = b.AddNode(paper, UiNodeKind::Label, 40, UiSizeMode::Fixed);
        auto& en = b.Tree().Node(empty);
        en.flags |= kFlagDarkBg;
        en.align = E72TextAlign::Center;
        const bool up = ctx->bridgeStatus.bridgeConnected;
        b.SetTexts(empty, up ? sh.Tr("Bridge online · no chats", "Мост онлайн · нет чатов")
                             : sh.Tr("Bridge offline · no cache", "Мост офлайн · нет кэша"));
        AddTelegramScrollbar(b, body, 48, 166, 0U, 0U);
        return;
    }
    const std::size_t cur = total ? std::min(sh.ActiveCursor(), total - 1U) : 0U;
    const std::size_t first = (cur >= kPageRows) ? (cur - kPageRows + 1U) : 0U;
    for (std::size_t r = 0U; r < kPageRows && (first + r) < total; ++r)
    {
        const auto& d = *dlgs[first + r];
        SV rightLabel{};
        std::int32_t unread = static_cast<std::int32_t>(d.unreadCount);
        if (isLive)
        {
            rightLabel = d.muted                             ? "Muted"
                         : d.hasQueuedOutbox                 ? "Outbox"
                         : ctx->bridgeStatus.bridgeConnected ? "Live"
                                                             : "Offline";
            unread = d.muted ? 0 : static_cast<std::int32_t>(d.unreadCount);
        }
        else
        {
            const auto ti =
                static_cast<std::size_t>(std::clamp<std::int64_t>(d.dialogId - 101LL, 0, 4));
            rightLabel = d.muted ? SV{"Muted"} : kDialogTimes[ti];
            unread = d.muted ? 0
                             : ((d.dialogId == 102LL && d.unreadCount == 1U)
                                    ? 12
                                    : ((d.dialogId == 101LL && d.unreadCount == 0U &&
                                        st.Controller().ActiveDialogId() != 101LL)
                                           ? 2
                                           : static_cast<std::int32_t>(d.unreadCount)));
        }
        AddTelegramRow(b, paper, isLive ? UINT16_MAX : AvatarForDialog(d.dialogId), d.title.view(),
                       rightLabel, d.lastPreview.view(), (first + r) == cur, unread);
    }
    AddTelegramScrollbar(b, body, 48, 166, total, first);
}

void BuildThread(const DesktopShell& sh, const TelegramViewState& st, UiBuilder& b,
                 NodeId body) noexcept
{
    const auto* ctx = sh.LiveContext();
    const bool isLive = (ctx != nullptr && ctx->telegram != nullptr);
    const auto* dlg = st.Controller().FindDialog(st.Controller().ActiveDialogId());
    std::array<char, 48U> hBuf{};
    SV statusSuffix{};
    if (isLive)
    {
        statusSuffix = ctx->bridgeStatus.bridgeConnected
                           ? SV{" · bridge online"}
                           : (dlg && dlg->hasQueuedOutbox ? SV{" · queued"} : SV{" · offline"});
    }
    else
    {
        statusSuffix = (dlg && dlg->kind == tg::DialogKind::DirectUser) ? SV{" · online"} : SV{};
    }
    const SV title =
        dlg ? foundation::BufferWriter{hBuf}.write(dlg->title.view()).write(statusSuffix).view()
            : (isLive ? SV{"Telegram"} : SV{"Alexey · online"});
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 25, UiSizeMode::Fixed);
    b.Tree().Node(hdr).flags |= kFlagDarkBg;
    b.Tree().Node(hdr).i0 = isLive ? -1
                            : dlg  ? static_cast<std::int32_t>(AvatarForDialog(dlg->dialogId))
                                   : 0;
    b.SetTexts(hdr, title, (dlg && dlg->muted) ? "Muted" : "");

    const NodeId feed = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    b.Tree().Node(feed).wMode = UiSizeMode::Fixed;
    b.Tree().Node(feed).fixedW = 310;
    std::array<const tg::TelegramMessage*, tg::TelegramChatController::kMaxMessages> msgs{};
    const std::size_t total =
        dlg ? CollectThreadMessages(st.Controller(), dlg->dialogId, msgs) : 0U;
    const std::size_t maxSc = (total > kPageRows) ? (total - kPageRows) : 0U;
    const std::size_t endIdx = total - std::min(st.threadScroll, maxSc);
    const std::size_t startIdx = (endIdx > kPageRows) ? (endIdx - kPageRows) : 0U;
    for (std::size_t i = startIdx; i < endIdx; ++i)
    {
        const auto* msg = msgs[i];
        const NodeId row = b.AddNode(feed, UiNodeKind::ChatMessage, 34, UiSizeMode::Fixed);
        b.Tree().Node(row).flags |=
            static_cast<std::uint8_t>(kFlagExpanded | (msg->outgoing ? kFlagAccent : kFlagNone));
        std::array<char, 12U> tBuf{};
        SV ts{};
        if (!isLive)
        {
            const auto mOff = static_cast<std::uint64_t>((5LL + msg->messageId) % 60LL);
            ts = foundation::BufferWriter{tBuf}
                     .write(mOff < 10U ? "10:0" : "10:")
                     .write_u64(mOff)
                     .view();
        }
        const SV who = msg->outgoing ? "You" : msg->sender.view();
        if (isLive && msg->outgoing)
        {
            using R = tg::DeliveryReceipt;
            ts = msg->receipt == R::QueuedOffline ? "Wait"
                 : msg->receipt == R::Failed      ? "Fail"
                 : msg->receipt == R::Uploading   ? "TX"
                 : msg->receipt == R::Read        ? "Read"
                                                  : "Sent";
            b.Tree().Node(row).i0 = 1;
        }
        b.SetTexts(row, who, ts, msg->text.view());
    }
    AddTelegramScrollbar(b, body, 50, 134, total, startIdx);
    const NodeId inp = b.AddNode(body, UiNodeKind::TextInput, 30, UiSizeMode::Fixed);
    b.Tree().Node(inp).flags |= static_cast<std::uint8_t>(kFlagSelected | kFlagAccent);
    b.SetTexts(inp, st.notice.empty() ? SV{st.input.data(), st.inputLen} : st.notice,
               "Write a message...");
}

void BuildSearch(const DesktopShell& sh, const TelegramViewState& st, UiBuilder& b,
                 NodeId body) noexcept
{
    AddTabStrip(b, body, {"Global", "In chat"}, st.searchTab, false);
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    const SV q{st.searchQuery.data(), st.searchLen};
    std::array<tg::SearchMatch, tg::TelegramChatController::kMaxMessages> hits{};
    const std::size_t n = Search(st, hits);
    if (!n)
    {
        const auto empty = b.AddNode(paper, UiNodeKind::Label, 40, UiSizeMode::Fixed);
        b.Tree().Node(empty).flags |= kFlagDarkBg;
        b.Tree().Node(empty).align = E72TextAlign::Center;
        b.SetTexts(empty, q.empty() ? sh.Tr("Enter a search term", "Введите запрос")
                                    : sh.Tr("No matches", "Ничего не найдено"));
    }
    const std::size_t cur = n ? std::min(sh.ActiveCursor(), n - 1U) : 0U;
    const std::size_t first = (cur >= 3U) ? (cur - 2U) : 0U;
    for (std::size_t r = 0U; r < 3U && (first + r) < n; ++r)
    {
        const auto& hit = hits[first + r];
        const auto* dlg = st.Controller().FindDialog(hit.dialogId);
        const auto* msg = hit.isDialogTitle ? nullptr : st.Controller().FindMessage(hit.messageId);
        AddTelegramRow(b, paper,
                       st.live ? UINT16_MAX
                       : dlg   ? AvatarForDialog(dlg->dialogId)
                               : 3U,
                       dlg ? dlg->title.view() : "Chat",
                       hit.isDialogTitle ? "CHAT"
                       : st.live         ? ""
                                         : "10:07",
                       msg ? msg->text.view() : "Matching dialog", (first + r) == cur, 0);
    }
    const NodeId sb = b.AddNode(body, UiNodeKind::SearchBar, 26, UiSizeMode::Fixed);
    b.Tree().Node(sb).flags |= kFlagSelected;
    b.SetTexts(sb, q, st.live ? "Search cached messages" : "Search relay...");
}

} // namespace

void InitTelegramView(DesktopShell& sh, std::uint64_t /*nowMs*/) noexcept
{
    auto* box = sh.EmplaceActiveState<live_comms::TelegramLiveBox>();
    if (auto* ctx = sh.LiveContext(); ctx && ctx->telegram)
    {
        box->state.live = &ctx->telegram->Controller();
        auto& c = *box->state.live;
        c.CloseDialog();
        if (ctx->telegramAuthAction && ctx->telegramAuth.state != TelegramAuthState::Authorized &&
            ctx->telegramAuth.state != TelegramAuthState::Unknown && !c.DialogCount())
        {
            box->state.qrMode = true;
            if (ctx->bridgeStatus.bridgeConnected &&
                ctx->telegramAuth.state == TelegramAuthState::Unauthenticated)
                (void)ctx->telegramAuthAction(ctx->hostCtx, 1U, {});
        }
        for (std::size_t i = 0; i < c.FolderCount(); ++i)
            if (c.FolderAt(i)->folderId == c.ActiveFolderId())
                box->state.tab = i + 1;
        return;
    }
    if (sh.LiveContext())
        return;
    auto* st = &box->state;
    auto& c = st->Controller();
    (void)c.AddFolder(1U, "Work");
    (void)c.AddFolder(2U, "Channels");
    for (const auto& d : kDialogSeeds)
    {
        (void)c.AddDialog(d.id, d.folder, d.kind, d.title, false, false);
    }
    for (const auto& m : kMessageSeeds)
    {
        if (m.outgoing)
        {
            const auto q = c.QueueOutgoing(m.dialogId, m.text);
            (void)c.UpdateReceipt(q.has_value() ? *q : 0LL, tg::DeliveryReceipt::Read);
        }
        else
        {
            (void)c.IngestIncoming(m.dialogId, m.sender, m.text);
        }
    }
    (void)c.SelectDialog(103LL);
    (void)c.SelectFolder(0U);
}

void BuildTelegramNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    if (const auto* box = sh.ActiveStateAs<live_comms::TelegramLiveBox>(); box != nullptr)
    {
        const auto* st = &box->state;
        const auto* ctx = sh.LiveContext();
        if (st->qrMode && ctx && ctx->telegramAuth.state != TelegramAuthState::Authorized)
            return BuildTelegramQrNodes(sh, *st, b, body);
        st->inThread
            ? BuildThread(sh, *st, b, body)
            : (st->searchMode ? BuildSearch(sh, *st, b, body) : BuildDialogList(sh, *st, b, body));
        if (!st->inThread && !st->notice.empty())
            b.SetTexts(b.AddNode(body, UiNodeKind::Label, 18, UiSizeMode::Fixed), st->notice);
        if (st->optionsOpen)
        {
            auto opts = kTgOptions;
            if (st->inThread)
                opts = {"Reply",       "Forward",    "Search in chat",   "Search all chats",
                        "Toggle mute", "Toggle pin", "Delete local chat"};
            const bool auth = !st->inThread && ctx && ctx->telegramAuthAction;
            if (auth && ctx->telegramAuth.state == TelegramAuthState::Authorized)
                opts[7] = "Log out";
            AddPopupOverlay(b, body, std::span<const std::string_view>{opts}.first(auth ? 8 : 7),
                            st->optionsCursor, 4, 163);
        }
    }
}

} // namespace gbx::apps::desktop_shell::views
