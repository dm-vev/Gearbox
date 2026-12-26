#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/AiAssistant/AiSessionModel.hpp"
#include "gbx/Applications/MailClient/MailInboxModel.hpp"
#include "gbx/Applications/MeshCommunicator/MeshChatController.hpp"
#include "gbx/Applications/RssReader/RssFeedStore.hpp"
#include "gbx/Applications/TelegramCommunicator/TelegramChatController.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using api::graphics::Rgb565Canvas;
using api::user_interface::ThemePalette;

struct AiViewState
{
    ai_assistant::AiSessionModel model{};
    std::array<char, 65U> input{};
    std::size_t inputLen{0U};
};

void RenderMail(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const auto* mail = shell.ActiveStateAs<mail_client::MailInboxModel>();
    const ThemePalette& t = shell.Theme();
    std::array<std::uint32_t, mail_client::MailInboxModel::kMaxMessages> ids{};
    const std::size_t n =
        (mail != nullptr) ? mail->ListFolder(mail_client::MailFolder::Inbox, ids) : 0U;
    if (shell.ActiveDetailOpen() && n > 0U)
    {
        const auto* m = mail->FindMessage(ids[std::min(shell.ActiveCursor(), n - 1U)]);
        if (m != nullptr)
        {
            DrawDetailCard(canvas, m->subject.view(), m->sender.view(), m->snippet.view(), "Inbox",
                           t);
            return;
        }
    }
    for (std::size_t i = 0U; i < std::min<std::size_t>(n, 6U); ++i)
    {
        const auto* m = mail->FindMessage(ids[i]);
        if (m != nullptr)
        {
            DrawFocusRow(canvas, MakeRect(6, 50 + static_cast<std::int32_t>(i) * 26, 308, 24),
                         m->subject.view(), m->IsRead() ? "READ" : "NEW", i == shell.ActiveCursor(),
                         t);
        }
    }
    DrawSoftKeys(canvas, "Back:Home", "Enter:Read", "IMAP Cache", t);
}

void RenderRss(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const auto* rss = shell.ActiveStateAs<rss_reader::RssFeedStore>();
    const ThemePalette& t = shell.Theme();
    std::array<std::uint32_t, rss_reader::RssFeedStore::kMaxArticles> ids{};
    const std::size_t n = (rss != nullptr) ? rss->FilterArticles(rss_reader::RssFilter{}, ids) : 0U;
    if (shell.ActiveDetailOpen() && n > 0U)
    {
        const auto* a = rss->FindArticle(ids[std::min(shell.ActiveCursor(), n - 1U)]);
        if (a != nullptr)
        {
            DrawDetailCard(canvas, a->title.view(), "", a->snippet.view(), "RSS", t);
            return;
        }
    }
    for (std::size_t i = 0U; i < std::min<std::size_t>(n, 6U); ++i)
    {
        const auto* a = rss->FindArticle(ids[i]);
        if (a != nullptr)
        {
            DrawFocusRow(canvas, MakeRect(6, 50 + static_cast<std::int32_t>(i) * 26, 308, 24),
                         a->title.view(), a->IsRead() ? "READ" : "NEW", i == shell.ActiveCursor(),
                         t);
        }
    }
    DrawSoftKeys(canvas, "Back:Home", "Enter:Read", "Atom/RSS", t);
}

void RenderAi(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const auto* st = shell.ActiveStateAs<AiViewState>();
    const ThemePalette& t = shell.Theme();
    if (st != nullptr)
    {
        const std::size_t count = st->model.TurnCount();
        const std::size_t start = (count > 5U) ? (count - 5U) : 0U;
        for (std::size_t i = start; i < count; ++i)
        {
            const auto* turn = st->model.GetTurnAt(i);
            if (turn == nullptr)
            {
                continue;
            }
            const std::int32_t y = 50 + static_cast<std::int32_t>(i - start) * 26;
            const bool isUser = (turn->role == ai_assistant::AiRole::User);
            DrawClippedText(canvas, MakeRect(8, y, 28, 11),
                            isUser ? "You:" : "AI:", isUser ? t.m_pendingAmber : t.m_accentLink);
            DrawClippedText(canvas, MakeRect(38, y, 274, 11), turn->text.view(), t.m_textPrimary);
        }
        DrawInputLine(canvas, {6, 194, 308U, 20U}, "AI> ", {st->input.data(), st->inputLen}, t);
    }
    DrawSoftKeys(canvas, "Back:Home", "Enter:Queue", "Offline AI", t);
}

void RenderTelegram(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const auto* tg = shell.ActiveStateAs<telegram_communicator::TelegramChatController>();
    const ThemePalette& t = shell.Theme();
    if (tg != nullptr)
    {
        for (std::size_t i = 0U; i < tg->DialogCount() && i < 5U; ++i)
        {
            const auto* dlg = tg->DialogAt(i);
            if (dlg != nullptr)
            {
                DrawFocusRow(canvas, MakeRect(6, 52 + static_cast<std::int32_t>(i) * 28, 308, 24),
                             dlg->title.view(), dlg->unreadCount > 0U ? "UNREAD" : "OK",
                             i == shell.ActiveCursor(), t);
            }
        }
    }
    DrawSoftKeys(canvas, "Back:Home", "MTProto Cache", "Arrows:Nav", t);
}

void RenderMesh(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    using api::mesh_radio::MeshProtocolKind;
    const auto* mesh = shell.ActiveStateAs<mesh_communicator::MeshChatController>();
    const ThemePalette& t = shell.Theme();
    if (mesh != nullptr)
    {
        std::array<char, 64U> hdr{};
        foundation::BufferWriter hw{hdr};
        hw.write(mesh->ActiveProtocol() == MeshProtocolKind::MeshCore ? "MC EU868" : "MT LF")
            .write(" SW:")
            .write_u64(mesh->SwitchCount())
            .write(" ACK:")
            .write_u64(mesh->PendingAckCount());
        DrawClippedText(canvas, {8, 34, 304U, 16U}, hw.view(), t.m_accentLink);
        for (std::size_t i = 0U; i < mesh->ThreadCount() && i < 3U; ++i)
        {
            const auto* th = mesh->ThreadAt(i);
            const std::string_view badge =
                th->parked ? "PARKED" : (th->protocol == MeshProtocolKind::MeshCore ? "MC" : "MT");
            DrawFocusRow(canvas, MakeRect(6, 60 + static_cast<std::int32_t>(i) * 28, 308, 25),
                         th->title.view(), badge, i == mesh->SelectedThreadIndex(), t);
        }
        if (const auto* active = mesh->ActiveThread(); active != nullptr)
        {
            std::array<char, 96U> line{};
            foundation::BufferWriter lw{line};
            lw.write(active->parked ? "[PARKED] " : "LAST> ");
            lw.write(active->lastPreview.view().empty() ? "(empty)" : active->lastPreview.view());
            DrawClippedText(canvas, {8, 152, 304U, 14U}, lw.view(),
                            active->parked ? t.m_pendingAmber : t.m_readyOk);
            const std::string_view prompt =
                active->parked ? "PARK> "
                               : (active->protocol == MeshProtocolKind::MeshCore ? "MC> " : "MT> ");
            DrawInputLine(canvas, {6, 194, 308U, 20U}, prompt, active->draftUtf8.view(), t);
        }
    }
    DrawSoftKeys(canvas, "Back:Home", "Tab:Stack", "Enter:Send", t);
}

void HandleMeshInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* mesh = shell.ActiveStateAs<mesh_communicator::MeshChatController>();
    if (mesh == nullptr)
    {
        return;
    }
    const std::size_t sel = mesh->SelectedThreadIndex();
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        const std::size_t next = (ev.key == ShellKey::Up)
                                     ? (sel > 0U ? sel - 1U : 0U)
                                     : (sel + 1U < mesh->ThreadCount() ? sel + 1U : sel);
        (void)mesh->SelectThread(next);
        shell.SetActiveCursor(next);
    }
    else if (ev.key == ShellKey::Tab)
    {
        (void)mesh->HotSwitchProtocol();
    }
    else if (ev.key == ShellKey::Enter)
    {
        const auto* th = mesh->ActiveThread();
        if (th != nullptr && !th->draftUtf8.view().empty())
        {
            std::array<std::uint8_t, 256U> wire{};
            (void)mesh->ComposeWireMessage(th->draftUtf8.view(), wire, nowMs);
            mesh->MarkActiveRead();
        }
    }
    else if (const auto* th = mesh->ActiveThread(); th != nullptr)
    {
        std::array<char, mesh_communicator::MeshThreadRecord::kMaxDraftBytes + 1U> buf{};
        std::size_t len = th->draftUtf8.size();
        std::copy_n(th->draftUtf8.view().data(), len, buf.data());
        if (EditLineInput(buf.data(), buf.size(), len, ev))
        {
            (void)mesh->SetThreadDraft(sel, {buf.data(), len});
        }
    }
}

} // namespace

void InitFeedView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept
{
    if (appId == ActiveAppId::MailClient)
    {
        auto* m = shell.EmplaceActiveState<mail_client::MailInboxModel>();
        mail_client::MailMessage msg{};
        (void)msg.sender.assign("ops@gearbox.local");
        (void)msg.subject.assign("Mesh Relay Healthy");
        (void)msg.snippet.assign("All 3 nodes synced over EU868 LoRa.");
        msg.timestampMs = nowMs;
        (void)m->AddMessage(msg);
        (void)msg.subject.assign("Firmware Wave E");
        (void)msg.snippet.assign("Interactive 320x240 shell booted.");
        (void)m->AddMessage(msg);
    }
    else if (appId == ActiveAppId::RssReader)
    {
        auto* r = shell.EmplaceActiveState<rss_reader::RssFeedStore>();
        const auto fid = r->SubscribeFeed("Gearbox Dev", "https://gbx.local/rss");
        if (fid.has_value())
        {
            (void)r->PushArticle(fid.value(), "Zero-Heap UI Shell", "Pure C++20 RGB565.", nowMs);
            (void)r->PushArticle(fid.value(), "LoRa Field Notes", "Range reached 4.2 km.", nowMs);
        }
    }
    else if (appId == ActiveAppId::AiAssistant)
    {
        auto* st = shell.EmplaceActiveState<AiViewState>();
        (void)st->model.SetModelPreset(ai_assistant::AiModelPreset::FastLocal);
        (void)st->model.SubmitUserPrompt("Status summary?", nowMs);
    }
    else if (appId == ActiveAppId::TelegramCommunicator)
    {
        auto* tg = shell.EmplaceActiveState<telegram_communicator::TelegramChatController>();
        (void)tg->AddDialog(101LL, 0U, telegram_communicator::DialogKind::DirectUser, "Relay Ops",
                            true);
        (void)tg->AddDialog(102LL, 0U, telegram_communicator::DialogKind::Group, "T-Deck Builders");
        (void)tg->IngestIncoming(101LL, "Ops", "Bridge online!");
    }
    else if (appId == ActiveAppId::MeshCommunicator)
    {
        auto* mesh = shell.EmplaceActiveState<mesh_communicator::MeshChatController>();
        (void)mesh->UpsertThread(0xA1B2C3D4U, api::mesh_radio::MeshProtocolKind::MeshCore,
                                 "Relay Alpha EU868");
        (void)mesh->UpsertThread(0xD4C3B2A1U, api::mesh_radio::MeshProtocolKind::Meshtastic,
                                 "Camp LongFast");
    }
}

void HandleFeedInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    const ActiveAppId app = shell.CurrentApp();
    if (app == ActiveAppId::AiAssistant)
    {
        auto* st = shell.ActiveStateAs<AiViewState>();
        if (ev.key == ShellKey::Back)
        {
            shell.ReturnHome();
        }
        else if (st != nullptr &&
                 !EditLineInput(st->input.data(), st->input.size(), st->inputLen, ev) &&
                 ev.key == ShellKey::Enter && st->inputLen > 0U)
        {
            (void)st->model.SubmitUserPrompt({st->input.data(), st->inputLen}, nowMs);
            st->input[0U] = '\0';
            st->inputLen = 0U;
        }
        return;
    }
    if (app == ActiveAppId::MeshCommunicator)
    {
        ev.key == ShellKey::Back ? shell.ReturnHome() : HandleMeshInput(shell, ev, nowMs);
        return;
    }
    if (ev.key == ShellKey::Back)
    {
        if (shell.ActiveDetailOpen())
        {
            shell.SetActiveDetailOpen(false);
        }
        else
        {
            shell.ReturnHome();
        }
    }
    else if (ev.key == ShellKey::Enter &&
             (app == ActiveAppId::MailClient || app == ActiveAppId::RssReader))
    {
        shell.SetActiveDetailOpen(true);
    }
    else
    {
        StepCursor(shell, ev.key, 6U);
    }
}

void RenderFeedView(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    switch (shell.CurrentApp())
    {
    case ActiveAppId::MailClient:
        RenderMail(shell, canvas);
        break;
    case ActiveAppId::RssReader:
        RenderRss(shell, canvas);
        break;
    case ActiveAppId::AiAssistant:
        RenderAi(shell, canvas);
        break;
    case ActiveAppId::TelegramCommunicator:
        RenderTelegram(shell, canvas);
        break;
    default:
        RenderMesh(shell, canvas);
        break;
    }
}

} // namespace gbx::apps::desktop_shell::views
