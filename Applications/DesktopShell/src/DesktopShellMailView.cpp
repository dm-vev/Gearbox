#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>
#include <span>

#include "DesktopShellMailLayout.hpp"
#include "DesktopShellPimLayout.hpp"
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
constexpr std::array<SV, 8> kMailOpts{seeds::kMailOpts[0], seeds::kMailOpts[1], seeds::kMailOpts[2],
                                      seeds::kMailOpts[3], seeds::kMailOpts[4], seeds::kMailOpts[5],
                                      seeds::kMailOpts[6], "New message"};
constexpr auto& kSeeds = seeds::kMailSeeds;

using namespace mail_detail;
SV FormatTime(std::uint64_t tsMs, std::span<char, 16U> out) noexcept
{
    return live_comms::FormatTime12h(static_cast<std::uint32_t>((tsMs / 60000ULL) % 1440ULL), out);
}

std::size_t CollectMailIds(const MailViewState& st, std::span<std::uint32_t> out) noexcept
{
    if (Pending(st))
        return 0;
    const MailFolder f = st.folderIdx == 2U
                             ? MailFolder::Drafts
                             : (st.folderIdx == 3U ? MailFolder::Sent : MailFolder::Inbox);
    std::array<std::uint32_t, MailInboxModel::kMaxMessages> raw{};
    const std::size_t rawN =
        st.folderIdx == 1U ? st.Model().Search("", raw) : st.Model().ListFolder(f, raw);
    std::size_t n = 0U;
    for (std::size_t i = 0U; i < rawN && n < out.size(); ++i)
    {
        if (const auto* m = st.Model().FindMessage(raw[i]);
            m && (st.folderIdx != 1U || m->IsStarred()))
        {
            out[n++] = raw[i];
        }
    }
    return n;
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
                                                                        : "Bridge offline")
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
    const auto filter = b.AddAbsolute(body, UiNodeKind::MailFilterBar, 0, 21, 320, 27);
    b.SetTexts(filter, kFolders[st.folderIdx], shell.IsRussian() ? "Дата" : "Date");
    b.AddAbsolute(body, UiNodeKind::Paper, 311, 48, 9, 171);
    const auto paper = b.AddAbsolute(body, UiNodeKind::Paper, 0, 48, 311, 171);
    const auto day = [&](std::size_t i)
    { return st.Model().FindMessage(ids[i])->timestampMs / kDayMs; };
    std::size_t first = curIdx;
    for (int height = 69; first > 0;)
    {
        height += day(first) == day(first - 1) ? 46 : 69;
        if (height > 171)
        {
            break;
        }
        --first;
    }
    int y = 48;
    std::size_t i = first;
    for (; i < ids.size() && y < 219; ++i)
    {
        const MailMessage& m = *st.Model().FindMessage(ids[i]);
        if (i == first || day(i) != day(i - 1))
        {
            const auto group =
                b.AddAbsolute(paper, UiNodeKind::MailGroupHeader, 0, y, 311, std::min(23, 219 - y));
            std::array<char, 40> date{};
            const SV title = st.live ? (day(i) ? GroupDate(day(i), date) : SV{"Unknown date"})
                                     : (day(i) ? (shell.IsRussian() ? "Сегодня" : "Today")
                                               : (shell.IsRussian() ? "Вчера" : "Yesterday"));
            b.SetTexts(group, title);
            if (day(i) == day(curIdx))
            {
                b.Tree().Node(group).flags |= kFlagSelected;
            }
            y += 23;
        }
        if (y >= 219)
        {
            break;
        }
        const auto r =
            b.AddAbsolute(paper, UiNodeKind::MailItemRow, 0, y, 311, std::min(46, 219 - y));
        y += 46;
        auto& rn = b.Tree().Node(r);
        rn.i0 = m.IsStarred() ? (m.IsRead() ? 2 : 3) : (m.IsRead() ? 1 : 0);
        const bool hasAttach = st.live ? m.snippet.view().starts_with("[Attachment] ")
                                       : (m.subject.view().find("log") != SV::npos ||
                                          m.subject.view().find("Photos") != SV::npos);
        rn.flags |= static_cast<std::uint8_t>((i == curIdx ? kFlagSelected : kFlagNone) |
                                              (hasAttach ? kFlagActive : kFlagNone));
        const SV raw = m.folder == MailFolder::Sent ? m.recipient.view() : m.sender.view();
        const std::size_t lt = raw.find(" <");
        std::array<char, 16U> tBuf{};
        b.SetTexts(r, (lt != SV::npos && lt > 0U) ? raw.substr(0U, lt) : raw,
                   st.live && !m.timestampMs ? SV{} : FormatTime(m.timestampMs, tBuf),
                   m.subject.view());
    }
    if (ids.empty())
    {
        const NodeId e = b.AddNode(paper, UiNodeKind::Label, 32, UiSizeMode::Fixed);
        b.Tree().Node(e).flags |= kFlagDarkBg;
        b.Tree().Node(e).align = E72TextAlign::Center;
        b.SetTexts(e, st.live && !shell.LiveContext()->bridgeStatus.bridgeConnected
                          ? "Offline - no cached mail"
                          : shell.Tr("No messages", "Нет писем"));
    }
    auto& bar = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 313, 49, 5, 169));
    bar.i0 = static_cast<int>(i - first);
    bar.i1 = static_cast<int>(ids.size());
    bar.i2 = static_cast<int>(first);
}

void ExecOpt(DesktopShell& shell, InboxState& st, const MailMessage* cur, std::uint32_t id,
             std::uint64_t nowMs) noexcept
{
    const std::size_t p = st.optionsCursor;
    st.optionsOpen = false;
    if (st.live)
        return MailOption(shell, st, cur, id);
    if (p == 7)
    {
        st.sms = true;
        return;
    }
    live_comms::ExecMailAction(shell, st.Model(), st.ckpt, p, cur, id, nowMs,
                               [&](const MailMessage* m, bool fwd) noexcept
                               { StartCompose(st, m, fwd); });
}

} // namespace

void InitMailView(DesktopShell& shell, std::uint64_t /*nowMs*/) noexcept
{
    auto* st = shell.EmplaceActiveState<InboxState>();
    if (auto* ctx = shell.LiveContext(); ctx && ctx->mail)
    {
        st->live = &ctx->mail->Model();
        return;
    }
    if (shell.LiveContext())
        return;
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
               st->Model().AddMessage(msg).is_ok());
    }
}

void HandleMailInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* st = shell.ActiveStateAs<InboxState>();
    if (!st)
    {
        return;
    }
    std::array<std::uint32_t, MailInboxModel::kMaxMessages> ids{};
    const std::size_t n = CollectMailIds(*st, ids);
    const std::uint32_t id = n ? ids[std::min(shell.ActiveCursor(), n - 1U)] : 0U;
    const MailMessage* cur = n ? st->Model().FindMessage(id) : nullptr;
    const auto k = ev.key;
    st->notice = {};
    if (st->live && st->composeOpen && (k == ShellKey::Menu || k == ShellKey::Back))
    {
        if (SaveDraft(shell, *st))
        {
            st->composeOpen = false;
            st->notice = "Draft saved";
        }
        return;
    }

    if (st->folders || st->sms)
    {
        return AuxiliaryInput(shell, *st, ev);
    }
    if (st->optionsOpen)
    {
        return (k == ShellKey::Back || k == ShellKey::Menu)
                   ? static_cast<void>(st->optionsOpen = false)
                   : (k == ShellKey::Enter ? ExecOpt(shell, *st, cur, id, nowMs)
                      : (k == ShellKey::Up || k == ShellKey::Down)
                          ? static_cast<void>(
                                st->optionsCursor =
                                    (st->optionsCursor + (k == ShellKey::Up ? 7U : 1U)) % 8U)
                          : static_cast<void>(0));
    }
    if (k == ShellKey::Back)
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
        EditCompose(shell, *st, ev, nowMs);
    }
    else
        NavigateMail(shell, st, ev, cur, id, n);
}

void BuildMailNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = sh.ActiveStateAs<InboxState>();
    if (!st)
    {
        return;
    }
    pim_layout::Frame(b, body,
                      st->sms ? (sh.IsRussian() ? "      Сообщение" : "      Message")
                      : st->composeOpen ? (sh.IsRussian() ? "Новое письмо" : "New e-mail")
                                        : (sh.IsRussian() ? "Почта" : "E-mail"));
    if (st->sms)
    {
        return BuildSmsNodes(b, body, {st->number.data(), st->numberSize},
                             {st->message.data(), st->messageSize}, st->editingBody);
    }
    if (st->composeOpen)
    {
        BuildCompose(*st, b, body);
    }
    else if (Pending(*st))
        PendingRows(sh, *st, b, body);
    else
    {
        std::array<std::uint32_t, MailInboxModel::kMaxMessages> ids{};
        const std::size_t n = CollectMailIds(*st, ids),
                          curIdx = n ? std::min(sh.ActiveCursor(), n - 1U) : 0U;
        const MailMessage* m =
            (sh.ActiveDetailOpen() && n) ? st->Model().FindMessage(ids[curIdx]) : nullptr;
        m ? BuildReaderNodes(sh, *m, st->readerScroll, b, body)
          : BuildInboxNodes(sh, *st, b, body, {ids.data(), n}, curIdx);
    }
    if (st->live && (!st->notice.empty() || !sh.LiveContext()->commsStatus.empty()))
    {
        const auto status = b.AddAbsolute(body, UiNodeKind::Paper, 0, 197, 311, 22);
        AddFormRow(b, status, "",
                   st->notice.empty() ? sh.LiveContext()->commsStatus.view() : st->notice, "",
                   false, 0, true, 22);
    }
    if (st->folders)
    {
        FolderMenu(b, body, *st);
    }
    if (st->optionsOpen)
    {
        auto opts = kMailOpts;
        if (st->live)
        {
            opts[1] = "Resume draft";
            opts[5] = "Delete local";
            opts[7] = "Folders";
            std::array<std::uint32_t, MailInboxModel::kMaxMessages> keys{};
            const auto count = CollectMailIds(*st, keys);
            if (count &&
                !st->Model().FindMessage(keys[std::min(sh.ActiveCursor(), count - 1)])->IsRead())
                opts[4] = "Mark read";
            if (st->folderIdx == 2)
                opts[5] = "Cancel queued send";
        }
        AddPopupOverlay(b, body, opts, st->optionsCursor, 4, 164);
    }
}

} // namespace gbx::apps::desktop_shell::views
