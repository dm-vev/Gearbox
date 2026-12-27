/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications | Module: GbxApplications (DesktopShell)
 * File:   DesktopShellMailView.cpp — Mail inbox, reader, compose & Options popup.
 */
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>
#include <span>

#include "DesktopShellCommsLive.hpp"
#include "DesktopShellSeeds.hpp"
#include "gbx/Applications/MailClient/MailInboxModel.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{
using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using namespace mail_client;
using SV = std::string_view;
constexpr std::uint8_t kReadBit = static_cast<std::uint8_t>(MailFlag::Read);
constexpr std::uint8_t kStarBit = static_cast<std::uint8_t>(MailFlag::Starred);
constexpr std::uint64_t kDayMs = seeds::kSeedDayMs;
constexpr auto& kMailOpts = seeds::kMailOpts;
constexpr auto& kSeeds = seeds::kMailSeeds;

constexpr std::size_t kMailCkptBytes =
    foundation::CheckpointHeader::kEncodedBytes + MailInboxModel::kMaxPayloadBytes + 128U;

struct MailViewState
{
    MailInboxModel model{};
    std::array<std::uint8_t, kMailCkptBytes> ckpt{};
    std::uint8_t folderIdx{0U}, composeField{0U}, readerScroll{0U};
    bool composeOpen{false}, optionsOpen{false};
    std::size_t optionsCursor{0U};
    std::array<std::array<char, 160U>, 4U> fld{};
    std::array<std::size_t, 4U> flen{};
    [[nodiscard]] SV Field(std::size_t i) const noexcept { return {fld[i].data(), flen[i]}; }
};

SV FormatTime(std::uint64_t tsMs, std::span<char, 16U> out) noexcept
{
    return live_comms::FormatTime12h(static_cast<std::uint32_t>((tsMs / 60000ULL) % 1440ULL), out);
}

std::size_t CollectMailIds(const MailViewState& st, std::span<std::uint32_t> out) noexcept
{
    const MailFolder f = st.folderIdx == 2U
                             ? MailFolder::Drafts
                             : (st.folderIdx == 3U ? MailFolder::Sent : MailFolder::Inbox);
    std::array<std::uint32_t, MailInboxModel::kMaxMessages> raw{};
    const std::size_t rawN =
        st.folderIdx == 1U ? st.model.Search("", raw) : st.model.ListFolder(f, raw);
    std::size_t n = 0U;
    for (std::size_t i = 0U; i < rawN && n < out.size(); ++i)
    {
        if (const auto* m = st.model.FindMessage(raw[i]);
            m && (st.folderIdx != 1U || m->IsStarred()))
        {
            out[n++] = raw[i];
        }
    }
    return n;
}

void StartCompose(MailViewState& st, const MailMessage* msg, bool fwd) noexcept
{
    st.composeOpen = true;
    st.optionsOpen = false;
    st.fld = {};
    st.flen = {};
    st.composeField = (msg && !fwd) ? 3U : 0U;
    if (msg)
    {
        const SV raw = msg->sender.view(), pfx = fwd ? "Fwd: " : "Re: ";
        const std::size_t lt = raw.find('<'), gt = raw.find('>');
        const SV addr = (lt != SV::npos && gt != SV::npos && gt > lt + 1U)
                            ? raw.substr(lt + 1U, gt - lt - 1U)
                            : raw;
        st.flen[0U] = fwd ? 0U : foundation::BufferWriter{st.fld[0U]}.write(addr).size();
        st.flen[2U] = foundation::BufferWriter{st.fld[2U]}
                          .write(msg->subject.view().starts_with(pfx) ? SV{} : pfx)
                          .write(msg->subject.view())
                          .size();
        st.flen[3U] =
            fwd ? foundation::BufferWriter{st.fld[3U]}.write(msg->snippet.view()).size() : 0U;
    }
}

void HandleCompose(DesktopShell& shell, MailViewState& st, const ShellInputEvent& ev,
                   std::uint64_t nowMs) noexcept
{
    if (ev.key == ShellKey::Tab || ev.key == ShellKey::Down || ev.key == ShellKey::Up)
    {
        st.composeField =
            static_cast<std::uint8_t>((st.composeField + (ev.key == ShellKey::Up ? 3U : 1U)) % 4U);
    }
    if (ev.key == ShellKey::Enter && st.flen[0U] > 0U && st.flen[2U] > 0U)
    {
        auto* ctx = shell.LiveContext();
        const bool isLive = (ctx != nullptr && ctx->mail != nullptr);
        isLive ? (void)ctx->mail->SetDraft(st.Field(0U), st.Field(2U), st.Field(3U)) : void();
        if (st.model.SetDraft(st.Field(0U), st.Field(2U), st.Field(3U)).is_ok() &&
            st.model.QueueDraftForSend(nowMs).has_value())
        {
            live_comms::DispatchMailOutbox(shell, st.ckpt, nowMs);
            MailMessage msg{0U, MailFolder::Drafts,
                            0U, isLive ? nowMs : (kDayMs + 614ULL * 60000ULL),
                            {}, {},
                            {}, {}};
            (void)(msg.sender.assign(isLive ? "You" : "Alex Morgan") &&
                   msg.recipient.assign(st.Field(0U)) && msg.subject.assign(st.Field(2U)) &&
                   msg.snippet.assign(st.Field(3U)) && st.model.AddMessage(msg).is_ok());
            st.composeOpen = false, st.folderIdx = 2U;
            shell.SetActiveCursor(0U), shell.SetActiveDetailOpen(false);
        }
    }
    else
    {
        const std::size_t f = std::min<std::size_t>(st.composeField, 3U);
        const std::size_t cap = (f == 3U) ? 160U : (f == 2U ? 64U : 48U);
        (EditLineInput(st.fld[f].data(), cap, st.flen[f], ev) && shell.LiveContext() &&
         shell.LiveContext()->mail)
            ? (void)shell.LiveContext()->mail->SetDraft(st.Field(0U), st.Field(2U), st.Field(3U))
            : void();
    }
}

void BuildReaderNodes(const DesktopShell& sh, const MailMessage& m, std::uint8_t scroll,
                      UiBuilder& b, NodeId body) noexcept
{
    const NodeId hdr = b.AddNode(body, UiNodeKind::Paper, 98, UiSizeMode::Fixed);
    std::array<char, 40U> dBuf{};
    AddFormRow(b, hdr, "From:", m.sender.view(), "", false, 58, true, 18);
    AddFormRow(b, hdr, "To:", m.recipient.view(), "", false, 58, true, 18);
    AddFormRow(b, hdr, "Date:", live_comms::FormatMailDate(sh, m.timestampMs, kDayMs, dBuf), "",
               false, 58, true, 18);
    AddFormRow(b, hdr, "Subject:", m.subject.view(), "", false, 58, true, 18);
    const NodeId c = b.AddNode(hdr, UiNodeKind::TextInput, 21, UiSizeMode::Fixed);
    auto& cn = b.Tree().Node(c);
    cn.wMode = UiSizeMode::Fixed, cn.fixedW = 166, cn.flags |= kFlagExpanded;
    b.SetTexts(c, (sh.LiveContext() && sh.LiveContext()->mail)
                      ? (sh.LiveContext()->bridgeStatus.bridgeConnected ? "Bridge online"
                                                                        : "Queued offline")
                      : "relay_log.txt (4 KB)");
    const NodeId cnt = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    b.Tree().Node(cnt).padX = 10, b.Tree().Node(cnt).padY = 6, b.Tree().Node(cnt).gap = 2;
    const SV txt = m.snippet.view();
    std::size_t lc = 0U, shown = 0U;
    for (std::size_t pos = 0U; pos < txt.size() && lc < 16U; ++lc)
    {
        std::size_t len = std::min<std::size_t>(40U, txt.size() - pos);
        const std::size_t sp =
            (pos + len < txt.size()) ? txt.substr(pos, len).rfind(' ') : SV::npos;
        len = (sp != SV::npos && sp > 12U) ? sp : len;
        if (lc >= scroll && shown < 5U)
        {
            const NodeId ln = b.AddNode(cnt, UiNodeKind::Label, 15, UiSizeMode::Fixed);
            b.Tree().Node(ln).flags |= kFlagDarkBg, b.SetTexts(ln, txt.substr(pos, len)), ++shown;
        }
        pos += len + ((pos + len < txt.size() && txt[pos + len] == ' ') ? 1U : 0U);
    }
    AddAppScrollbar(b, body, 25, 189, 5U, lc, scroll);
}

void BuildInboxNodes(const DesktopShell& shell, const MailViewState& st, UiBuilder& b, NodeId body,
                     std::span<const std::uint32_t> ids, std::size_t curIdx) noexcept
{
    AddTabStrip(b, body, {"Inbox", "Star", "Outbox", "Sent"}, st.folderIdx, true);
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    const std::size_t first = (curIdx >= 4U) ? (curIdx - 3U) : 0U;
    int lastGrp = -1;
    for (std::size_t i = first; i < std::min(ids.size(), first + 4U); ++i)
    {
        const MailMessage& m = *st.model.FindMessage(ids[i]);
        if (const int g = (m.timestampMs >= kDayMs) ? 1 : 0; g != lastGrp)
        {
            b.SetTexts(b.AddNode(paper, UiNodeKind::MailGroupHeader, 18, UiSizeMode::Fixed),
                       g ? (shell.IsRussian() ? "Сегодня" : "Today")
                         : (shell.IsRussian() ? "Вчера" : "Yesterday"));
            lastGrp = g;
        }
        const NodeId r = b.AddNode(paper, UiNodeKind::MailItemRow, (i < first + 2U) ? 34 : 33,
                                   UiSizeMode::Fixed);
        auto& rn = b.Tree().Node(r);
        rn.i0 = m.IsStarred() ? 2 : (m.IsRead() ? 1 : 0);
        const bool hasAttach = (m.subject.view().find("log") != SV::npos ||
                                m.subject.view().find("Photos") != SV::npos);
        rn.flags |= static_cast<std::uint8_t>((i == curIdx ? kFlagSelected : kFlagNone) |
                                              (hasAttach ? kFlagActive : kFlagNone));
        const SV raw = m.sender.view();
        const std::size_t lt = raw.find(" <");
        std::array<char, 16U> tBuf{};
        b.SetTexts(r, (lt != SV::npos && lt > 0U) ? raw.substr(0U, lt) : raw,
                   FormatTime(m.timestampMs, tBuf), m.subject.view());
    }
    if (ids.empty())
    {
        const NodeId e = b.AddNode(paper, UiNodeKind::Label, 32, UiSizeMode::Fixed);
        b.Tree().Node(e).flags |= kFlagDarkBg;
        b.Tree().Node(e).align = E72TextAlign::Center;
        b.SetTexts(e, shell.IsRussian() ? "Нет писем" : "No messages");
    }
    AddAppScrollbar(b, body, 47, 167, 4U, ids.size(), first);
}

void ExecOpt(DesktopShell& shell, MailViewState& st, const MailMessage* cur, std::uint32_t id,
             std::uint64_t nowMs) noexcept
{
    const std::size_t p = st.optionsCursor;
    st.optionsOpen = false;
    live_comms::ExecMailAction(shell, st.model, st.ckpt, p, cur, id, nowMs,
                               [&](const MailMessage* m, bool fwd) noexcept
                               { StartCompose(st, m, fwd); });
}

} // namespace

void InitMailView(DesktopShell& shell, std::uint64_t /*nowMs*/) noexcept
{
    auto* st = shell.EmplaceActiveState<MailViewState>();
    if (live_comms::SyncMailFromLive(shell, st->model, st->ckpt))
    {
        const auto& dr = shell.LiveContext()->mail->Model().GetDraft();
        if (dr.active)
        {
            st->flen[0U] = foundation::BufferWriter{st->fld[0U]}.write(dr.recipient.view()).size();
            st->flen[2U] = foundation::BufferWriter{st->fld[2U]}.write(dr.subject.view()).size();
            st->flen[3U] = foundation::BufferWriter{st->fld[3U]}.write(dr.body.view()).size();
        }
        return;
    }
    for (const auto& s : kSeeds)
    {
        const MailFolder mf = (s.folder == 2U)
                                  ? MailFolder::Drafts
                                  : ((s.folder == 1U) ? MailFolder::Sent : MailFolder::Inbox);
        const std::uint8_t fl = static_cast<std::uint8_t>(((s.flags & 1U) ? kReadBit : 0U) |
                                                          ((s.flags & 4U) ? kStarBit : 0U));
        MailMessage msg{0U, mf, fl, s.ts, {}, {}, {}, {}};
        (void)(msg.sender.assign(s.sender) && msg.recipient.assign(s.recipient) &&
               msg.subject.assign(s.subject) && msg.snippet.assign(s.snippet) &&
               st->model.AddMessage(msg).is_ok());
    }
}

void HandleMailInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* st = shell.ActiveStateAs<MailViewState>();
    if (!st)
    {
        return;
    }
    std::array<std::uint32_t, MailInboxModel::kMaxMessages> ids{};
    const std::size_t n = CollectMailIds(*st, ids);
    const std::uint32_t id = n ? ids[std::min(shell.ActiveCursor(), n - 1U)] : 0U;
    const MailMessage* cur = n ? st->model.FindMessage(id) : nullptr;
    const auto k = ev.key;
    if (st->optionsOpen)
    {
        return (k == ShellKey::Back || k == ShellKey::Backspace || k == ShellKey::Menu)
                   ? static_cast<void>(st->optionsOpen = false)
                   : (k == ShellKey::Enter ? ExecOpt(shell, *st, cur, id, nowMs)
                      : (k == ShellKey::Up || k == ShellKey::Down)
                          ? static_cast<void>(
                                st->optionsCursor =
                                    (st->optionsCursor + (k == ShellKey::Up ? 6U : 1U)) % 7U)
                          : static_cast<void>(0));
    }
    if (k == ShellKey::Back || (k == ShellKey::Backspace && !st->composeOpen))
    {
        return st->composeOpen ? static_cast<void>(st->composeOpen = false)
                               : (shell.ActiveDetailOpen() ? shell.SetActiveDetailOpen(false)
                                                           : shell.ReturnHome());
    }
    if (k == ShellKey::Menu || (!st->composeOpen && k == ShellKey::Char && (ev.ascii | 32) == 'o'))
    {
        st->optionsOpen = true;
        st->optionsCursor = 0U;
    }
    else if (st->composeOpen)
    {
        HandleCompose(shell, *st, ev, nowMs);
    }
    else if (k == ShellKey::Char)
    {
        const char lc = static_cast<char>(ev.ascii | 32);
        lc == 'c' ? StartCompose(*st, nullptr, false)
                  : (lc == 'r' && cur
                         ? StartCompose(*st, cur, false)
                         : (ev.ascii == '*' && cur ? static_cast<void>(st->model.ToggleStar(id))
                                                   : static_cast<void>(0)));
    }
    else if (shell.ActiveDetailOpen())
    {
        (k == ShellKey::Down && st->readerScroll < 4U) ? static_cast<void>(++st->readerScroll)
        : (k == ShellKey::Up && st->readerScroll > 0U) ? static_cast<void>(--st->readerScroll)
                                                       : static_cast<void>(0);
    }
    else
    {
        (k == ShellKey::Left || k == ShellKey::Right || k == ShellKey::Tab)
            ? (st->folderIdx = static_cast<std::uint8_t>(
                   (st->folderIdx + (k == ShellKey::Left ? 3U : 1U)) % 4U),
               shell.SetActiveCursor(0U))
            : ((k == ShellKey::Enter && cur)
                   ? (static_cast<void>(st->model.SetRead(id, true)), st->readerScroll = 0U,
                      shell.SetActiveDetailOpen(true))
                   : StepCursor(shell, k, n));
    }
}

void BuildMailNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = sh.ActiveStateAs<MailViewState>();
    if (!st)
    {
        return;
    }
    if (st->composeOpen)
    {
        const NodeId p = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
        AddFormRow(b, p, "To:", st->Field(0U), "recipient@example.org", st->composeField == 0U, 58);
        AddFormRow(b, p, "Cc:", st->Field(1U), "", st->composeField == 1U, 58);
        AddFormRow(b, p, "Subject:", st->Field(2U), "Subject", st->composeField == 2U, 58);
        AddSymbianInput(b, p, st->Field(3U), "Write email...", st->composeField == 3U);
    }
    else
    {
        std::array<std::uint32_t, MailInboxModel::kMaxMessages> ids{};
        const std::size_t n = CollectMailIds(*st, ids),
                          curIdx = n ? std::min(sh.ActiveCursor(), n - 1U) : 0U;
        const MailMessage* m =
            (sh.ActiveDetailOpen() && n) ? st->model.FindMessage(ids[curIdx]) : nullptr;
        m ? BuildReaderNodes(sh, *m, st->readerScroll, b, body)
          : BuildInboxNodes(sh, *st, b, body, {ids.data(), n}, curIdx);
    }
    if (st->optionsOpen)
    {
        AddPopupOverlay(b, body, kMailOpts, st->optionsCursor, 4, 164);
    }
}

} // namespace gbx::apps::desktop_shell::views
