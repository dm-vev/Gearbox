// Gearbox6 OS — live-only service isolation and admission failure tests.
#pragma once
#include "Stage4ShellChecks.hpp"
namespace
{
void TestServiceIsolation() noexcept
{
    ShellFixture f{};
    for (auto app : {App::MailClient, App::TelegramCommunicator, App::MeshCommunicator,
                     App::RssReader, App::AiAssistant})
    {
        f.shell.OpenApp(app, 100);
        f.shell.HandleInput({ds::ShellKey::Char, 's', true}, 101);
        f.shell.HandleInput({ds::ShellKey::Enter, 0, true}, 102);
        f.Draw();
        const auto* label = f.Find(Kind::Label);
        CHECK(label && f.shell.LastUiTree().TextOf(label->text0) == "Service unavailable");
        CHECK(!f.Find(Kind::ChatMessage) && !f.Find(Kind::MailItemRow) && !f.Find(Kind::ListRow));
        f.shell.ReturnHome();
    }
    f.shell.BindLiveContext(nullptr);
    f.shell.OpenApp(App::AiAssistant, 200);
    f.shell.BindLiveContext(&f.live);
    CHECK(f.shell.CurrentApp() == App::None);
}

void TestCommsFailure() noexcept
{
    using namespace gbx::apps;
    AllServicePorts port{};
    port.rejectQueue = true;
    mail_client::MailInboxModel mail{};
    mail_client::MailLiveBinding inbox{mail, port};
    CHECK(inbox.SetDraft("a@example.invalid", "Report", "Text").is_ok());
    CHECK(!inbox.SendDraftToOutbox(40) && mail.OutboxCount() == 0 && mail.GetDraft().active);
    ai_assistant::AiSessionModel ai{};
    ai_assistant::AiLiveBinding assistant{ai, port};
    CHECK(!assistant.SubmitPrompt("offline", 1) && !ai.QueuedPromptCount());
    ai.SetOnline(true);
    CHECK(!assistant.SubmitPrompt("online", 2) && !ai.TurnCount());
    mesh_communicator::MeshChatController mesh{};
    mesh_communicator::MeshLiveBinding radio{mesh, port};
    using namespace gbx::api::mesh_radio;
    CHECK(mesh.UpsertThread(7, MeshProtocolKind::MeshCore, "Peer").is_ok());
    CHECK(mesh.SetThreadDraft(0, "test").is_ok());
    port.failTx = true;
    std::array<std::uint8_t, 256> wire{};
    CHECK(!radio.ComposeTransmit("test", wire, 3));
    CHECK(mesh.ActiveThread()->draftUtf8.view() == "test" && mesh.PendingAckCount() == 0);
    port.failTx = port.rejectQueue = false;
    CHECK(mesh.UpsertThread(kBroadcastNodeNumber32, MeshProtocolKind::MeshCore, "Public").is_ok());
    CHECK(mesh.SelectThread(1).is_ok());
    CHECK(radio.ComposeTransmit("broadcast", wire, 4).has_value() && !mesh.PendingAckCount());
}

void TestArticleRecovery() noexcept
{
    using namespace gbx::apps::rss_reader;
    RssFeedStore store{};
    const auto feed = store.SubscribeFeed("Field", "https://example.invalid/feed");
    CHECK(feed.has_value());
    const auto article =
        store.PushArticle(*feed, "Report", "Weather", 1, "https://example.invalid/1");
    CHECK(article && store.SetSaved(*article, true).is_ok());
    CHECK(store.PushArticle(*feed, "Second", "Update", 2).has_value());
    CHECK(store.UnsubscribeFeed(*feed).is_ok() && store.ArticleCount() == 1);
    std::array<std::uint8_t, RssFeedStore::kMaxPayloadBytes + 32> bytes{};
    const auto n = store.SaveCheckpoint(bytes);
    RssFeedStore restored{};
    CHECK(n && restored.RestoreCheckpoint(std::span{bytes}.first(*n)).is_ok());
    const auto* saved = restored.FindArticle(*article);
    CHECK(saved && saved->IsSaved() && saved->url.view() == "https://example.invalid/1");
}
} // namespace
