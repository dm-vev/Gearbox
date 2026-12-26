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

using namespace api::user_interface::tree;
using namespace mail_client;

constexpr std::uint8_t kReadBit = static_cast<std::uint8_t>(MailFlag::Read);
constexpr std::uint8_t kStarBit = static_cast<std::uint8_t>(MailFlag::Starred);

struct MailSeed
{
    MailFolder folder;
    std::uint8_t flags;
    std::string_view sender, recipient, subject, snippet;
};

constexpr std::array<MailSeed, 5U> kSeedEmails{{
    {MailFolder::Inbox, kStarBit, "ops@gearbox.local", "me@local", "Mesh Relay Healthy",
     "All 3 EU868 nodes synced at -72 dBm RSSI. Solar pack steady at 84%."},
    {MailFolder::Inbox, 0U, "build@gearbox.local", "me@local", "Firmware E72 Tree UI",
     "Unified Layer 2 UiTree stack passed ASan/UBSan and host smoke checks."},
    {MailFolder::Inbox, static_cast<std::uint8_t>(kReadBit | kStarBit), "elena@tdeck.radio",
     "me@local", "Field Test Coordinates",
     "Meet at Ridge Gate 51.507N 0.127W before dusk with spare 18650 cells."},
    {MailFolder::Sent, kReadBit, "me@local", "ops@gearbox.local", "Re: Night Watch Schedule",
     "Confirmed 02:00 UTC relay check. Packet relay latency under 180 ms."},
    {MailFolder::Drafts, 0U, "me@local", "team@gearbox.local", "Daily LoRa Checkin",
     "Queued status report: T-Deck Plus link nominal, 18h battery remaining."},
}};

constexpr std::array<std::string_view, 4U> kFolderNames{"Inbox", "Sent", "Outbox", "Archive"};

struct MailViewState
{
    MailInboxModel model{};
    std::uint8_t folderIdx{0U}, composeField{0U};
    bool unreadOnly{false}, composeOpen{false};
    std::array<char, 48U> to{};
    std::array<char, 64U> subject{};
    std::array<char, 160U> body{};
    std::size_t toLen{0U}, subjectLen{0U}, bodyLen{0U};
};

[[nodiscard]] std::size_t CollectMailIds(const MailViewState& st,
                                         std::span<std::uint32_t> out) noexcept
{
    const MailFolder f = (st.folderIdx == 2U)
                             ? MailFolder::Drafts
                             : ((st.folderIdx == 3U) ? MailFolder::Sent : MailFolder::Inbox);
    std::array<std::uint32_t, MailInboxModel::kMaxMessages> raw{};
    const std::size_t rawN =
        (st.folderIdx == 1U) ? st.model.Search("", raw) : st.model.ListFolder(f, raw);
    std::size_t outN = 0U;
    for (std::size_t i = 0U; i < rawN && outN < out.size(); ++i)
    {
        const MailMessage* m = st.model.FindMessage(raw[i]);
        if ((m != nullptr) && (st.folderIdx != 1U || m->IsStarred()) &&
            (!st.unreadOnly || !m->IsRead()))
        {
            out[outN++] = raw[i];
        }
    }
    return outN;
}

void AddMailRecord(MailInboxModel& model, const MailSeed& s, std::uint64_t ts) noexcept
{
    MailMessage msg{0U, s.folder, s.flags, ts, {}, {}, {}, {}};
    (void)msg.sender.assign(s.sender);
    (void)msg.recipient.assign(s.recipient);
    (void)msg.subject.assign(s.subject);
    (void)msg.snippet.assign(s.snippet);
    (void)model.AddMessage(msg);
}

void AddLabel(UiBuilder& b, NodeId parent, std::int16_t h, std::string_view text, E72FontFace font,
              std::uint8_t flags = kFlagDarkBg, std::uint16_t color = 0U,
              E72TextAlign align = E72TextAlign::Start) noexcept
{
    if (const NodeId id = b.AddNode(parent, UiNodeKind::Label, h, UiSizeMode::Fixed);
        id != kInvalidNode)
    {
        auto& n = b.Tree().Node(id);
        n.font = font;
        n.flags |= flags;
        n.customColor = color;
        n.align = align;
        b.SetTexts(id, text);
    }
}

void StartCompose(MailViewState& st, const MailMessage* replyTo) noexcept
{
    st.composeOpen = true;
    st.to[0U] = st.subject[0U] = st.body[0U] = '\0';
    st.toLen = st.subjectLen = st.bodyLen = 0U;
    st.composeField = (replyTo != nullptr) ? 2U : 0U;
    if (replyTo != nullptr)
    {
        st.toLen = foundation::BufferWriter{st.to}.write(replyTo->sender.view()).size();
        foundation::BufferWriter sw{st.subject};
        st.subjectLen = sw.write(replyTo->subject.view().starts_with("Re: ") ? "" : "Re: ")
                            .write(replyTo->subject.view())
                            .size();
    }
}

void HandleComposeInput(DesktopShell& shell, MailViewState& st, const ShellInputEvent& ev,
                        std::uint64_t nowMs) noexcept
{
    if (ev.key == ShellKey::Tab || ev.key == ShellKey::Down || ev.key == ShellKey::Up)
    {
        st.composeField = static_cast<std::uint8_t>(
            (st.composeField + ((ev.key == ShellKey::Up) ? 2U : 1U)) % 3U);
    }
    else if (ev.key == ShellKey::Enter && st.toLen > 0U && st.subjectLen > 0U)
    {
        const std::string_view to{st.to.data(), st.toLen};
        const std::string_view subj{st.subject.data(), st.subjectLen};
        const std::string_view body{st.body.data(), st.bodyLen};
        if (st.model.SetDraft(to, subj, body).is_ok() &&
            st.model.QueueDraftForSend(nowMs).has_value())
        {
            AddMailRecord(st.model, {MailFolder::Drafts, 0U, "me@local", to, subj, body}, nowMs);
            st.composeOpen = st.unreadOnly = false;
            st.folderIdx = 2U;
            shell.SetActiveCursor(0U);
            shell.SetActiveDetailOpen(false);
        }
    }
    else
    {
        char* buf = (st.composeField == 0U)
                        ? st.to.data()
                        : ((st.composeField == 1U) ? st.subject.data() : st.body.data());
        const std::size_t cap =
            (st.composeField == 0U) ? 48U : ((st.composeField == 1U) ? 64U : 160U);
        std::size_t& len = (st.composeField == 0U)
                               ? st.toLen
                               : ((st.composeField == 1U) ? st.subjectLen : st.bodyLen);
        (void)EditLineInput(buf, cap, len, ev);
    }
}

void HandleMailChar(DesktopShell& shell, MailViewState& st, char ch, const MailMessage* cur,
                    std::uint32_t curId) noexcept
{
    if (ch == 'c' || ch == 'C')
    {
        StartCompose(st, nullptr);
    }
    else if ((ch == 'r' || ch == 'R') && cur != nullptr)
    {
        StartCompose(st, cur);
    }
    else if (ch == '*' && cur != nullptr)
    {
        (void)st.model.ToggleStar(curId);
    }
    else if ((ch == 'a' || ch == 'A') && cur != nullptr)
    {
        (void)st.model.MoveToFolder(curId, MailFolder::Archive);
        shell.SetActiveDetailOpen(false);
    }
    else if (!shell.ActiveDetailOpen() && (ch == 'f' || ch == 'F'))
    {
        st.unreadOnly = !st.unreadOnly;
        shell.SetActiveCursor(0U);
    }
}

void BuildComposeNodes(const MailViewState& st, UiBuilder& b, NodeId body) noexcept
{
    AddTabStrip(b, body, {"Inbox", "Star", "Outbox", "Sent"}, st.folderIdx, true);
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    auto& pn = b.Tree().Node(paper);
    pn.padX = 6;
    pn.padY = 5;
    pn.gap = 4;
    AddLabel(b, paper, 16, "Compose / Reply", E72FontFace::Bold14);
    constexpr std::array<std::string_view, 3U> kPfx{"To: ", "Subj: ", "Body: "};
    const std::array<std::string_view, 3U> vals{std::string_view{st.to.data(), st.toLen},
                                                std::string_view{st.subject.data(), st.subjectLen},
                                                std::string_view{st.body.data(), st.bodyLen}};
    for (std::size_t i = 0U; i < 3U; ++i)
    {
        std::array<char, 176U> line{};
        const bool act = (st.composeField == i);
        foundation::BufferWriter w{line};
        w.write(act ? "> " : "  ").write(kPfx[i]).write(vals[i]).write(act ? "_" : "");
        b.SetTexts(b.AddNode(paper, UiNodeKind::TextInput, 28, UiSizeMode::Fixed), w.view());
    }
    AddLabel(b, paper, 14, "Tab:Field  Enter:Send  Back:Cancel", E72FontFace::Small13, 0U, 0x4208U);
    AddActionStrip(b, body, {"Tab:Next", "Enter:Send", "Back:Drop"});
}

} // namespace

void InitMailView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    auto* st = shell.EmplaceActiveState<MailViewState>();
    for (const auto& seed : kSeedEmails)
    {
        AddMailRecord(st->model, seed, nowMs);
    }
}

void HandleMailInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* st = shell.ActiveStateAs<MailViewState>();
    if (st == nullptr || ev.key == ShellKey::Back)
    {
        (st != nullptr && st->composeOpen)
            ? static_cast<void>(st->composeOpen = false)
            : ((st != nullptr && shell.ActiveDetailOpen()) ? shell.SetActiveDetailOpen(false)
                                                           : shell.ReturnHome());
        return;
    }
    if (st->composeOpen)
    {
        HandleComposeInput(shell, *st, ev, nowMs);
        return;
    }
    std::array<std::uint32_t, MailInboxModel::kMaxMessages> ids{};
    const std::size_t n = CollectMailIds(*st, ids);
    const std::uint32_t curId = (n > 0U) ? ids[std::min(shell.ActiveCursor(), n - 1U)] : 0U;
    const MailMessage* cur = (n > 0U) ? st->model.FindMessage(curId) : nullptr;
    if (ev.key == ShellKey::Char)
    {
        HandleMailChar(shell, *st, ev.ascii, cur, curId);
    }
    else if (!shell.ActiveDetailOpen())
    {
        if (ev.key == ShellKey::Left || ev.key == ShellKey::Right || ev.key == ShellKey::Tab)
        {
            st->folderIdx = static_cast<std::uint8_t>(
                (st->folderIdx + ((ev.key == ShellKey::Left) ? 3U : 1U)) % 4U);
            shell.SetActiveCursor(0U);
        }
        else if (ev.key == ShellKey::Enter && cur != nullptr)
        {
            (void)st->model.SetRead(curId, true);
            shell.SetActiveDetailOpen(true);
        }
        else
        {
            StepCursor(shell, ev.key, n);
        }
    }
}

void BuildMailNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = shell.ActiveStateAs<MailViewState>();
    if (st == nullptr)
    {
        return;
    }
    if (st->composeOpen)
    {
        BuildComposeNodes(*st, b, body);
        return;
    }
    std::array<std::uint32_t, MailInboxModel::kMaxMessages> ids{};
    const std::size_t n = CollectMailIds(*st, ids);
    const std::size_t curIdx = (n > 0U) ? std::min(shell.ActiveCursor(), n - 1U) : 0U;
    if (shell.ActiveDetailOpen() && n > 0U)
    {
        if (const MailMessage* m = st->model.FindMessage(ids[curIdx]); m != nullptr)
        {
            AddDetailPaper(b, body, m->subject.view(), {}, m->snippet.view());
            const NodeId meta = b.AddNode(body, UiNodeKind::Paper, 72, UiSizeMode::Fixed);
            const std::string_view stTxt = m->IsStarred() ? (m->IsRead() ? "Read *" : "Unread *")
                                                          : (m->IsRead() ? "Read" : "Unread");
            AddInfoRow(b, meta, "From", m->sender.view(), false, true);
            AddInfoRow(b, meta, "Folder", kFolderNames[static_cast<std::size_t>(m->folder) & 3U],
                       false, true);
            AddInfoRow(b, meta, "Status", stTxt, false, true);
            AddActionStrip(b, body, {"r:Reply", "*:Star", "a:Arch", "c:New"});
            return;
        }
    }
    AddTabStrip(b, body, {"Inbox", "Star", "Outbox", "Sent"}, st->folderIdx, true);
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    b.SetTexts(b.AddNode(paper, UiNodeKind::MailFilterBar, 24, UiSizeMode::Fixed),
               st->unreadOnly ? "Unread" : "All", "Date");
    b.SetTexts(b.AddNode(paper, UiNodeKind::MailGroupHeader, 20, UiSizeMode::Fixed),
               shell.IsRussian() ? "Сегодня · 27.11.2009" : "Today · 27/11/2009");
    if (n == 0U)
    {
        AddLabel(b, paper, 32, shell.IsRussian() ? "Нет писем" : "No messages",
                 E72FontFace::Title16, kFlagDarkBg, 0U, E72TextAlign::Center);
        return;
    }
    const std::size_t first = (curIdx >= 3U) ? (curIdx - 2U) : 0U;
    for (std::size_t i = first; i < std::min(n, first + 3U); ++i)
    {
        const MailMessage* m = st->model.FindMessage(ids[i]);
        const NodeId r = b.AddNode(paper, UiNodeKind::MailItemRow, 42, UiSizeMode::Fixed);
        if (m == nullptr || r == kInvalidNode)
        {
            continue;
        }
        b.Tree().Node(r).flags |= (i == curIdx) ? kFlagSelected : kFlagNone;
        std::array<char, 68U> subjBuf{};
        foundation::BufferWriter sw{subjBuf};
        sw.write(m->IsStarred() ? "* " : "").write(m->subject.view());
        const std::string_view badge =
            m->IsStarred() ? (m->IsRead() ? "STAR" : "*NEW") : (m->IsRead() ? "READ" : "NEW");
        b.SetTexts(r, m->sender.view(), badge, sw.view());
    }
    if (const NodeId sb =
            (n > 3U) ? b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 90, 6, 126) : kInvalidNode;
        sb != kInvalidNode)
    {
        b.Tree().Node(sb).i0 = 3;
        b.Tree().Node(sb).i1 = static_cast<std::int32_t>(n);
        b.Tree().Node(sb).i2 = static_cast<std::int32_t>(first);
    }
}

} // namespace gbx::apps::desktop_shell::views
