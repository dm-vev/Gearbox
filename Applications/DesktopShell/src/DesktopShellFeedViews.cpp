#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/AiAssistant/AiSessionModel.hpp"
#include "gbx/Applications/MailClient/MailInboxModel.hpp"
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
    const ThemePalette& t = shell.Theme();
    DrawFocusRow(canvas, {8, 56, 304U, 28U}, "MeshCore EU868 (Active)", "CH0",
                 shell.ActiveCursor() == 0U, t);
    DrawFocusRow(canvas, {8, 92, 304U, 28U}, "Meshtastic LongFast", "STANDBY",
                 shell.ActiveCursor() == 1U, t);
    DrawClippedText(canvas, {10, 140, 300U, 14U}, "Nodes: 3 nearby  RSSI: -78 dBm", t.m_readyOk);
    DrawSoftKeys(canvas, "Back:Home", "LoRa Radio", "Dual-Stack", t);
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
