// Layer: Verification — interruption boundaries on synthetic storage.
#pragma once

void CheckFramePrefixes(cache::Context& ctx) noexcept
{
    wire::RssItemMessage item{991, 10, 12, 3};
    (void)item.title.assign("News");
    (void)item.url.assign("https://example.invalid/story");
    std::array<std::uint8_t, 700> bytes{}, frame{};
    auto n = DigestCodec::EncodeRssItem(item, bytes);
    Check(n.has_value(), "Encode RSS for prefix tests");
    if (!n)
        return;
    const auto size = FrameCodec::Encode(FrameType::RssItem, 5, std::span{bytes}.first(*n), frame);
    Check(size.has_value(), "Encode bridge frame for prefix tests");
    for (std::size_t i = 0; i < size.value_or(0); ++i)
        Check(!FrameCodec::Decode(std::span{frame}.first(i)), "Reject incomplete bridge frame");
    for (std::size_t i = 0; i < *n; ++i)
        Check(!DigestCodec::DecodeRssItem(std::span{bytes}.first(i)), "Reject incomplete RSS item");
    fnd::write_little_endian_u32(frame.data() + 12, UINT32_MAX);
    Check(!FrameCodec::Decode(frame), "Reject oversized frame");
    fnd::write_little_endian_u16(bytes.data() + 26, UINT16_MAX);
    Check(!DigestCodec::DecodeRssItem(std::span{bytes}.first(*n)), "Reject oversized RSS title");
    const auto feeds = ctx.rss->Store().FeedCount();
    const auto articles = ctx.rss->Store().ArticleCount();
    cache::Index index{};
    cache::Request request{"rss_pull_items", FrameType::RssItem};
    (void)item.title.assign("   ");
    n = DigestCodec::EncodeRssItem(item, bytes);
    Check(n && !cache::Digests{&ctx, index}.Rss(request, std::span{bytes}.first(*n)).is_ok() &&
              feeds == ctx.rss->Store().FeedCount() &&
              articles == ctx.rss->Store().ArticleCount() && !index.feeds.Find(0, 991),
          "Rejected RSS data cannot create a subscription");
}

void CheckMeshReplay(sys::TDeckStorageClock& sc, cache::Context& ctx) noexcept
{
    using namespace gbx::api::mesh_radio;
    constexpr auto proto = MeshProtocolKind::MeshCore;
    std::array<std::uint8_t, 11264> scratch{};
    std::array<std::uint8_t, 256> wireBytes{};
    const auto size =
        MeshCoreCodec::EncodeDirectWire(42, 77, 10, "offline", true, false, wireBytes);
    sys::detail::MeshQueue queue{sc, scratch, proto};
    Check(size && queue.Load().is_ok() && queue.Push(std::span{wireBytes}.first(*size)).is_ok(),
          "Save offline mesh envelope");
    unsigned attempts = 0;
    auto send = [&](auto, WireBytes data) noexcept
    {
        ++attempts;
        Check(size && data.size() == *size &&
                  std::equal(data.begin(), data.end(), wireBytes.begin()),
              "Mesh replay preserves stored envelope");
        return fnd::Status::ok();
    };
    sys::detail::MeshReplay first{};
    first.Replay(send, 1, sc, scratch, ctx, proto);
    Check(queue.Load().is_ok() && !queue.Front().empty(), "Submission alone cannot retire mesh");
    sys::detail::MeshReplay reboot{};
    reboot.Replay(send, 2, sc, scratch, ctx, proto);
    Check(first.m_packet && first.m_packet == reboot.m_packet,
          "Reboot reuses mesh packet identity");
    reboot.m_target = 77;
    reboot.m_needsAck = true;
    DeliveryReceipt receipt{};
    receipt.packet_id = PacketId{first.m_packet};
    receipt.protocol = proto;
    receipt.stage = DeliveryStage::AcknowledgedByRecipient;
    receipt.reporting_node = NodeIdentity::from_node_number32(78);
    Check(reboot.Observe(receipt) && !reboot.m_popPending, "Ignore wrong recipient");
    receipt.reporting_node = NodeIdentity::from_node_number32(77);
    Check(reboot.Observe(receipt) && reboot.m_popPending, "Receipt commits mesh delivery");
    reboot.Replay(send, 3, sc, scratch, ctx, proto);
    reboot.Replay(send, 6000, sc, scratch, ctx, proto);
    Check(attempts == 2 && queue.Load().is_ok() && queue.Front().empty(),
          "Confirmed mesh stays retired");
}

void CheckCommsSwitches(ui_apps::DesktopShell& shell, cache::Context& ctx) noexcept
{
    auto& ctrl = ctx.telegram->Controller();
    auto& mesh = ctx.mesh->Controller();
    shell.ReturnHome();
    const auto before = mesh.TotalUnreadCount();
    using namespace gbx::api::mesh_radio;
    std::array<std::uint8_t, 256> data{};
    const std::array<std::uint8_t, 2> hi{'h', 'i'};
    const auto n = MeshtasticCodec::EncodePortWire(
        77, 42, 99, 3, false, MeshtasticCodec::kPortTextMessage, hi, true, data);
    Check(n && mesh.SelectThread(3).is_ok() &&
              mesh.IngestWireMessage(MeshProtocolKind::Meshtastic, std::span{data}.first(*n),
                                     20000) &&
              mesh.TotalUnreadCount() == before + 1,
          "Selected thread counts arrivals while hidden");
    shell.Tick(20000);
    const auto badge = shell.Launcher().TotalUnreadCount();
    shell.OpenApp(App::MeshCommunicator, 20001);
    Check(shell.Launcher().TotalUnreadCount() < badge,
          "Opening the visible thread clears Home badge");
    for (unsigned round = 0; round < 8; ++round)
        for (const auto app : {App::MailClient, App::TelegramCommunicator, App::MeshCommunicator,
                               App::RssReader, App::AiAssistant})
        {
            shell.OpenApp(app, 20100 + round);
            shell.Tick(20100 + round);
            shell.Render(sys::detail::ResolveSystemPsramWorkspace()->FramebufferPixels());
            Check(shell.CurrentApp() == app, "Rapid app transition");
        }
    shell.OpenApp(App::TelegramCommunicator, 21000);
    Check(ctrl.SelectDialog(kDialog).is_ok(), "Select live Telegram thread");
    shell.LockScreen(21001);
    Check(!ctrl.ActiveDialogId() && ctrl.IngestIncoming(kDialog, "Peer", "Locked") &&
              ctrl.FindDialog(kDialog)->unreadCount == 1,
          "Lock releases the active Telegram dialog");
    Check(shell.SubmitLockPin("2468", 21002) == ui_apps::PinAttemptOutcome::Unlocked,
          "Return to Standby");
    shell.ReturnHome();
}

void VerifyOutboxRecovery(BridgeWire& w, sys::TDeckLiveServices& svc, cache::Context& ctx,
                          sys::TDeckStorageClock& sc, ui_apps::DesktopShell& shell) noexcept
{
    CheckFramePrefixes(ctx);
    CheckMeshReplay(sc, ctx);
    CheckCommsSwitches(shell, ctx);
    auto& store = svc.Outbox();
    auto& mail = ctx.mail->Model();
    auto& tg = ctx.telegram->Controller();
    Check(store.IsEmpty() && w.pump.QueueMailDraft(40, "a@b", "Recovered", "Mail", 10).is_ok() &&
              w.pump.QueueTelegramReply(kDialog, 41, "Recovered", 10).is_ok() &&
              w.pump.RequestRssRefresh(0).is_ok(),
          "Commit sends before app checkpoint");
    sys::BridgePumpTestPeer::RebootOutbox(w.pump);
    Check(mail.HasQueued(40) && tg.FindMessage(41) && tg.FindMessage(41)->queuedOutbox &&
              store.Count() == 2 && w.pump.PendingRssFeedRequests() == 1,
          "Recover application rows and refresh work");
    if (store.Count() != 2)
        return;
    const auto sentBefore = mail.GetFolderCounts().sent;
    const auto id = store.At(0)->id;
    for (unsigned i = 0; i < 8; ++i)
        Check(store.RecordFailure(id, i, true).value_or(false),
              "Link interruptions never drop mail");
    Check(store.Confirm(id, 700) && sys::BridgePumpTestPeer::Checkpoint(w.pump),
          "Journal a receipt before cache commit");
    sys::BridgePumpTestPeer::RebootOutbox(w.pump);
    Check(!mail.HasQueued(40) && mail.GetFolderCounts().sent == sentBefore + 1 &&
              store.Count() == 1,
          "Restore receipt locally without transmission");
    if (store.Count() != 1)
        return;
    Check(store.Confirm(store.At(0)->id, 701) && sys::BridgePumpTestPeer::Checkpoint(w.pump),
          "Save Telegram confirmation");
    sys::BridgePumpTestPeer::RebootOutbox(w.pump);
    sys::BridgePumpTestPeer::RebootOutbox(w.pump);
    Check(store.IsEmpty() && mail.GetFolderCounts().sent == sentBefore + 1 && tg.FindMessage(41) &&
              tg.FindMessage(41)->receipt == cache::tg::DeliveryReceipt::Delivered,
          "No replay after second restart");
}
