// Gearbox6 OS — synthetic failure and restart probes on the production pump.
#pragma once
void VerifyLeaseRecovery() noexcept
{
    net::BareMetalDhcpClient dhcp{kMeMac, 100};
    std::array<std::uint8_t, 300> packet{}, request{};
    packet[0] = 2;
    fnd::write_big_endian_u32(packet.data() + 4, 100);
    std::memcpy(packet.data() + 16, kLanIp.octets().data(), 4);
    const std::uint8_t options[]{99, 130, 83, 99, 53, 1, 2, 51, 4, 0, 0, 0, 10, 255};
    std::memcpy(packet.data() + 236, options, sizeof(options));
    Check(dhcp.BuildDiscover(request) && dhcp.HandleServerPacket(packet, 5).is_ok() &&
              dhcp.BuildRequest(request) && dhcp.BuildRequest(request),
          "Lost REQUEST or ACK permits retransmission");
    packet[242] = 5;
    Check(dhcp.HandleServerPacket(packet, 10).is_ok() && dhcp.BuildRequest(request) &&
              dhcp.State() == net::DhcpState::Renewing && request[12] == 192,
          "Renew with bound address");
    Check(!dhcp.HandleServerPacket(packet, 11).is_ok(), "Reject stale ACK");
    fnd::write_big_endian_u32(packet.data() + 4, dhcp.TransactionId());
    Check(dhcp.HandleServerPacket(packet, 12).is_ok() && dhcp.Lease().acquiredAtMs == 12,
          "Refresh lease epoch");
    Check(!!dhcp.BuildRequest(request), "Renew again");
    fnd::write_big_endian_u32(packet.data() + 4, dhcp.TransactionId());
    packet[242] = 6;
    Check(dhcp.HandleServerPacket(packet, 16).is_ok() && dhcp.State() == net::DhcpState::Init &&
              dhcp.Lease().offeredIp.is_unspecified(),
          "NAK invalidates lease");
    namespace nm = gbx::environment::network_manager;
    nm::WifiBurstFsm fsm{};
    nm::WifiProfileVault vault{};
    net::BareMetalNetif netif{};
    nm::WifiNetworkController ctrl{fsm, vault, netif, {100, 200, 1}};
    ctrl.ArmPeriodicBurst(0);
    Check(ctrl.TickScheduler(100).is_ok() && ctrl.ActiveBurstLeaseId(), "Periodic lease");
    Check(ctrl.TickScheduler(300).is_ok() && !ctrl.ActiveBurstLeaseId() &&
              ctrl.TickScheduler(400).is_ok() && ctrl.ActiveBurstLeaseId(),
          "Reaped lease rearms periodic scheduler");
}

class TestOutboxDisk final : public cache::svc::ISyncFileStore
{
public:
    bool writable{};
    [[nodiscard]] fnd::Status WriteFileAtomic(Text, WireBytes) noexcept override
    {
        return writable ? fnd::Status::ok() : fnd::Status{fnd::StatusCode::DeviceOffline};
    }
    [[nodiscard]] fnd::Expected<std::size_t> ReadFile(Text, cache::Buffer) noexcept override
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::NotFound});
    }
};
void VerifyFailedWrites(sys::TDeckLiveServices& svc) noexcept
{
    TestOutboxDisk disk{};
    std::array<std::uint8_t, 7000> scratch{};
    sys::TDeckBridgeSyncPump pump{svc};
    pump.BindOutbox(disk, scratch);
    Check(!pump.QueueMailDraft(77, "a@b", "sub", "body", 0).is_ok() && svc.Outbox().IsEmpty(),
          "A rejected atomic write cannot leave a sendable item");
    disk.writable = true;
    auto& store = svc.Outbox();
    if (!pump.QueueMailDraft(77, "a@b", "sub", "body", 0).is_ok() ||
        !pump.QueueTelegramReply(15, 42, "reply", 0, kMessage).is_ok())
    {
        Check(false, "Queue mail and a threaded Telegram reply");
        return;
    }
    const auto id = store.At(0)->id;
    const auto reply = store.At(1)->id;
    Check(store.RecordFailure(id, 5).value_or(false), "Mail scheduled for retry");
    disk.writable = false;
    Check(!pump.CancelMail(77) && store.Count() == 2 && store.At(0)->id == id &&
              store.At(0)->retryCount == 1 && store.At(0)->nextRetryAtMs == 1005 &&
              store.At(1)->id == reply,
          "Failed cancellation preserves IDs, order and retry state");
    disk.writable = true;
    Check(pump.CancelMail(77) && !pump.CancelMail(77) && store.Count() == 1 &&
              store.At(0)->id == reply,
          "Cancel only the selected mail");
    if (const auto* item = store.FindById(reply))
    {
        wire::CborReader reader{item->PayloadSpan()};
        Check(reader.ReadMapHeader().value_or(0) == 5, "Reply includes target");
        for (unsigned i = 0; i < 6; ++i)
            Check(reader.SkipValue().is_ok(), "Skip Telegram send fields");
        Check(reader.ReadText().value_or("") == "client_msg_id" &&
                  reader.ReadText().value_or("").starts_with("42.") &&
                  reader.ReadText().value_or("") == "reply_to" &&
                  reader.ReadUInt().value_or(0) == kMessage && reader.IsAtEnd(),
              "Stable client ID and full-width reply target share one payload");
    }
    store.Clear();
}
void VerifyFragmentedBatch(BridgeWire& w) noexcept
{
    w.Authenticate();
    (void)w.Take(FrameType::TelegramDigest);
    wire::TelegramDigestMessage msg{kDialog, kMessage, 123, 0};
    (void)msg.sender.assign("Same");
    (void)msg.preview.assign("Replay");
    auto n = DigestCodec::EncodeTelegramDigest(msg, w.payload);
    w.Add(FrameType::TelegramDigest, std::span{w.payload}.first(n.value_or(0)));
    wire::CborWriter ack{w.payload};
    (void)ack.WriteMapHeader(4);
    (void)ack.WriteText("ok");
    (void)ack.WriteBool(true);
    (void)ack.WriteText("op");
    (void)ack.WriteText("tg_pull_digests");
    (void)ack.WriteText("count");
    (void)ack.WriteUInt(1);
    (void)ack.WriteText("next_cursor");
    (void)ack.WriteUInt(1);
    w.Add(FrameType::OutboxAck, ack.WrittenSpan());
    auto data = w.Seal(std::span{w.batch}.first(w.used));
    for (auto& byte : data)
        Check(w.pump.ProcessInboundTcpPayload({&byte, 1}, w.now).is_ok(), "Single byte TCP read");
    w.used = 0;
    (void)w.Take(FrameType::MailDigest);
    w.Authenticate();
    const auto next = w.Take(FrameType::TelegramDigest);
    wire::CborReader fields{next.payload};
    Check(fields.ReadMapHeader().value_or(0) == 3 && fields.SkipValue().is_ok() &&
              fields.SkipValue().is_ok() && fields.SkipValue().is_ok() &&
              fields.SkipValue().is_ok() && fields.ReadText().value_or("") == "after" &&
              fields.ReadUInt().value_or(0) == 1,
          "Terminal ACK commits stream position");
}
void VerifyReset(BridgeWire& w) noexcept
{
    w.Start();
    Check(sys::BridgePumpTestPeer::SplitHello(w.pump),
          "ServerHello split into one-byte TLS fragments");
    w.Authenticate();
    (void)w.Take(FrameType::TelegramDigest);
    w.Ack("tg_pull_digests");
    const auto data = w.Seal(std::span{w.batch}.first(w.used));
    w.Tcp(data.first(3));
    auto& tcp = w.pump.Tcp();
    const net::TcpSegment rst{8443, w.port, tcp.RecvNext(), tcp.SendNext(), net::TcpFlags::kRst};
    auto n = net::BareMetalTcpConnection::EncodeSegment(kSrvIp, kLanIp, rst, w.segment);
    Check(n && tcp.HandleSegment(kSrvIp, kLanIp, std::span{w.segment}.first(*n), w.now, w.payload),
          "Accept matching RST");
    w.pump.DrainTcp(w.now, 1700000000, true);
    Check(!w.pump.IsBridgeConnected() && tcp.State() == net::TcpState::Closed,
          "RST aborts partial record");
    w.Authenticate();
    w.EmptyPulls();
    Check(w.pump.IsBridgeConnected(), "New session ignores discarded partial record");
}
void VerifyCooldownReconnect(BridgeWire& w) noexcept
{
    const auto cooldown = w.pump.SyncFsm().Config().cooldownMs;
    for (const bool tickDuringCooldown : {false, true})
    {
        w.Authenticate();
        w.EmptyPulls();
        w.Tick();
        Check(w.pump.SyncFsm().State() == cache::svc::BurstSyncState::Cooldown,
              "Empty outbox completes the burst");
        const auto resume = w.now + cooldown;
        if (tickDuringCooldown)
        {
            w.now = resume - 2;
            w.Tick();
            Check(!w.pump.IsBridgeConnected() && w.pump.Tcp().State() == net::TcpState::Closed,
                  "No reconnect before the cooldown deadline");
        }
        else
        {
            w.now = resume;
            constexpr std::array<std::uint8_t, 2> lateHeader{23, 3};
            w.Tcp(lateHeader);
            Check(w.pump.SyncFsm().State() == cache::svc::BurstSyncState::Cooldown,
                  "Late data on the old socket cannot advance the burst");
        }
        w.Tick();
        Check(w.pump.IsWifiConnected() && !w.pump.IsBridgeConnected() && w.length == 20 &&
                  fnd::read_big_endian_u16(w.sent.data()) != w.port,
              tickDuringCooldown ? "Closing a burst must not extend its cooldown"
                                 : "Wake after cooldown opens a new socket without a link reset");
        w.AcceptSyn();
        w.Hello();
        Check(w.Deliver(true) && w.pump.SyncFsm().State() == cache::svc::BurstSyncState::Syncing,
              "Reconnected session authenticates and resumes sync");
    }
}
void VerifyBridgeRecovery(BridgeWire& w, sys::TDeckLiveServices& svc, cache::Context& ctx) noexcept
{
    auto& store = svc.Outbox();
    sys::BridgePumpTestPeer::RebootOutbox(w.pump);
    Check(store.Count() == 1 && !store.PeekReady(999) && store.PeekReady(1000) &&
              store.At(0)->retryCount == 1,
          "Reload SD entry, rebasing retry onto new uptime");
    store.Clear();
    w.Authenticate();
    const auto pull = w.Take(FrameType::TelegramDigest);
    Check(!pull.payload.empty(), "Start recovery pull");
    const auto sent = w.sent;
    w.now += 1001;
    w.Tick();
    Check(w.length > 20 && std::equal(w.sent.begin(), w.sent.begin() + w.length, sent.begin()),
          "Unacknowledged TLS retransmission keeps exact bytes");
    Check(w.pump.QueueAiPrompt(23, 1, "retry", w.now).is_ok() &&
              w.pump.QueueAiPrompt(23, 1, "retry", w.now).is_ok() && store.Count() == 1,
          "Deduplicate queued request");
    w.Ack("tg_pull_digests", 1);
    Check(!w.Deliver(), "Bad count aborts pull");
    w.Authenticate();
    (void)w.Take(FrameType::OutboxPush);
    AppendChunk(w, 23, 0, "part", false);
    AppendChunk(w, 23, 0, "different", false);
    Check(!w.Deliver() && !ctx.ai->Model().IsStreaming(), "Conflicting duplicate cancels stream");
    w.Authenticate();
    w.EmptyPulls();
    (void)w.Take(FrameType::OutboxPush);
    w.pump.UpdateWifiLink(false, 0, {}, {});
    Check(store.Count() == 1 && store.At(0)->retryCount == 2 && !store.PeekReady(w.now),
          "Link loss charges one retry");
    w.Authenticate();
    w.EmptyPulls();
    (void)w.Take(FrameType::OutboxPush);
    AppendChunk(w, 23, 0, "done", true);
    Check(w.Deliver() && store.IsEmpty(), "Retry completes");
    sys::BridgePumpTestPeer::RebootOutbox(w.pump);
    Check(store.IsEmpty(), "ACK durable on SD");
    VerifyFailedWrites(svc);
    VerifyReset(w);
    VerifyCooldownReconnect(w);
    VerifyFragmentedBatch(w);
    w.Authenticate();
    w.pump.UpdateWifiLink(true, -50, {192, 168, 1, 47}, kLanGw);
    Check(!w.pump.IsBridgeConnected() && w.pump.Tcp().State() == net::TcpState::Closed,
          "IP change invalidates session");
}
