#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/AiAssistant/AiSessionModel.hpp"
#include "gbx/Applications/MailClient/MailInboxModel.hpp"
#include "gbx/Applications/MeshCommunicator/MeshChatController.hpp"
#include "gbx/Applications/RssReader/RssFeedStore.hpp"
#include "gbx/Applications/TelegramCommunicator/TelegramChatController.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using api::graphics::e72::E72FontFace;
using api::graphics::e72::E72IconId;
using api::graphics::e72::E72IconSize;
using api::user_interface::tree::kFlagSelected;
using api::user_interface::tree::kInvalidNode;

struct AiViewState
{
    ai_assistant::AiSessionModel model{};
    std::array<char, 65U> input{};
    std::size_t inputLen{0U};
};

void BuildMailNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* mail = shell.ActiveStateAs<mail_client::MailInboxModel>();
    std::array<std::uint32_t, mail_client::MailInboxModel::kMaxMessages> ids{};
    const std::size_t n =
        (mail != nullptr) ? mail->ListFolder(mail_client::MailFolder::Inbox, ids) : 0U;
    if (shell.ActiveDetailOpen() && n > 0U)
    {
        const auto* m = mail->FindMessage(ids[std::min(shell.ActiveCursor(), n - 1U)]);
        if (m != nullptr)
        {
            AddDetailPaper(b, body, m->subject.view(), m->sender.view(), m->snippet.view());
            return;
        }
    }
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    const NodeId filt = b.AddNode(paper, UiNodeKind::MailFilterBar, 26, UiSizeMode::Fixed);
    b.SetTexts(filt, shell.IsRussian() ? "Входящие" : "Inbox", shell.IsRussian() ? "Дата" : "Date");
    const NodeId grp = b.AddNode(paper, UiNodeKind::MailGroupHeader, 22, UiSizeMode::Fixed);
    b.SetTexts(grp, shell.IsRussian() ? "Сегодня · 27.11.2009" : "Today · 27/11/2009");
    for (std::size_t i = 0U; i < std::min<std::size_t>(n, 3U); ++i)
    {
        const auto* m = mail->FindMessage(ids[i]);
        if (m == nullptr)
        {
            continue;
        }
        const NodeId r = b.AddNode(paper, UiNodeKind::MailItemRow, 42, UiSizeMode::Fixed);
        if (r != kInvalidNode)
        {
            if (i == shell.ActiveCursor())
            {
                b.Tree().Node(r).flags |= kFlagSelected;
            }
            b.SetTexts(r, m->sender.view(), m->IsRead() ? "READ" : "NEW", m->subject.view());
        }
    }
    const NodeId sb = b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 74, 6, 138);
    if (sb != kInvalidNode)
    {
        b.Tree().Node(sb).i0 = 3;
        b.Tree().Node(sb).i1 = static_cast<std::int32_t>(std::max<std::size_t>(n, 3U));
        b.Tree().Node(sb).i2 = 0;
    }
}

void BuildRssNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* rss = shell.ActiveStateAs<rss_reader::RssFeedStore>();
    std::array<std::uint32_t, rss_reader::RssFeedStore::kMaxArticles> ids{};
    const std::size_t n = (rss != nullptr) ? rss->FilterArticles(rss_reader::RssFilter{}, ids) : 0U;
    if (shell.ActiveDetailOpen() && n > 0U)
    {
        const auto* a = rss->FindArticle(ids[std::min(shell.ActiveCursor(), n - 1U)]);
        if (a != nullptr)
        {
            AddDetailPaper(b, body, a->title.view(), "Atom/RSS", a->snippet.view());
            return;
        }
    }
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 26, UiSizeMode::Fixed);
    if (hdr != kInvalidNode)
    {
        b.Tree().Node(hdr).icon = E72IconId::Rss;
        b.SetTexts(hdr, "Gearbox Dev Feed", "RSS 2.0");
    }
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    for (std::size_t i = 0U; i < std::min<std::size_t>(n, 5U); ++i)
    {
        const auto* a = rss->FindArticle(ids[i]);
        if (a == nullptr)
        {
            continue;
        }
        const NodeId r = b.AddNode(list, UiNodeKind::ListRow, 32, UiSizeMode::Fixed);
        if (r != kInvalidNode)
        {
            auto& rn = b.Tree().Node(r);
            rn.icon = E72IconId::Rss;
            rn.iconSize = E72IconSize::S16;
            rn.font = E72FontFace::Title16;
            rn.i0 = 1;
            rn.i1 = 1;
            if (i == shell.ActiveCursor())
            {
                rn.flags |= kFlagSelected;
            }
            b.SetTexts(r, a->title.view(), a->IsRead() ? "READ" : "NEW");
        }
    }
}

void BuildAiNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = shell.ActiveStateAs<AiViewState>();
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 26, UiSizeMode::Fixed);
    if (hdr != kInvalidNode)
    {
        b.Tree().Node(hdr).icon = E72IconId::Aichat;
        b.SetTexts(hdr, shell.IsRussian() ? "ИИ Ассистент" : "AI Assist", "Offline");
    }
    const NodeId feed = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    if (st != nullptr)
    {
        const std::size_t count = st->model.TurnCount();
        const std::size_t start = (count > 3U) ? (count - 3U) : 0U;
        for (std::size_t i = start; i < count; ++i)
        {
            const auto* turn = st->model.GetTurnAt(i);
            if (turn == nullptr)
            {
                continue;
            }
            const NodeId msg = b.AddNode(feed, UiNodeKind::ChatMessage, 40, UiSizeMode::Fixed);
            const bool isUser = (turn->role == ai_assistant::AiRole::User);
            b.SetTexts(msg, isUser ? "You" : "AI", isUser ? "TX" : "LOCAL", turn->text.view());
        }
        std::array<char, 72U> inpBuf{};
        foundation::BufferWriter iw{inpBuf};
        iw.write("AI> ").write({st->input.data(), st->inputLen}).write("_");
        const NodeId inp = b.AddNode(body, UiNodeKind::TextInput, 26, UiSizeMode::Fixed);
        b.SetTexts(inp, iw.view());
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
        (void)msg.sender.assign("build@gearbox.local");
        (void)msg.subject.assign("Firmware E72 Tree UI");
        (void)msg.snippet.assign("Unified Layer 2 UiTree stack verified.");
        (void)m->AddMessage(msg);
    }
    else if (appId == ActiveAppId::RssReader)
    {
        auto* r = shell.EmplaceActiveState<rss_reader::RssFeedStore>();
        const auto fid = r->SubscribeFeed("Gearbox Dev", "https://gbx.local/rss");
        if (fid.has_value())
        {
            (void)r->PushArticle(fid.value(), "Zero-Heap UiTree API", "Unified S60v3 widgets.",
                                 nowMs);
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
        shell.ActiveDetailOpen() ? shell.SetActiveDetailOpen(false) : shell.ReturnHome();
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

void BuildFeedViewNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    switch (shell.CurrentApp())
    {
    case ActiveAppId::MailClient:
        BuildMailNodes(shell, b, body);
        break;
    case ActiveAppId::RssReader:
        BuildRssNodes(shell, b, body);
        break;
    case ActiveAppId::AiAssistant:
        BuildAiNodes(shell, b, body);
        break;
    case ActiveAppId::TelegramCommunicator:
        BuildTelegramNodes(shell, b, body);
        break;
    default:
        BuildMeshNodes(shell, b, body);
        break;
    }
}

} // namespace gbx::apps::desktop_shell::views
