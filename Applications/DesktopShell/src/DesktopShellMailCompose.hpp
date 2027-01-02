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

inline void HandleCompose(DesktopShell& shell, MailViewState& st, const ShellInputEvent& ev,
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
        if (ctx && ctx->mail)
        {
            st.composeOpen = !ctx->mail->SetDraft(st.Field(0), st.Field(2), st.Field(3)).is_ok() ||
                             !ctx->mail->SendDraftToOutbox(nowMs);
            if (st.composeOpen)
            {
                (void)ctx->commsStatus.assign("Mail queue failed");
            }
            (void)live_comms::Persist(shell, *ctx->mail, st.ckpt);
            return;
        }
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
        (EditLineInput(st.fld[f].data(), cap, st.flen[f], ev) && shell.LiveContext() &&
         shell.LiveContext()->mail)
            ? (void)shell.LiveContext()->mail->SetDraft(st.Field(0U), st.Field(2U), st.Field(3U))
            : void();
    }
}

} // namespace gbx::apps::desktop_shell::views::mail_detail
