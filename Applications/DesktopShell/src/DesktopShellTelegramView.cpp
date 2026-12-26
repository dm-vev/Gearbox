/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellTelegramView.cpp
 *
 * Telegram messenger scene builders (scrollable dialog list, scrollable chat
 * thread with live scrollbars, global/in-chat search, and Options overlay).
 */

#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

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

constexpr std::array<MessageSeed, 11U> kMessageSeeds{{
    {101LL, true, "", "Checking ridge antenna."},
    {101LL, false, "Alexey", "Copy, battery at 86%."},
    {101LL, true, "", "Can you hear me?"},
    {101LL, false, "Alexey", "No. Is the relay on?"},
    {101LL, true, "", "It is now. Try channel 3."},
    {101LL, false, "Alexey", "Loud and clear!"},
    {102LL, false, "Mira", "Mira: Meet at the north gate."},
    {103LL, false, "Nina", "I left the relay at the cabin."},
    {103LL, false, "Nina", "I sent you the route."},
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
    rn.i1 = 2;
    rn.i2 = pill;
    rn.customColor = av;
    rn.flags |= static_cast<std::uint8_t>(kFlagDarkBg | (sel ? kFlagSelected : kFlagNone) |
                                          (pill > 0 ? kFlagAccent : kFlagNone));
    b.SetTexts(r, t0, t1, t2);
}

void BuildDialogList(const DesktopShell& sh, const TelegramViewState& st, UiBuilder& b,
                     NodeId body) noexcept
{
    AddTabStrip(b, body, {"All", "Work", "Channels"}, st.tab, false);
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    std::array<const tg::TelegramDialog*, tg::TelegramChatController::kMaxDialogs> dlgs{};
    const std::size_t total = CollectDialogs(st.ctrl, dlgs);
    const std::size_t cur = total ? std::min(sh.ActiveCursor(), total - 1U) : 0U;
    const std::size_t first = (cur >= kPageRows) ? (cur - kPageRows + 1U) : 0U;
    for (std::size_t r = 0U; r < kPageRows && (first + r) < total; ++r)
    {
        const auto& d = *dlgs[first + r];
        const auto ti =
            static_cast<std::size_t>(std::clamp<std::int64_t>(d.dialogId - 101LL, 0, 4));
        const std::int32_t unread = d.muted
                                        ? 0
                                        : ((d.dialogId == 102LL && d.unreadCount == 1U)
                                               ? 12
                                               : ((d.dialogId == 101LL && d.unreadCount == 0U &&
                                                   st.ctrl.ActiveDialogId() != 101LL)
                                                      ? 2
                                                      : static_cast<std::int32_t>(d.unreadCount)));
        AddTelegramRow(b, paper, AvatarForDialog(d.dialogId), d.title.view(),
                       d.muted ? "Muted" : kDialogTimes[ti], d.lastPreview.view(),
                       (first + r) == cur, unread);
    }
    AddTelegramScrollbar(b, body, 48, 166, total, first);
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
    b.Tree().Node(hdr).flags |= kFlagDarkBg;
    b.Tree().Node(hdr).i0 = dlg ? static_cast<std::int32_t>(AvatarForDialog(dlg->dialogId)) : 0;
    b.SetTexts(hdr, title, (dlg && dlg->muted) ? "Muted" : "");

    const NodeId feed = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    b.Tree().Node(feed).wMode = UiSizeMode::Fixed;
    b.Tree().Node(feed).fixedW = 310;
    std::array<const tg::TelegramMessage*, tg::TelegramChatController::kMaxMessages> msgs{};
    const std::size_t total = dlg ? CollectThreadMessages(st.ctrl, dlg->dialogId, msgs) : 0U;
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
        const auto mOff = static_cast<std::uint64_t>((5LL + msg->messageId) % 60LL);
        b.SetTexts(row, msg->outgoing ? "You" : msg->sender.view(),
                   foundation::BufferWriter{tBuf}
                       .write(mOff < 10U ? "10:0" : "10:")
                       .write_u64(mOff)
                       .view(),
                   msg->text.view());
    }
    AddTelegramScrollbar(b, body, 50, 134, total, startIdx);
    const NodeId inp = b.AddNode(body, UiNodeKind::TextInput, 30, UiSizeMode::Fixed);
    b.Tree().Node(inp).flags |= static_cast<std::uint8_t>(kFlagSelected | kFlagAccent);
    b.SetTexts(inp, {st.input.data(), st.inputLen}, "Write a message...");
}

void BuildSearch(const DesktopShell& sh, const TelegramViewState& st, UiBuilder& b,
                 NodeId body) noexcept
{
    AddTabStrip(b, body, {"Global", "In chat"}, st.searchTab, false);
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    const SV q{st.searchQuery.data(), st.searchLen};
    std::array<tg::SearchMatch, tg::TelegramChatController::kMaxMessages> hits{};
    const std::size_t n = st.ctrl.SearchLocal(q.empty() ? "relay" : q, hits);
    const std::size_t cur = n ? std::min(sh.ActiveCursor(), n - 1U) : 0U;
    const std::size_t first = (cur >= 3U) ? (cur - 2U) : 0U;
    for (std::size_t r = 0U; r < 3U && (first + r) < n; ++r)
    {
        const auto& hit = hits[first + r];
        const auto* dlg = st.ctrl.FindDialog(hit.dialogId);
        const auto* msg = hit.isDialogTitle ? nullptr : st.ctrl.FindMessage(hit.messageId);
        AddTelegramRow(b, paper, dlg ? AvatarForDialog(dlg->dialogId) : 3U,
                       dlg ? dlg->title.view() : "Chat", hit.isDialogTitle ? "CHAT" : "10:07",
                       msg ? msg->text.view() : "Matching dialog", (first + r) == cur, 0);
    }
    const NodeId sb = b.AddNode(body, UiNodeKind::SearchBar, 26, UiSizeMode::Fixed);
    b.Tree().Node(sb).flags |= kFlagSelected;
    b.SetTexts(sb, q, "Search relay...");
}

} // namespace

void InitTelegramView(DesktopShell& sh, std::uint64_t /*nowMs*/) noexcept
{
    auto& c = sh.EmplaceActiveState<TelegramViewState>()->ctrl;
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
    if (const auto* st = sh.ActiveStateAs<TelegramViewState>(); st != nullptr)
    {
        st->inThread
            ? BuildThread(*st, b, body)
            : (st->searchMode ? BuildSearch(sh, *st, b, body) : BuildDialogList(sh, *st, b, body));
        if (st->optionsOpen)
        {
            AddPopupOverlay(b, body, kTgOptions, st->optionsCursor, 4, 163);
        }
    }
}

} // namespace gbx::apps::desktop_shell::views
