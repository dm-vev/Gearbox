// Gearbox6 OS — Mail view state and draft editing.
#pragma once
#include "DesktopShellCommsLive.hpp"
#include "DesktopShellSeeds.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
namespace gbx::apps::desktop_shell::views::mail_detail
{
using namespace mail_client;
using SV = std::string_view;
constexpr std::size_t kMailCkptBytes =
    foundation::CheckpointHeader::kEncodedBytes + MailInboxModel::kMaxPayloadBytes + 128U;

struct MailViewState
{
    MailInboxModel local{};
    MailInboxModel* live{};
    SV notice{};
    MailInboxModel& Model() noexcept { return live ? *live : local; }
    const MailInboxModel& Model() const noexcept { return live ? *live : local; }
    std::array<std::uint8_t, kMailCkptBytes> ckpt{};
    std::uint8_t folderIdx{0U}, composeField{0U}, readerScroll{0U};
    bool composeOpen{false}, optionsOpen{false};
    std::size_t optionsCursor{0U};
    std::array<std::array<char, 160U>, 4U> fld{};
    std::array<std::size_t, 4U> flen{};
    [[nodiscard]] SV Field(std::size_t i) const noexcept { return {fld[i].data(), flen[i]}; }
};

inline void StartCompose(MailViewState& st, const MailMessage* msg, bool fwd) noexcept
{
    st.composeOpen = true;
    st.notice = {};
    st.optionsOpen = false;
    st.fld = {};
    st.flen = {};
    st.composeField = (msg && !fwd) ? 3U : 0U;
    if (msg)
    {
        const SV raw = msg->folder == MailFolder::Sent ? msg->recipient.view() : msg->sender.view(),
                 pfx = fwd ? "Fwd: " : "Re: ";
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

inline void ResumeDraft(MailViewState& st) noexcept
{
    const auto& draft = st.Model().GetDraft();
    StartCompose(st, nullptr, false);
    st.flen[0] = foundation::BufferWriter{st.fld[0]}.write(draft.recipient.view()).size();
    st.flen[2] = foundation::BufferWriter{st.fld[2]}.write(draft.subject.view()).size();
    st.flen[3] = foundation::BufferWriter{st.fld[3]}.write(draft.body.view()).size();
}

inline bool SaveDraft(DesktopShell& shell, MailViewState& st) noexcept
{
    if (!st.live)
        return true;
    auto& binding = *shell.LiveContext()->mail;
    if (!binding.SetDraft(st.Field(0), st.Field(2), st.Field(3)).is_ok() ||
        !live_comms::Persist(shell, binding, st.ckpt))
    {
        st.notice = "Draft save failed";
        return false;
    }
    st.notice = {};
    return true;
}

inline void SendDraft(DesktopShell& shell, MailViewState& st) noexcept
{
    auto& binding = *shell.LiveContext()->mail;
    const auto address = st.Field(0);
    const auto at = address.find('@');
    if (at == SV::npos || !at || at + 1 >= address.size() ||
        address.find_first_of(" ,;\r\n") != SV::npos || address.find('@', at + 1) != SV::npos ||
        st.Field(2).empty())
    {
        st.notice = "Check recipient and subject";
        return;
    }
    if (!SaveDraft(shell, st))
        return;
    const auto& clock = shell.LiveClock();
    if (!binding.SendDraftToOutbox(clock.synced ? clock.utcEpochSeconds * 1000ULL : 0))
    {
        st.notice = "Queue failed, draft retained";
        return;
    }
    st.composeOpen = false;
    st.folderIdx = 2;
    shell.SetActiveDetailOpen(false);
    shell.SetActiveCursor(st.Model().OutboxCount() - 1);
    st.notice =
        live_comms::Persist(shell, binding, st.ckpt) ? "Queued" : "Queued, cache write failed";
}

inline void HandleCompose(DesktopShell& shell, MailViewState& st, const ShellInputEvent& ev,
                          std::uint64_t nowMs) noexcept
{
    if (ev.key == ShellKey::Tab || ev.key == ShellKey::Down || ev.key == ShellKey::Up)
    {
        st.composeField =
            static_cast<std::uint8_t>((st.composeField + (ev.key == ShellKey::Up ? 3U : 1U)) % 4U);
    }
    if (st.live && st.composeField == 1)
        st.composeField = ev.key == ShellKey::Up ? 0 : 2;
    if (st.live && ev.key == ShellKey::Enter)
        return SendDraft(shell, st);
    if (ev.key == ShellKey::Enter && st.flen[0U] > 0U && st.flen[2U] > 0U)
    {
        if (shell.LiveContext())
            return;
        if (st.Model().SetDraft(st.Field(0U), st.Field(2U), st.Field(3U)).is_ok() &&
            st.Model().QueueDraftForSend(nowMs).has_value())
        {
            MailMessage msg{
                0U, MailFolder::Drafts, 0U, (seeds::kSeedDayMs + 614ULL * 60000ULL), {}, {}, {},
                {}};
            (void)(msg.sender.assign("Alex Morgan") && msg.recipient.assign(st.Field(0U)) &&
                   msg.subject.assign(st.Field(2U)) && msg.snippet.assign(st.Field(3U)) &&
                   st.Model().AddMessage(msg).is_ok());
            st.composeOpen = false, st.folderIdx = 2U;
            shell.SetActiveCursor(0U), shell.SetActiveDetailOpen(false);
        }
    }
    else
    {
        const std::size_t f = std::min<std::size_t>(st.composeField, 3U);
        const std::size_t cap = (f == 3U) ? 160U : (f == 2U ? 64U : 48U);
        if (EditLineInput(st.fld[f].data(), cap, st.flen[f], ev))
        {
            (void)SaveDraft(shell, st);
        }
        else if (ev.key == ShellKey::Char)
            st.notice = "Field full";
    }
}

} // namespace gbx::apps::desktop_shell::views::mail_detail
