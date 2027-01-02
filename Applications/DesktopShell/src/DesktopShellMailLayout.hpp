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
    bool folders{}, sms{}, editingBody{};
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

constexpr SV kFolders[]{"Inbox", "Starred", "Outbox", "Sent", "Drafts"};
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
            shell.SetActiveCursor(0);
            st.folders = false;
        }
        else if (key == ShellKey::Up || key == ShellKey::Down)
        {
            st.folderCursor = (st.folderCursor + (key == ShellKey::Up ? (st.live ? 4 : 3) : 1)) %
                              (st.live ? 5 : 4);
        }
    }
    else if (key == ShellKey::Tab || key == ShellKey::Up || key == ShellKey::Down)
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
        b.SetTexts(id, kFolders[i]);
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
    b.SetTexts(filter, kFolders[st.folderIdx], st.folderIdx == 2 ? "Queued" : "Edit");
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

inline void MailOption(DesktopShell& sh, InboxState& st, const MailMessage* msg,
                       std::uint32_t id) noexcept
{
    auto& binding = *sh.LiveContext()->mail;
    const auto action = st.optionsCursor;
    if (action == 7)
    {
        st.folders = true;
        st.folderCursor = st.folderIdx;
        return;
    }
    if (action == 6)
    {
        st.notice = binding.RequestSync() ? "Sync requested" : "Sync unavailable";
        return;
    }
    if (action == 1 || (action == 3 && st.Model().GetDraft().active))
    {
        if (st.Model().GetDraft().active)
            ResumeDraft(st);
        else
            st.notice = "No draft";
        return;
    }
    if (action == 3 || ((action == 0 || action == 2) && msg))
    {
        if (st.Model().GetDraft().active)
        {
            st.notice = "Finish or delete your draft";
            return;
        }
        StartCompose(st, action == 3 ? nullptr : msg, action == 2);
        if (msg && action != 3)
            (void)SaveDraft(sh, st);
        return;
    }
    if (action == 4 && msg)
        (void)st.Model().SetRead(id, !msg->IsRead());
    else if (action == 5)
    {
        if (st.folderIdx == 4)
            st.Model().ClearDraft();
        else if (st.folderIdx == 2)
        {
            const auto* q = st.Model().QueuedAt(sh.ActiveCursor());
            if (!q || !binding.Cancel(q->queueId))
            {
                st.notice = "Cannot cancel";
                return;
            }
        }
        else if (!msg || !st.Model().DeleteMessage(id))
        {
            st.notice = "No message";
            return;
        }
        sh.SetActiveDetailOpen(false);
        sh.SetActiveCursor(0);
    }
    else
    {
        st.notice = "Select a message";
        return;
    }
    (void)live_comms::Persist(sh, binding, st.ckpt);
}
inline void NavigateMail(DesktopShell& shell, InboxState* st, const ShellInputEvent& ev,
                         const MailMessage* cur, std::uint32_t id, std::size_t n) noexcept
{
    const auto k = ev.key;
    if (Pending(*st) && k != ShellKey::Char)
    {
        if (k == ShellKey::Enter && st->folderIdx == 4 && PendingCount(*st))
            ResumeDraft(*st);
        else if (k == ShellKey::Up || k == ShellKey::Down)
            StepCursor(shell, k, PendingCount(*st));
        else if (k == ShellKey::Enter)
            st->notice = "Awaiting bridge confirmation";
        else if (k == ShellKey::Left || k == ShellKey::Tab || k == ShellKey::Right)
        {
            st->folderIdx = (st->folderIdx + (k == ShellKey::Left ? 4 : 1)) % 5;
            shell.SetActiveCursor(0);
        }
    }
    else if (k == ShellKey::Char)
    {
        const char lc = static_cast<char>(ev.ascii | 32);
        if (lc == 'f' || (!st->live && lc == 's'))
        {
            st->folders = lc == 'f';
            st->folderCursor = st->folderIdx;
            st->sms = lc == 's';
            return;
        }
        if (st->live && (lc == 'c' || lc == 'r'))
        {
            st->optionsCursor = lc == 'c' ? 3 : 0;
            return MailOption(shell, *st, cur, id);
        }
        lc == 'c' ? StartCompose(*st, nullptr, false)
                  : (lc == 'r' && cur
                         ? StartCompose(*st, cur, false)
                         : (ev.ascii == '*' && cur ? static_cast<void>(st->Model().ToggleStar(id))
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
                   (st->folderIdx + (k == ShellKey::Left ? (st->live ? 4U : 3U) : 1U)) %
                   (st->live ? 5U : 4U)),
               shell.SetActiveCursor(0U))
            : ((k == ShellKey::Enter && cur)
                   ? (static_cast<void>(st->Model().SetRead(id, true)), st->readerScroll = 0U,
                      shell.SetActiveDetailOpen(true))
                   : StepCursor(shell, k, n));
    }
    if (st->live && cur && (k == ShellKey::Enter || (k == ShellKey::Char && ev.ascii == '*')))
    {
        (void)live_comms::Persist(shell, *shell.LiveContext()->mail, st->ckpt);
    }
}

} // namespace mail_detail
} // namespace gbx::apps::desktop_shell::views
