// Layer: Verification — synthetic wire batches, actual shell input and SD cache round trips.
#pragma once
namespace cache = sys::bridge;
using Key = ui_apps::ShellKey;
using App = ui_apps::ActiveAppId;

struct CommsInput
{
    ui_apps::DesktopShell& shell;
    void Press(Key k, char c = 0) const noexcept { shell.HandleInput({k, c, true}, 2300); }
    void Type(Text text) const noexcept
    {
        for (const auto c : text)
        {
            Press(Key::Char, c);
        }
    }
    void Option(unsigned n) const noexcept
    {
        Press(Key::Menu);
        for (unsigned i = 0; i < n; ++i)
        {
            Press(Key::Down);
        }
        Press(Key::Enter);
    }
    void Open(App app) const noexcept
    {
        shell.ReturnHome();
        shell.OpenApp(app, 2200);
    }
};

void CheckCommsActions(BridgeWire& w, CommsInput input, cache::Context& ctx,
                       sys::TDeckStorageClock& sc) noexcept
{
    auto& model = ctx.mail->Model();
    if (!model.FindMessage(1))
    {
        return;
    }
    Check(model.ToggleStar(1).is_ok(), "Newer mail state in RAM");
    input.Open(App::MailClient);
    Check(!model.FindMessage(1)->IsStarred(), "Open does not reload a stale checkpoint");
    input.Type("*");
    input.Option(4);
    Check(model.FindMessage(1)->IsStarred() && !model.FindMessage(1)->IsRead(),
          "Live star and mark unread");
    input.Option(5);
    Check(!model.FindMessage(1), "Deleted letter removed");
    std::array<std::uint8_t, 9000> buf{};
    const auto n = sys::detail::ReadByteFile(sc, cache::mail::MailLiveBinding::kCachePath, buf);
    cache::mail::MailInboxModel restored{};
    Check(n && restored.RestoreCheckpoint(std::span{buf}.first(*n)).is_ok() &&
              !restored.FindMessage(1),
          "Deletion is durable");
    auto& tg = ctx.telegram->Controller();
    input.Open(App::TelegramCommunicator);
    input.Press(Key::Enter);
    input.Option(2);
    input.Press(Key::Back);
    input.Press(Key::Enter);
    Check(tg.MessageCount() == 1 && w.pump.StatusSnapshot().pendingOutbox == 0,
          "Scoped search does not enqueue text");
    input.Type("test");
    input.Press(Key::Enter);
    Check(tg.MessageCount() == 2 && tg.MessageAt(1)->queuedOutbox,
          "Real reply remains queued pending ACK");
    {
        std::array<std::uint8_t, cache::svc::OfflineOutboxStore::kMaxCheckpointBytes> scratch{};
        cache::svc::OfflineOutboxStore queue{};
        const auto bytes =
            sys::detail::ReadByteFile(sc, cache::svc::OutboxDiskPersistence::kOutboxPath, scratch);
        Check(bytes && queue.RestoreCheckpoint(std::span{scratch}.first(*bytes)).is_ok() &&
                  queue.Count() == 1,
              "Unconfirmed send is recoverable from SD");
        queue.Resume();
        Check(queue.PeekReady(0) != nullptr, "Recovered send ready after monotonic clock reset");
    }
    const auto request = w.Take(FrameType::OutboxPush);
    wire::CborReader reader{request.payload};
    Check(reader.ReadMapHeader().value_or(0) == 4 && reader.ReadText().value_or("") == "op" &&
              reader.ReadText().value_or("") == "tg_send" &&
              reader.ReadText().value_or("") == "dialog_id" &&
              reader.ReadUInt().value_or(0) == kDialog,
          "Send preserves dialog width");
    w.Ack("tg_send", 0, kMessage + 1);
    Check(w.Deliver() && tg.MessageAt(1) &&
              tg.MessageAt(1)->receipt == cache::tg::DeliveryReceipt::Delivered,
          "Only a matching send ACK confirms delivery");
    input.Open(App::RssReader);
    input.Type("s");
    auto& store = ctx.rss->Store();
    Check(store.FindArticle(1) && store.FindArticle(1)->IsSaved(), "RSS saved flag in live store");
    input.Option(4);
    input.Type("ftp://bad");
    input.Press(Key::Enter);
    Check(store.FeedCount() == 1, "Reject unsupported URL scheme");
    input.Press(Key::Back);
    input.Option(4);
    input.Type("https://example.invalid/custom.xml");
    input.Press(Key::Enter);
    Check(store.FeedCount() == 2 &&
              store.FeedAt(1)->url.view() == "https://example.invalid/custom.xml",
          "RSS editor accepts a custom URL");
}

void CheckSubscriptions(BridgeWire& w, CommsInput input, cache::Context& ctx) noexcept
{
    w.Authenticate();
    const auto tg = w.Take(FrameType::TelegramDigest);
    wire::CborReader cursor{tg.payload};
    Check(cursor.ReadMapHeader().value_or(0) == 3 &&
              cursor.ReadText().value_or("") == "since_message_id" &&
              cursor.ReadUInt().value_or(0) == kMessage,
          "Confirmed Telegram cursor");
    wire::TelegramDigestMessage echo{kDialog, kMessage + 1, 100, 1};
    (void)echo.sender.assign("self");
    (void)echo.preview.assign("test");
    const auto n = DigestCodec::EncodeTelegramDigest(echo, w.payload);
    w.Add(FrameType::TelegramDigest, {w.payload.data(), *n});
    w.Ack("tg_pull_digests", 1);
    Check(w.Deliver() && ctx.telegram->Controller().MessageCount() == 2,
          "Outgoing echo reconciled");
    (void)w.Take(FrameType::MailDigest);
    w.Ack("mail_pull_digests");
    Check(w.Deliver(), "Mail completed");
    const auto add = w.Take(FrameType::OutboxPush);
    wire::CborReader r{add.payload};
    Check(r.ReadMapHeader().value_or(0) == 2 && r.ReadText().value_or("") == "op" &&
              r.ReadText().value_or("") == "rss_add_feed" && r.ReadText().value_or("") == "url" &&
              r.ReadText().value_or("") == "https://example.invalid/custom.xml",
          "Add feed on wire");
    Check(w.pump.RequestRssRefresh(1).is_ok(), "Schedule second feed");
    w.Ack("rss_add_feed", 0, kFeed + 1);
    Check(w.Deliver(), "Remote feed ID accepted");
    for (unsigned i = 0; i < 2; ++i)
    {
        const auto refresh = w.Take(FrameType::RssItem);
        wire::CborReader filter{refresh.payload};
        Check(filter.ReadMapHeader().value_or(0) == 4 &&
                  filter.ReadText().value_or("") == "feed_id" &&
                  filter.ReadUInt().value_or(0) == kFeed + i &&
                  filter.ReadText().value_or("") == "refresh" && filter.ReadBool().value_or(false),
              "Multiple pending refreshes preserve remote IDs");
        wire::RssItemMessage item{kFeed + i, kMessage, 42, 2};
        (void)item.title.assign("Feed title");
        const auto len = DigestCodec::EncodeRssItem(item, w.payload);
        w.Add(FrameType::RssItem, {w.payload.data(), *len});
        w.Ack("rss_pull_items", 1);
        Check(w.Deliver(), "Overlapping RSS response");
    }
    const auto& store = ctx.rss->Store();
    Check(store.ArticleCount() == 2 && store.FindArticle(1) && store.FindArticle(1)->IsSaved(),
          "Hash deduplication scoped by feed preserves saved articles");
    input.Option(6);
    Check(store.FeedCount() == 1 && store.FindFeed(1), "Unsubscribe only selected feed");
    w.Tick();
    w.Tick();
    w.Authenticate();
    (void)w.Take(FrameType::TelegramDigest);
    w.Ack("tg_pull_digests");
    Check(w.Deliver(), "Telegram completed");
    (void)w.Take(FrameType::MailDigest);
    w.Ack("mail_pull_digests");
    Check(w.Deliver(), "Mail completed");
    const auto remove = w.Take(FrameType::OutboxPush);
    wire::CborReader rr{remove.payload};
    Check(rr.ReadMapHeader().value_or(0) == 2 && rr.ReadText().value_or("") == "op" &&
              rr.ReadText().value_or("") == "rss_remove_feed" &&
              rr.ReadText().value_or("") == "feed_id" && rr.ReadUInt().value_or(0) == kFeed + 1,
          "Remote unsubscribe");
    w.Ack("rss_remove_feed");
    Check(w.Deliver(), "Removal completed");
    (void)w.Take(FrameType::RssItem);
    w.Ack("rss_pull_items");
    Check(w.Deliver(), "RSS completed");
    w.Tick();
}

void AppendChunk(BridgeWire& w, std::uint64_t request, unsigned i, Text text, bool last) noexcept
{
    wire::AiChunkMessage msg{request, i, last};
    (void)msg.tokenText.assign(text);
    const auto n = DigestCodec::EncodeAiChunk(msg, w.payload);
    w.Add(FrameType::AiChunk, {w.payload.data(), *n});
}

void CheckAiActions(BridgeWire& w, CommsInput input, cache::Context& ctx) noexcept
{
    using Pim = gbx::apps::pocket_pim::PimStorageSync;
    constexpr Text previous = "# Existing\n@day=2\nFirst note\n---\n";
    Check(ctx.pimPort->WriteFile(Pim::kNotesPath, previous).is_ok(), "Seed PIM notes");
    ctx.bridgeStatus = w.pump.StatusSnapshot();
    input.Open(App::AiAssistant);
    input.Type("Help");
    input.Press(Key::Enter);
    auto& model = ctx.ai->Model();
    Check(model.TurnCount() == 1 && w.pump.StatusSnapshot().pendingOutbox == 1,
          "Single live prompt");
    const auto f = w.Take(FrameType::OutboxPush);
    wire::CborReader r{f.payload};
    Check(r.ReadMapHeader().value_or(0) == 5 && r.ReadText().value_or("") == "op" &&
              r.ReadText().value_or("") == "ai_complete" &&
              r.ReadText().value_or("") == "request_id" && r.ReadUInt().value_or(0) == 1,
          "Single layer AI request with prompt ID");
    AppendChunk(w, 1, 0, "Synthetic ", false);
    AppendChunk(w, 1, 0, "Synthetic ", false);
    Check(w.Deliver(true) && model.IsStreaming(), "Start AI stream, ignore duplicate index");
    input.Option(3);
    std::array<char, 512> notes{};
    auto n = ctx.pimPort->ReadFile(Pim::kNotesPath, notes);
    Check(n && *n == previous.size(), "Do not save an unfinished reply");
    AppendChunk(w, 1, 1, "reply", false);
    AppendChunk(w, 1, 2, "", true);
    Check(w.Deliver() && !model.IsStreaming() && model.GetTurnAt(1) &&
              model.GetTurnAt(1)->text.view() == "Synthetic reply" &&
              w.pump.StatusSnapshot().pendingOutbox == 0,
          "Empty final chunk completes AI without ACK");
    input.Option(3);
    n = ctx.pimPort->ReadFile(Pim::kNotesPath, notes);
    const Text output{notes.data(), n.value_or(0)};
    Check(output.starts_with(previous) && output.ends_with("Synthetic reply\n---\n"),
          "Save as Note preserves existing content");
    input.shell.ReturnHome();
    model.SetOnline(false);
    const auto prompt = ctx.ai->SubmitPrompt("Offline", w.now);
    Check(prompt && prompt->queuedOffline && model.QueuedPromptCount() == 1 &&
              w.pump.StatusSnapshot().pendingOutbox == 1,
          "One offline prompt");
    w.Authenticate();
    w.EmptyPulls();
    (void)w.Take(FrameType::OutboxPush);
    AppendChunk(w, prompt ? prompt->id : 0, 0, "Response", true);
    Check(w.Deliver() && !model.QueuedPromptCount() && !w.pump.StatusSnapshot().pendingOutbox,
          "Drain prompt exactly once");
    w.Authenticate();
    w.EmptyPulls();
    Check(w.pump.QueueAiPrompt(9, 1, "Test", w.now).is_ok(), "Queue AI for failure test");
    (void)w.Take(FrameType::OutboxPush);
    AppendChunk(w, 9, 1, "gap", true);
    Check(!w.Deliver() && !model.IsStreaming() && w.pump.StatusSnapshot().pendingOutbox == 1,
          "Gap cannot confirm AI request");
}

void CheckBridgeCaches(sys::TDeckStorageClock& sc) noexcept
{
    cache::Index index{};
    std::array<std::uint8_t, 9000> buf{};
    index.Load(sc, buf);
    Check(index.telegramCursor == kMessage + 1 && index.mailCursor == kMessage &&
              index.feeds.Find(0, kFeed) == 1 && index.articles.Find(kFeed, kMessage) == 1,
          "Durable sync index");
    const auto tg = sys::detail::ReadByteFile(sc, cache::tg::TelegramLiveBinding::kCachePath, buf);
    cache::tg::TelegramChatController ctrl{};
    Check(tg && ctrl.LoadCheckpoint(std::span{buf}.first(*tg)).is_ok() && ctrl.MessageCount() == 2,
          "Telegram cache round trip");
    const auto rss = sys::detail::ReadByteFile(sc, cache::rss::RssLiveBinding::kCachePath, buf);
    cache::rss::RssFeedStore store{};
    Check(rss && store.RestoreCheckpoint(std::span{buf}.first(*rss)).is_ok() &&
              store.FeedCount() == 1 && store.FindArticle(1) && store.FindArticle(1)->IsSaved(),
          "RSS saved subscription cache");
    const auto ai = sys::detail::ReadByteFile(sc, cache::ai::AiLiveBinding::kCachePath, buf);
    cache::ai::AiSessionModel model{};
    Check(ai && model.RestoreCheckpoint(std::span{buf}.first(*ai)).is_ok() &&
              model.TurnCount() == 4 && !model.IsStreaming(),
          "AI conversation cache");
}

void CheckBridgeFailures(BridgeWire& w, cache::Context& ctx, sys::TDeckLiveServices& svc) noexcept
{
    auto& model = ctx.ai->Model();
    w.Authenticate();
    w.EmptyPulls();
    (void)w.Take(FrameType::OutboxPush);
    AppendChunk(w, 7, 0, "Mismatch", true);
    Check(!w.Deliver() && !model.IsStreaming() && svc.Outbox().Count() == 1,
          "Mismatched AI request ID retains pending prompt");
    w.Authenticate();
    w.EmptyPulls();
    (void)w.Take(FrameType::OutboxPush);
    AppendChunk(w, 9, 0, "first", false);
    Check(w.Deliver() && model.IsStreaming(), "Ordered AI chunk begins stream");
    // Full text slots now continue in another turn. Force a real capacity failure.
    const auto budgetBeforeFailure = model.GetTokenBudget();
    Check(model.SetTokenBudget(model.UsedTokens()).is_ok(), "Exhaust response quota");
    std::array<char, 192> oversized{};
    oversized.fill('X');
    AppendChunk(w, 9, 1, {oversized.data(), oversized.size()}, true);
    const bool rejected = !w.Deliver();
    const auto* last = model.TurnCount() ? model.GetTurnAt(model.TurnCount() - 1) : nullptr;
    Check(rejected && !model.IsStreaming() && last &&
              last->state == cache::ai::AiTurnState::Canceled,
          "Capacity failure cancels incomplete assistant turn");
    Check(model.SetTokenBudget(budgetBeforeFailure).is_ok(), "Restore response quota");

    w.Authenticate();
    w.EmptyPulls();
    (void)w.Take(FrameType::OutboxPush);
    constexpr Text error = R"({"ok":false,"error":"ai_error"})";
    w.Add(FrameType::OutboxAck, AsBridgeBytes(error));
    Check(w.Deliver(true) && svc.Outbox().Count() == 1 &&
              ctx.commsStatus.view() == "AI service rejected",
          "Fragmented JSON rejection retains the prompt and surfaces the reason");
    svc.Outbox().Clear();
    w.Authenticate();
    w.EmptyPulls();
    Check(ctx.mail->SetDraft("test@example.invalid", "Test", "Body").is_ok() &&
              ctx.mail->SendDraftToOutbox(w.now).has_value(),
          "Mail queued");
    const auto req = w.Take(FrameType::OutboxPush);
    wire::CborReader r{req.payload};
    Check(r.ReadMapHeader().value_or(0) == 6 && r.ReadText().value_or("") == "op" &&
              r.ReadText().value_or("") == "mail_send" &&
              r.ReadText().value_or("") == "account_id" && r.ReadUInt().value_or(0) == 1,
          "Mail uses server default account");
    const auto mailKey = w.client;
    w.Add(FrameType::OutboxAck, req.payload.first(8));
    Check(!w.Deliver() && svc.Outbox().Count() == 1 && ctx.mail->Model().OutboxCount() == 1,
          "Eight-byte echo ACK cannot confirm a draft");
    w.Authenticate();
    w.EmptyPulls();
    (void)w.Take(FrameType::OutboxPush);
    Check(!mailKey.empty() && mailKey.view() == w.client.view(),
          "Retry preserves the idempotency key");
    (void)w.client.assign("unrelated");
    w.Ack("mail_send");
    Check(!w.Deliver() && svc.Outbox().Count() == 1,
          "Wrong client receipt cannot confirm delivery");
    w.Authenticate();
    w.EmptyPulls();
    (void)w.Take(FrameType::OutboxPush);
    Check(w.client.view() == mailKey.view(), "Retry after receipt mismatch uses the original key");
    w.Ack("mail_send");
    Check(w.Deliver() && !svc.Outbox().Count() && !ctx.mail->Model().OutboxCount(),
          "Matching retry ACK reconciles Mail Sent");
    w.Authenticate();
    w.EmptyPulls();
    Check(w.pump.QueueAiPrompt(10, 1, "Timeout", w.now).is_ok(), "Queue timeout probe");
    (void)w.Take(FrameType::OutboxPush);
    AppendChunk(w, 10, 0, "Started", false);
    Check(w.Deliver() && model.IsStreaming(), "Streaming until lease expires");
    w.now += w.pump.SyncFsm().Config().burstLeaseMs;
    w.Tick();
    Check(!w.pump.IsBridgeConnected() && !model.IsStreaming() && svc.Outbox().Count() == 1 &&
              w.pump.SyncFsm().State() == cache::svc::BurstSyncState::Cooldown,
          "Lease aborts and retains prompt");
    w.Tick();
    Check(w.pump.Tcp().State() == net::TcpState::Closed, "Respect cooldown");
}
