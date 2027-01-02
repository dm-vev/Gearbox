// The local SMS editor has no transport. Its buffers must never enter the mail outbox.
#pragma once
#include "DesktopShellMailCompose.hpp"
#include "gbx/Api/System/TimeZone.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include <algorithm>

namespace gbx::apps::desktop_shell::views
{
void BuildSmsNodes(UiBuilder&, NodeId, std::string_view, std::string_view, bool) noexcept;
namespace mail_detail
{
using namespace api::user_interface::tree;
struct InboxState final : MailViewState
{
    bool folders{}, sms{}, editingBody{}, oldestFirst{};
    std::uint8_t folderCursor{};
    std::size_t suggestion{};
    std::array<char, 40> number{};
    std::array<char, 161> message{};
    std::size_t numberSize{}, messageSize{};
};
inline SV GroupDate(std::uint64_t epochDay, std::span<char, 40> buffer) noexcept
{
    const auto date =
        api::system::CivilDateTime::civil_from_days(static_cast<std::int64_t>(epochDay));
    return foundation::BufferWriter{buffer}
        .write_u64(date.day)
        .write(".")
        .write_u64(date.month)
        .write(".")
        .write_u64(date.year)
        .view();
}

inline SV FolderName(const MailViewState& st, std::size_t index) noexcept
{
    constexpr SV folders[]{"Inbox", "Starred", "Outbox", "Sent", "Drafts"};
    return !st.live && index == 2 ? "Drafts" : folders[index];
}
struct Matches
{
    std::array<SV, 3> addresses{};
    std::size_t size{};
};

inline Matches Complete(const InboxState& st) noexcept
{
    Matches result{};
    if (st.composeField != 0 || st.Field(0).empty())
    {
        return result;
    }
    std::array<std::uint32_t, MailInboxModel::kMaxMessages> ids{};
    const auto count = st.Model().Search("", ids);
    for (std::size_t i = 0; i < count && result.size < result.addresses.size(); ++i)
    {
        const auto* mail = st.Model().FindMessage(ids[i]);
        if (!mail)
        {
            continue;
        }
        const auto name = mail->sender.view();
        const auto left = name.find('<'), right = name.find('>');
        const SV address =
            left < right && right != SV::npos ? name.substr(left + 1, right - left - 1) : name;
        if (address.size() < 48 && address.find('@') != SV::npos && address != st.Field(0) &&
            foundation::AsciiText::ContainsIgnoreCase(name, st.Field(0)) &&
            std::find(result.addresses.begin(), result.addresses.end(), address) ==
                result.addresses.end())
        {
            result.addresses[result.size++] = address;
        }
    }
    return result;
}

inline void EditCompose(DesktopShell& shell, InboxState& st, const ShellInputEvent& ev,
                        std::uint64_t now) noexcept
{
    const auto matches = Complete(st);
    const auto key = ev.key;
    if (matches.size && (key == ShellKey::Up || key == ShellKey::Down))
    {
        st.suggestion =
            (st.suggestion + (key == ShellKey::Up ? matches.size - 1 : 1)) % matches.size;
        return;
    }
    if (matches.size && (key == ShellKey::Right || (key == ShellKey::Enter && st.Field(2).empty())))
    {
        const auto address = matches.addresses[st.suggestion % matches.size];
        st.flen[0] = foundation::BufferWriter{st.fld[0]}.write(address).size();
        if (st.live)
        {
            (void)SaveDraft(shell, st);
        }
        st.composeField = 2;
        st.suggestion = 0;
        return;
    }
    st.suggestion = 0;
    HandleCompose(shell, st, ev, now);
}

inline void AuxiliaryInput(DesktopShell& shell, InboxState& st, const ShellInputEvent& ev) noexcept
{
    const auto key = ev.key;
    if (key == ShellKey::Back)
    {
        st.folders = st.sms = false;
    }
    else if (st.folders)
    {
        if (key == ShellKey::Enter)
        {
            st.folderIdx = st.folderCursor;
            shell.SetActiveDetailOpen(false);
            shell.SetActiveCursor(0);
            st.folders = false;
        }
        else if (key == ShellKey::Up || key == ShellKey::Down)
        {
            st.folderCursor = (st.folderCursor + (key == ShellKey::Up ? (st.live ? 4 : 3) : 1)) %
                              (st.live ? 5 : 4);
        }
    }
    else if (key == ShellKey::Enter || key == ShellKey::Tab || key == ShellKey::Up ||
             key == ShellKey::Down)
    {
        st.editingBody = !st.editingBody;
    }
    else if (st.editingBody)
    {
        (void)EditLineInput(st.message.data(), st.message.size(), st.messageSize, ev);
    }
    else
    {
        (void)EditLineInput(st.number.data(), st.number.size(), st.numberSize, ev);
    }
}

inline void BuildCompose(const InboxState& st, UiBuilder& b, NodeId body) noexcept
{
    b.AddAbsolute(body, UiNodeKind::Paper, 0, 21, 320, 198);
    constexpr SV labels[]{"To:", "Cc:", "Subject:", ""};
    for (int i = 0; i < 4; ++i)
    {
        if (st.live && i == 1)
            continue;
        const auto id =
            b.AddAbsolute(body, UiNodeKind::TextInput, 0, 21 + (st.live && i > 1 ? i - 1 : i) * 47,
                          312, i == 3 ? (st.live ? 94 : 57) : 47);
        auto& field = b.Tree().Node(id);
        field.flags |= kFlagActive;
        field.flags |= st.composeField == i ? kFlagSelected : kFlagNone;
        field.i0 = i;
        b.SetTexts(id, st.Field(i), labels[i]);
    }
    const auto matches = Complete(st);
    for (std::size_t i = 0; i < matches.size; ++i)
    {
        const auto id = b.AddAbsolute(body, UiNodeKind::TextInput, 35, 70 + 23 * i, 257, 23);
        auto& row = b.Tree().Node(id);
        row.flags |= kFlagActive | kFlagExpanded;
        row.flags |= i == st.suggestion % matches.size ? kFlagSelected : kFlagNone;
        b.SetTexts(id, matches.addresses[i]);
    }
}

inline void FolderMenu(UiBuilder& b, NodeId body, const InboxState& st) noexcept
{
    for (int i = 0; i < (st.live ? 5 : 4); ++i)
    {
        const auto id = b.AddAbsolute(body, UiNodeKind::MailFilterBar, 25, 25 + i * 32, 192, 32);
        auto& row = b.Tree().Node(id);
        row.flags |= kFlagExpanded;
        row.flags |= i == st.folderCursor ? kFlagSelected : kFlagNone;
        b.SetTexts(id, FolderName(st, i));
    }
}
inline bool Pending(const MailViewState& st) noexcept
{
    return st.live && (st.folderIdx == 2 || st.folderIdx == 4);
}

inline std::size_t PendingCount(const MailViewState& st) noexcept
{
    return st.folderIdx == 2 ? st.Model().OutboxCount() : st.Model().GetDraft().active;
}

inline void PendingRows(const DesktopShell& sh, const InboxState& st, UiBuilder& b,
                        NodeId body) noexcept
{
    const auto filter = b.AddAbsolute(body, UiNodeKind::MailFilterBar, 0, 21, 320, 27);
    b.SetTexts(filter, FolderName(st, st.folderIdx), st.folderIdx == 2 ? "Queued" : "Edit");
    const auto paper = b.AddAbsolute(body, UiNodeKind::Paper, 0, 48, 320, 171);
    const auto n = PendingCount(st);
    if (!n)
    {
        const auto empty = b.AddNode(paper, UiNodeKind::Label, 40, UiSizeMode::Fixed);
        b.Tree().Node(empty).flags |= kFlagDarkBg;
        b.SetTexts(empty, st.folderIdx == 2 ? "No pending mail" : "No draft");
        return;
    }
    const auto cur = std::min(sh.ActiveCursor(), n - 1);
    const auto first = cur > 2 ? cur - 2 : 0;
    const auto& d = st.Model().GetDraft();
    for (auto i = first; i < n && i < first + 3; ++i)
    {
        const auto* q = st.folderIdx == 2 ? st.Model().QueuedAt(i) : nullptr;
        const auto row =
            b.AddAbsolute(paper, UiNodeKind::MailItemRow, 0, 48 + 46 * (i - first), 311, 46);
        if (i == cur)
            b.Tree().Node(row).flags |= kFlagSelected;
        b.SetTexts(row, q ? q->recipient.view() : d.recipient.view(), q ? "Queued" : "Draft",
                   q ? q->subject.view() : d.subject.view());
    }
}

struct WrappedText
{
    std::array<SV, 16> text{};
    std::size_t count{};
};
inline WrappedText ReaderLines(SV txt) noexcept
{
    WrappedText result{};
    std::size_t lc = 0U;
    for (std::size_t pos = 0U; pos < txt.size() && lc < 16U; ++lc)
    {
        std::size_t len = std::min<std::size_t>(40U, txt.size() - pos);
        const std::size_t sp =
            (pos + len < txt.size()) ? txt.substr(pos, len).rfind(' ') : SV::npos;
        len = (sp != SV::npos && sp > 12U) ? sp : len;
        result.text[lc] = txt.substr(pos, len);
        pos += len + ((pos + len < txt.size() && txt[pos + len] == ' ') ? 1U : 0U);
    }
    result.count = lc;
    return result;
}
inline void BuildReaderNodes(const DesktopShell& sh, const MailMessage& m, std::uint8_t scroll,
                             UiBuilder& b, NodeId body) noexcept
{
    const NodeId hdr = b.AddNode(body, UiNodeKind::Paper, 98, UiSizeMode::Fixed);
    std::array<char, 40U> dBuf{};
    AddFormRow(b, hdr, "From:", m.sender.view(), "", false, 58, true, 18);
    AddFormRow(b, hdr, "To:", m.recipient.view(), "", false, 58, true, 18);
    AddFormRow(b, hdr,
               "Date:", live_comms::FormatMailDate(sh, m.timestampMs, seeds::kSeedDayMs, dBuf), "",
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
    const auto lines = ReaderLines(m.snippet.view());
    for (std::size_t i = scroll; i < lines.count && i < scroll + 5U; ++i)
    {
        const NodeId ln = b.AddNode(cnt, UiNodeKind::Label, 15, UiSizeMode::Fixed);
        b.Tree().Node(ln).flags |= kFlagDarkBg;
        b.SetTexts(ln, lines.text[i]);
    }
    AddAppScrollbar(b, body, 25, 189, 5U, lines.count, scroll);
}

} // namespace mail_detail
} // namespace gbx::apps::desktop_shell::views
