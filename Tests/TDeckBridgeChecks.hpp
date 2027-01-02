// Layer: Verification — runs within the real host assembly with a synthetic SD and TCP peer.
#pragma once
ui_apps::LiveSettingsSnapshot SyntheticWifi() noexcept;
namespace wire = gbx::api::companion;
using FrameType = wire::BridgeMessageType;
using FrameCodec = wire::BridgeFrameCodec;
using WireBytes = std::span<const std::uint8_t>;
using Text = std::string_view;
using DigestCodec = wire::BridgeMessageCodec;
constexpr std::uint64_t kDialog = 0x10000000AULL, kMessage = 0x10000000BULL, kFeed = 0x10000000CULL;
constexpr Text kBanner = "GBX-BRIDGE-V1";

WireBytes AsBridgeBytes(Text text) noexcept
{
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

struct BridgeWire
{
    sys::TDeckBridgeSyncPump& pump;
    net::TlsRecordSession server{};
    std::array<std::uint8_t, 17000> plain{}, record{}, batch{};
    std::array<std::uint8_t, 1536> sent{}, segment{};
    std::array<std::uint8_t, 768> payload{};
    std::size_t length{}, used{};
    std::uint16_t port{};
    fnd::StaticString<48> client{};
    std::uint32_t seq{};
    std::uint64_t now{50000};

    static fnd::Status Capture(void* raw, WireBytes bytes) noexcept
    {
        auto& self = *static_cast<BridgeWire*>(raw);
        if (bytes.size() > self.sent.size())
            return fnd::StatusCode::BufferTooSmall;
        self.length = bytes.size();
        std::copy(bytes.begin(), bytes.end(), self.sent.begin());
        return fnd::Status::ok();
    }
    void Tick() noexcept { pump.Tick(++now, 1700000000, true); }
    wire::BridgeFrame Take(FrameType type, bool tick = true) noexcept
    {
        if (tick)
            Tick();
        const auto tcp =
            net::BareMetalTcpConnection::DecodeSegment(kLanIp, kSrvIp, {sent.data(), length});
        length = 0;
        net::TlsContentType ct{};
        if (tcp)
        {
            const auto n = server.OpenRecord(tcp->payload, ct, plain);
            const auto frame = FrameCodec::Decode(std::span{plain}.first(n.value_or(0)));
            if (frame && frame->msgType == type && frame->seqId > seq &&
                ct == net::TlsContentType::ApplicationData)
            {
                seq = frame->seqId;
                if (type == FrameType::OutboxPush)
                {
                    wire::CborReader fields{frame->payload};
                    const auto count = fields.ReadMapHeader().value_or(0);
                    for (std::size_t i = 0; i < count; ++i)
                    {
                        if (fields.ReadText().value_or("") == "client_msg_id")
                            (void)client.assign(fields.ReadText().value_or(""));
                        else
                            (void)fields.SkipValue();
                    }
                }
                return *frame;
            }
        }
        Check(false, "Expected encrypted request with increasing sequence");
        return {};
    }
    void Tcp(WireBytes bytes, bool syn = false, bool duplicate = false) noexcept
    {
        auto& tcp = pump.Tcp();
        net::TcpSegment incoming{8443, port, syn ? 222U : tcp.RecvNext(), tcp.SendNext(),
                                 net::TcpFlags::kAck};
        if (syn)
        {
            incoming.flags |= net::TcpFlags::kSyn;
        }
        incoming.payload = bytes;
        const auto n =
            net::BareMetalTcpConnection::EncodeSegment(kSrvIp, kLanIp, incoming, segment);
        std::array<std::uint8_t, 64> reply{};
        for (unsigned i = 0; i < (duplicate ? 2U : 1U); ++i)
        {
            const auto ack = tcp.HandleSegment(kSrvIp, kLanIp,
                                               std::span{segment}.first(n.value_or(0)), now, reply);
            Check(ack && (i == 0 || *ack == 20), "Duplicate data gets a cumulative ACK");
            pump.DrainTcp(now, 1700000000, true);
            Check(!tcp.RxBufferedBytes(), "TCP receive ring drained");
        }
    }
    void Start() noexcept
    {
        now += 31000;
        seq = 0;
        used = 0;
        pump.UpdateWifiLink(false, 0, {}, {});
        pump.AttachLinkTxCallback(Capture, this);
        pump.UpdateWifiLink(true, -41, kLanIp, kLanGw);
        Check(pump.ConfigureEndpoint(pump.kDefaultHostPort, SyntheticWifi().bridgeToken.view())
                  .is_ok(),
              "Configure synthetic pairing");
        Tick();
        AcceptSyn();
    }
    void AcceptSyn() noexcept
    {
        Check(length == 20 && pump.Tcp().State() == net::TcpState::SynSent,
              "Active SYN starts a new connection");
        port = fnd::read_big_endian_u16(sent.data());
        Tcp({}, true);
        server.Wipe();
        Check(sys::BridgePumpTestPeer::Start(pump, server, now) && !pump.IsBridgeConnected(),
              "TLS alone is not authenticated");
        auto hello = Take(FrameType::Hello, false);
        wire::CborReader r{hello.payload};
        const auto fields = r.ReadMapHeader();
        const auto key = r.ReadText();
        const auto value = r.ReadText();
        Check(fields && *fields == 1 && key && *key == "token" && value &&
                  *value == SyntheticWifi().bridgeToken.view() && r.IsAtEnd(),
              "Runtime credential in HELLO");
    }
    void Add(FrameType type, WireBytes data) noexcept
    {
        const auto n = FrameCodec::Encode(type, seq, data, std::span{batch}.subspan(used));
        Check(n.has_value(), "Encode inbound frame");
        used += n.value_or(0);
    }
    void Ack(Text op, unsigned count = 0, std::uint64_t remote = 0) noexcept
    {
        wire::CborWriter w{payload};
        const bool receipt = op == "tg_send" || op == "mail_send";
        if (receipt && !remote)
            remote = 1;
        (void)w.WriteMapHeader(remote ? 4 : 3);
        (void)w.WriteText("ok");
        (void)w.WriteBool(true);
        (void)w.WriteText("op");
        (void)w.WriteText(op);
        (void)w.WriteText("count");
        (void)w.WriteUInt(count);
        if (remote)
        {
            (void)w.WriteText(receipt ? "receipt" : "feed");
            (void)w.WriteMapHeader(receipt ? 3 : 1);
            if (receipt)
            {
                (void)w.WriteText("ok");
                (void)w.WriteBool(true);
                (void)w.WriteText("client_msg_id");
                (void)w.WriteText(client.view());
            }
            (void)w.WriteText(op == "mail_send" ? "message_uid"
                              : receipt         ? "message_id"
                                                : "feed_id");
            (void)w.WriteUInt(remote);
        }
        Add(FrameType::OutboxAck, w.WrittenSpan());
    }
    WireBytes Seal(WireBytes bytes,
                   net::TlsContentType type = net::TlsContentType::ApplicationData) noexcept
    {
        const auto n = server.SealRecord(type, bytes, record);
        Check(n.has_value(), "Seal synthetic reply");
        return {record.data(), n.value_or(0)};
    }
    bool Deliver(bool fragmented = false) noexcept
    {
        auto data = std::span{batch}.first(used);
        used = 0;
        if (!fragmented)
        {
            Tcp({});
            return pump.ProcessInboundTcpPayload(Seal(data), now).is_ok();
        }
        auto first = Seal(data.first(7));
        Tcp(first.first(2), false, true);
        Tcp(first.subspan(2));
        auto next = Seal(data.subspan(7));
        Tcp(next.first(5));
        Tcp(next.subspan(5, 1));
        Tcp(next.subspan(6));
        return pump.IsBridgeConnected();
    }
    void Hello(Text banner = kBanner) noexcept { Add(FrameType::HelloAck, AsBridgeBytes(banner)); }
    void Authenticate() noexcept
    {
        Start();
        Hello();
        Check(Deliver(true) && pump.IsBridgeConnected(), "Fragmented authenticated HELLO_ACK");
    }
    void EmptyPulls() noexcept
    {
        (void)Take(FrameType::TelegramDigest);
        Ack("tg_pull_digests");
        Check(Deliver(), "Empty Telegram ACK");
        (void)Take(FrameType::MailDigest);
        Ack("mail_pull_digests");
        Check(Deliver(), "Empty Mail ACK");
        (void)Take(FrameType::RssItem);
        Ack("rss_pull_items");
        Check(Deliver(), "Empty RSS ACK");
        Tick();
    }
};

void CheckBridgeAuth(BridgeWire& w) noexcept
{
    w.Start();
    w.Hello("GBX-BRIDGE-V2");
    Check(!w.Deliver() && !w.pump.IsBridgeConnected(), "Reject invalid banner");
    w.Start();
    ++w.seq;
    w.Hello();
    Check(!w.Deliver() && !w.pump.IsBridgeConnected(), "Reject mismatched HELLO sequence");
    w.Start();
    w.Ack("hello");
    Check(!w.Deliver() && !w.pump.IsBridgeConnected(), "Reject non-banner auth response");
    w.Start();
    w.Hello();
    w.batch[w.used - 1] ^= 1;
    Check(!w.Deliver(), "Reject damaged GRBX CRC");
    w.Start();
    w.Hello();
    fnd::write_little_endian_u32(w.batch.data() + 12, UINT32_MAX);
    Check(!w.Deliver(), "Reject oversized GRBX length");
    w.Start();
    constexpr std::array<std::uint8_t, 6> oversized{23, 3, 3, 255, 255, 0};
    Check(!w.pump.ProcessInboundTcpPayload(oversized, w.now).is_ok(),
          "Reject oversized TLS record");
    w.Start();
    const auto full = w.Seal(std::span{w.plain}.first(16384), net::TlsContentType::Handshake);
    for (auto remaining = full; !remaining.empty();)
    {
        const auto n = std::min<std::size_t>(remaining.size(), 1100);
        w.Tcp(remaining.first(n));
        remaining = remaining.subspan(n);
    }
    Check(!w.pump.IsBridgeConnected(), "Post-handshake record cannot authenticate");
    w.Hello();
    Check(w.Deliver(true), "Full TLS record fits scratch and ring wraps");
    // Initial setup queued a Telegram status query before the first digest pull.
    const auto status = w.Take(FrameType::OutboxPush).payload;
    const auto query = AsBridgeBytes(R"({"op":"tg_auth_status"})");
    Check(std::ranges::equal(status, query), "Initial account status query");
    constexpr Text reply = R"({"op":"tg_auth_status","ok":true,"state":"unauthenticated"})";
    w.Add(FrameType::OutboxAck, AsBridgeBytes(reply));
    Check(w.Deliver(), "Account status ACK before digest pulls");
    Check(!w.Take(FrameType::TelegramDigest).payload.empty(), "First active pull");
    w.Ack("mail_pull_digests");
    Check(!w.Deliver(), "Wrong pull op rejected");
    w.Authenticate();
    (void)w.Take(FrameType::TelegramDigest);
    w.Ack("tg_pull_digests", 1);
    Check(!w.Deliver(), "Wrong terminal count rejected");
}

void CheckBridgePulls(BridgeWire& w, ui_apps::DesktopShellLiveContext& live) noexcept
{
    w.Authenticate();
    (void)w.Take(FrameType::TelegramDigest);
    wire::TelegramDigestMessage tg{kDialog, kMessage, 123, 0};
    (void)tg.sender.assign("Synth sender");
    (void)tg.preview.assign("Wire text");
    auto n = DigestCodec::EncodeTelegramDigest(tg, w.payload);
    w.Add(FrameType::TelegramDigest, {w.payload.data(), *n});
    w.Add(FrameType::TelegramDigest, {w.payload.data(), *n});
    w.Ack("tg_pull_digests", 2);
    auto& ctrl = live.telegram->Controller();
    Check(w.Deliver(true) && ctrl.DialogCount() == 1 && ctrl.MessageCount() == 1 &&
              ctrl.MessageAt(0)->dialogId == static_cast<std::int64_t>(kDialog) &&
              ctrl.MessageAt(0)->text.view() == "Wire text",
          "Telegram full-width dialog and duplicate digest");
    (void)w.Take(FrameType::MailDigest);
    wire::MailDigestMessage mail{1, kMessage, 345, 7};
    (void)mail.sender.assign("test@example.invalid");
    (void)mail.subject.assign("Subject");
    (void)mail.snippet.assign("Brief");
    n = DigestCodec::EncodeMailDigest(mail, w.payload);
    w.Add(FrameType::MailDigest, {w.payload.data(), *n});
    w.Ack("mail_pull_digests", 1);
    Check(w.Deliver(), "Accept mail");
    const auto* letter = live.mail->Model().FindMessage(1);
    Check(letter && letter->IsRead() && letter->IsStarred() && letter->timestampMs == 345000 &&
              letter->snippet.view().starts_with("[Attachment]"),
          "Mail flags and milliseconds");
    Check(w.pump.RequestRssRefresh(0).is_ok(), "Request RSS refresh");
    auto frame = w.Take(FrameType::RssItem);
    wire::CborReader r{frame.payload};
    Check(r.ReadMapHeader().value_or(0) == 4 && r.ReadText().value_or("") == "refresh" &&
              r.ReadBool().value_or(false),
          "All-feeds refresh transmitted without filter");
    wire::RssItemMessage item{kFeed, kMessage, 42, 2};
    (void)item.title.assign("Feed title");
    (void)item.url.assign("https://example.invalid/post");
    (void)item.summary.assign("Summary");
    n = DigestCodec::EncodeRssItem(item, w.payload);
    w.Add(FrameType::RssItem, {w.payload.data(), *n});
    w.Add(FrameType::RssItem, {w.payload.data(), *n});
    w.Ack("rss_pull_items", 2);
    auto& store = live.rss->Store();
    Check(w.Deliver(true) && !w.pump.PendingRssFeedRequests() && store.ArticleCount() == 1 &&
              store.FindArticle(1) && store.FindArticle(1)->publishedMs == 42000,
          "RSS stable pair deduplication");
    w.Tick();
}

void CheckStreamBoundaries(BridgeWire& w) noexcept
{
    w.Start();
    w.Hello();
    auto first = w.Seal(std::span{w.batch}.first(12));
    std::array<std::uint8_t, 192> combined{};
    std::copy(first.begin(), first.end(), combined.begin());
    auto last = w.Seal(std::span{w.batch}.subspan(12, w.used - 12));
    std::copy(last.begin(), last.end(),
              combined.begin() + static_cast<std::ptrdiff_t>(first.size()));
    w.used = 0;
    w.Tcp(std::span{combined}.first(first.size() + last.size()));
    Check(w.pump.IsBridgeConnected(), "Two TLS records in one segment reassemble one frame");
    (void)w.Take(FrameType::TelegramDigest);
    w.Add(FrameType::MailDigest, {});
    Check(!w.Deliver(), "Reject unrelated type on matching sequence");
    w.Start();
    w.Hello();
    const auto partial = w.Seal(std::span{w.batch}.first(w.used));
    w.Tcp(partial.first(10));
    Check(!w.pump.IsBridgeConnected(), "Incomplete record has no effect");
    w.Authenticate();
    (void)w.Take(FrameType::TelegramDigest);
    w.Add(FrameType::TelegramDigest, std::span{w.payload}.first(3));
    Check(!w.Deliver(), "Reject truncated digest after reconnect");
    w.Authenticate();
    (void)w.Take(FrameType::TelegramDigest);
    w.Ack("tg_pull_digests");
    Check(w.Deliver(), "No messages");
    (void)w.Take(FrameType::MailDigest);
    wire::MailDigestMessage oversized{1, 99, UINT64_MAX, 0};
    const auto n = DigestCodec::EncodeMailDigest(oversized, w.payload);
    w.Add(FrameType::MailDigest, {w.payload.data(), *n});
    Check(!w.Deliver(), "Reject overflowing seconds-to-ms conversion");
}
