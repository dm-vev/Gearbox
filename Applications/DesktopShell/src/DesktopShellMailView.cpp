#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>
#include <span>

#include "gbx/Applications/MailClient/MailInboxModel.hpp"
#include "gbx/Foundation/Format.hpp"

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
constexpr std::uint64_t kDayMs = 86400000ULL;
constexpr std::array<SV, 7U> kMailOpts{"Reply",       "Reply all", "Forward", "New email",
                                       "Mark unread", "Delete",    "Sync now"};

struct MailSeed
{
    MailFolder f;
    std::uint8_t fl;
    std::uint64_t ts;
    SV s, r, subj, snip;
};

constexpr std::array<MailSeed, 6U> kSeeds{{
    {MailFolder::Inbox, kReadBit, kDayMs + 592ULL * 60000ULL, "Mira Chen <mira@example.org>",
     "Alex Morgan", "Ridge relay log",
     "Hi Alex, Ridge relay is back online. Attached morning log. Check lookout signal?"},
    {MailFolder::Inbox, 0U, kDayMs + 511ULL * 60000ULL, "Jon Bell <jon@example.org>", "Alex Morgan",
     "Spare battery for Saturday?", "Bringing two spare 18650 cells for the ridge hike."},
    {MailFolder::Inbox, static_cast<std::uint8_t>(kReadBit | kStarBit), 1166ULL * 60000ULL,
     "North Loop Club <club@northloop.org>", "Alex Morgan", "Winter trail map",
     "Updated offline OSM tiles for the North Loop trail are ready on SD:/maps."},
    {MailFolder::Inbox, 0U, 968ULL * 60000ULL, "Lena Ortiz <lena@example.org>", "Alex Morgan",
     "Photos from the lookout", "Uploaded six lookout panoramas and relay alignment notes."},
    {MailFolder::Drafts, 0U, kDayMs + 605ULL * 60000ULL, "Alex Morgan", "team@northloop.org",
     "Daily LoRa Checkin", "T-Deck Plus link nominal, 18h battery left."},
    {MailFolder::Sent, kReadBit, kDayMs + 550ULL * 60000ULL, "Alex Morgan",
     "Mira Chen <mira@example.org>", "Re: Night Watch Schedule",
     "Confirmed 02:00 UTC relay check. Latency under 180 ms."},
}};

struct MailViewState
{
    MailInboxModel model{};
    std::uint8_t folderIdx{0U}, composeField{0U};
    bool composeOpen{false}, optionsOpen{false};
    std::size_t optionsCursor{0U};
    std::array<std::array<char, 160U>, 4U> fld{};
    std::array<std::size_t, 4U> flen{};
    [[nodiscard]] SV Field(std::size_t i) const noexcept { return {fld[i].data(), flen[i]}; }
};

SV FormatTime(std::uint64_t tsMs, std::span<char, 16U> out) noexcept
{
    const auto mins = static_cast<std::uint32_t>((tsMs / 60000ULL) % 1440ULL);
    const std::uint32_t h = mins / 60U, m = mins % 60U;
    return foundation::BufferWriter{out}
        .write_u64((h % 12U) ? (h % 12U) : 12U)
        .write(m < 10U ? ":0" : ":")
        .write_u64(m)
        .write(h >= 12U ? " pm" : " am")
        .view();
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
    else if (ev.key == ShellKey::Enter && st.flen[0U] > 0U && st.flen[2U] > 0U)
    {
        if (st.model.SetDraft(st.Field(0U), st.Field(2U), st.Field(3U)).is_ok() &&
            st.model.QueueDraftForSend(nowMs).has_value())
        {
            MailMessage msg{0U, MailFolder::Drafts, 0U, kDayMs + 614ULL * 60000ULL, {}, {}, {}, {}};
            (void)(msg.sender.assign("Alex Morgan") && msg.recipient.assign(st.Field(0U)) &&
                   msg.subject.assign(st.Field(2U)) && msg.snippet.assign(st.Field(3U)) &&
                   st.model.AddMessage(msg).is_ok());
            st.composeOpen = false;
            st.folderIdx = 2U;
            shell.SetActiveCursor(0U);
            shell.SetActiveDetailOpen(false);
        }
    }
    else
    {
        const std::size_t f = std::min<std::size_t>(st.composeField, 3U);
        const std::size_t cap = (f == 3U) ? 160U : (f == 2U ? 64U : 48U);
        (void)EditLineInput(st.fld[f].data(), cap, st.flen[f], ev);
    }
}

void BuildReaderNodes(const MailMessage& m, UiBuilder& b, NodeId body) noexcept
{
    const NodeId hdr = b.AddNode(body, UiNodeKind::Paper, 98, UiSizeMode::Fixed);
    std::array<char, 16U> tBuf{};
    std::array<char, 40U> dBuf{};
    AddFormRow(b, hdr, "From:", m.sender.view(), "", false, 58, true, 18);
    AddFormRow(b, hdr, "To:", m.recipient.view(), "", false, 58, true, 18);
    AddFormRow(b, hdr, "Date:",
               foundation::BufferWriter{dBuf}
                   .write(m.timestampMs >= kDayMs ? "Fri, 25 Dec 2026, " : "Thu, 24 Dec 2026, ")
                   .write(FormatTime(m.timestampMs, tBuf))
                   .view(),
               "", false, 58, true, 18);
    AddFormRow(b, hdr, "Subject:", m.subject.view(), "", false, 58, true, 18);
    const NodeId c = b.AddNode(hdr, UiNodeKind::TextInput, 21, UiSizeMode::Fixed);
    auto& cn = b.Tree().Node(c);
    cn.wMode = UiSizeMode::Fixed, cn.fixedW = 166, cn.flags |= kFlagExpanded;
    b.SetTexts(c, "relay_log.txt (4 KB)");
    const NodeId cnt = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    b.Tree().Node(cnt).padX = 10;
    b.Tree().Node(cnt).padY = 6;
    b.Tree().Node(cnt).gap = 2;
    const SV txt = m.snippet.view();
    for (std::size_t line = 0U, pos = 0U; line < 5U && pos < txt.size(); ++line)
    {
        std::size_t len = std::min<std::size_t>(40U, txt.size() - pos);
        const std::size_t sp =
            (pos + len < txt.size()) ? txt.substr(pos, len).rfind(' ') : SV::npos;
        len = (sp != SV::npos && sp > 12U) ? sp : len;
        const NodeId ln = b.AddNode(cnt, UiNodeKind::Label, 15, UiSizeMode::Fixed);
        b.Tree().Node(ln).flags |= kFlagDarkBg;
        b.SetTexts(ln, txt.substr(pos, len));
        pos += len + ((pos + len < txt.size() && txt[pos + len] == ' ') ? 1U : 0U);
    }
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
        auto& en = b.Tree().Node(e);
        en.flags |= kFlagDarkBg;
        en.align = E72TextAlign::Center;
        b.SetTexts(e, shell.IsRussian() ? "Нет писем" : "No messages");
    }
}

void ExecOpt(DesktopShell& shell, MailViewState& st, const MailMessage* cur, std::uint32_t id,
             std::uint64_t nowMs) noexcept
{
    const std::size_t p = st.optionsCursor;
    st.optionsOpen = false;
    (p == 3U || (p <= 2U && cur))
        ? StartCompose(st, p == 3U ? nullptr : cur, p == 2U)
        : (p == 4U && cur
               ? static_cast<void>(st.model.SetRead(id, !cur->IsRead()))
               : (p == 5U && cur
                      ? (static_cast<void>(st.model.MoveToFolder(id, MailFolder::Archive)),
                         shell.SetActiveDetailOpen(false))
                      : ((p == 6U && st.model.PeekNextQueued())
                             ? static_cast<void>(st.model.MarkQueuedSent(
                                   st.model.PeekNextQueued()->queueId, nowMs))
                             : static_cast<void>(0))));
}

} // namespace

void InitMailView(DesktopShell& shell, std::uint64_t /*nowMs*/) noexcept
{
    auto* st = shell.EmplaceActiveState<MailViewState>();
    for (const auto& s : kSeeds)
    {
        MailMessage msg{0U, s.f, s.fl, s.ts, {}, {}, {}, {}};
        (void)(msg.sender.assign(s.s) && msg.recipient.assign(s.r) && msg.subject.assign(s.subj) &&
               msg.snippet.assign(s.snip) && st->model.AddMessage(msg).is_ok());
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
        return (k == ShellKey::Back || k == ShellKey::Menu)
                   ? static_cast<void>(st->optionsOpen = false)
                   : (k == ShellKey::Enter
                          ? ExecOpt(shell, *st, cur, id, nowMs)
                          : ((k == ShellKey::Up || k == ShellKey::Down)
                                 ? static_cast<void>(
                                       st->optionsCursor =
                                           (st->optionsCursor + (k == ShellKey::Up ? 6U : 1U)) % 7U)
                                 : static_cast<void>(0)));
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
    else if (!shell.ActiveDetailOpen())
    {
        (k == ShellKey::Left || k == ShellKey::Right || k == ShellKey::Tab)
            ? (st->folderIdx = static_cast<std::uint8_t>(
                   (st->folderIdx + (k == ShellKey::Left ? 3U : 1U)) % 4U),
               shell.SetActiveCursor(0U))
            : ((k == ShellKey::Enter && cur) ? (static_cast<void>(st->model.SetRead(id, true)),
                                                shell.SetActiveDetailOpen(true))
                                             : StepCursor(shell, k, n));
    }
}

void BuildMailNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    if (const auto* st = shell.ActiveStateAs<MailViewState>(); st)
    {
        if (st->composeOpen)
        {
            const NodeId p = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
            AddFormRow(b, p, "To:", st->Field(0U), "recipient@example.org", st->composeField == 0U,
                       58, true, 26);
            AddFormRow(b, p, "Cc:", st->Field(1U), "", st->composeField == 1U, 58, true, 26);
            AddFormRow(b, p, "Subject:", st->Field(2U), "Subject", st->composeField == 2U, 58, true,
                       26);
            AddSymbianInput(b, p, st->Field(3U), "Write email...", st->composeField == 3U);
        }
        else
        {
            std::array<std::uint32_t, MailInboxModel::kMaxMessages> ids{};
            const std::size_t n = CollectMailIds(*st, ids);
            const std::size_t curIdx = n ? std::min(shell.ActiveCursor(), n - 1U) : 0U;
            const MailMessage* m =
                (shell.ActiveDetailOpen() && n) ? st->model.FindMessage(ids[curIdx]) : nullptr;
            m ? BuildReaderNodes(*m, b, body)
              : BuildInboxNodes(shell, *st, b, body, {ids.data(), n}, curIdx);
        }
        if (st->optionsOpen)
        {
            AddPopupOverlay(b, body, kMailOpts, st->optionsCursor, 4, 164);
        }
    }
}

} // namespace gbx::apps::desktop_shell::views
