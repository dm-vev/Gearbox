/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestCompanionSync.cpp
 * Unit tests for companion bridge sync framing, retries, ACKs, and state deltas.
 */
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Api/Companion/BridgeFrameCodec.hpp"
#include "gbx/Api/Companion/BridgeMessageCodec.hpp"
#include "gbx/Api/Companion/CborMiniCodec.hpp"
#include "gbx/Environment/CompanionSyncService/BurstSyncFsm.hpp"
#include "gbx/Environment/CompanionSyncService/OfflineOutboxStore.hpp"
#include "gbx/Environment/CompanionSyncService/RssAiBackends.hpp"
#include "gbx/Environment/CompanionSyncService/SyncSessionClient.hpp"
#include "gbx/Environment/CompanionSyncService/TelegramMailBackends.hpp"
#include "gbx/Foundation/Status.hpp"

namespace
{
using namespace gbx::api::companion;
using namespace gbx::environment::companion_sync_service;
using gbx::foundation::StatusCode;

int g_failures = 0;
void Check(bool cond, const char* expr, int line)
{
    if (!cond)
    {
        std::printf("FAIL line %d: %s\n", line, expr);
        ++g_failures;
    }
}
#define CHECK(expr) Check((expr), #expr, __LINE__)

std::uint8_t HexNibble(char c) noexcept
{
    return static_cast<std::uint8_t>((c >= '0' && c <= '9') ? (c - '0') : (c - 'a' + 10));
}
template <std::size_t N>
std::size_t DecodeHex(std::string_view hex, std::array<std::uint8_t, N>& out) noexcept
{
    const std::size_t bytes = hex.size() / 2U;
    for (std::size_t i = 0U; i < bytes; ++i)
    {
        out[i] =
            static_cast<std::uint8_t>((HexNibble(hex[i * 2U]) << 4U) | HexNibble(hex[i * 2U + 1U]));
    }
    return bytes;
}
std::span<const std::uint8_t> AsBytes(std::string_view text) noexcept
{
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

void TestFrameCodecRejection()
{
    std::array<std::uint8_t, 128U> buf{};
    const auto eLen = BridgeFrameCodec::Encode(BridgeMessageType::Ping, 9U, {}, buf);
    const auto eDec = BridgeFrameCodec::Decode({buf.data(), eLen.value()});
    CHECK(eLen && *eLen == BridgeFrameCodec::kMinFrameBytes && eDec && eDec->seqId == 9U);
    const auto pl = AsBytes("hello-bridge");
    const auto len = BridgeFrameCodec::Encode(BridgeMessageType::OutboxPush, 77U, pl, buf);
    const auto dec = BridgeFrameCodec::Decode({buf.data(), len.value()});
    CHECK(len && dec && dec->msgType == BridgeMessageType::OutboxPush && dec->seqId == 77U);
    std::array<std::uint8_t, 8U> tiny{};
    CHECK(BridgeFrameCodec::Encode(BridgeMessageType::Ping, 1U, pl, tiny).error().code() ==
          StatusCode::BufferTooSmall);
    CHECK(BridgeFrameCodec::Decode({buf.data(), 10U}).error().code() == StatusCode::BufferTooSmall);
    auto bad = [&](std::size_t idx, std::uint8_t x, std::size_t extra, StatusCode exp)
    {
        auto copy = buf;
        copy[idx] ^= x;
        CHECK(BridgeFrameCodec::Decode({copy.data(), *len + extra}).error().code() == exp);
    };
    bad(0U, 0xFFU, 0U, StatusCode::InvalidPackageMagic);
    bad(4U, 0x03U, 0U, StatusCode::SchemaVersionMismatch);
    bad(6U, 0x60U, 0U, StatusCode::MalformedPayload);
    bad(*len - 1U, 0x01U, 0U, StatusCode::ChecksumMismatch);
    bad(BridgeFrameCodec::kHeaderBytes, 0x10U, 0U, StatusCode::ChecksumMismatch);
    bad(0U, 0x00U, 1U, StatusCode::MalformedPayload);
}

void TestMessageCodecs()
{
    std::array<std::uint8_t, 1024U> buf{};
    TelegramDigestMessage tg{1001ULL, 2002ULL, 1735000000ULL, 1U, {}, {}};
    CHECK(tg.sender.assign("Alice") && tg.preview.assign("Привет, Gearbox6!"));
    const auto tgLen = BridgeMessageCodec::EncodeTelegramDigest(tg, buf);
    const auto tgDec = BridgeMessageCodec::DecodeTelegramDigest({buf.data(), tgLen.value()});
    CHECK(tgLen && tgDec && tgDec->dialogId == 1001ULL && tgDec->sender.view() == "Alice" &&
          tgDec->preview.view() == "Привет, Gearbox6!");
    CHECK(BridgeMessageCodec::DecodeTelegramDigest({buf.data(), *tgLen + 1U}).error().code() ==
          StatusCode::MalformedPayload);

    MailDigestMessage mail{1ULL, 99ULL, 1735000001ULL, 5U, {}, {}, {}};
    CHECK(mail.sender.assign("  ops@example.org  ") && mail.subject.assign("Sync") &&
          mail.snippet.assign("ok"));
    const auto mLen = BridgeMessageCodec::EncodeMailDigest(mail, buf);
    const auto mDec = BridgeMessageCodec::DecodeMailDigest({buf.data(), mLen.value()});
    CHECK(mLen && mDec && mDec->sender.view() == "ops@example.org" &&
          mDec->subject.view() == "Sync");

    RssItemMessage rss{4ULL, 12ULL, 1735000002ULL, 3U, {}, {}, {}};
    CHECK(rss.title.assign("Release") && rss.url.assign("https://example.org/p") &&
          rss.summary.assign("Compact"));
    const auto rLen = BridgeMessageCodec::EncodeRssItem(rss, buf);
    const auto rDec = BridgeMessageCodec::DecodeRssItem({buf.data(), rLen.value()});
    CHECK(rLen && rDec && rDec->articleId == 12ULL && rDec->url.view() == "https://example.org/p");

    AiChunkMessage ai{77ULL, 2U, true, {}};
    CHECK(ai.tokenText.assign("token"));
    const auto aLen = BridgeMessageCodec::EncodeAiChunk(ai, buf);
    const auto aDec = BridgeMessageCodec::DecodeAiChunk({buf.data(), aLen.value()});
    CHECK(aLen && aDec && aDec->isFinal && aDec->tokenText.view() == "token");
    buf[12] = 2U;
    CHECK(BridgeMessageCodec::DecodeAiChunk({buf.data(), *aLen}).error().code() ==
          StatusCode::MalformedPayload);

    const std::array<std::uint8_t, 4U> cipher{0xDE, 0xAD, 0xBE, 0xEF};
    const auto bLen = BridgeMessageCodec::EncodeBackupChunk({55ULL, 0U, 2U, 1024U, cipher}, buf);
    const auto bDec = BridgeMessageCodec::DecodeBackupChunk({buf.data(), bLen.value()});
    CHECK(bLen && bDec && bDec->ciphertext.size() == 4U && bDec->ciphertext[0] == 0xDE);
    CHECK(
        BridgeMessageCodec::EncodeBackupChunk({55ULL, 2U, 2U, 1024U, cipher}, buf).error().code() ==
        StatusCode::InvalidArgument);
}

void TestGoldenInteropWithPythonBridge()
{
    constexpr std::string_view kPing = "47524258010003002a000000080000006762782d70696e6746d41555";
    constexpr std::string_view kTg =
        "4752425801000a000700000039000000e903000000000000d207000000000000c0ff69670000000001050041"
        "6c6963651700d09fd180d0b8d0b2d0b5d1822c2047656172626f7836218925c1bf";
    std::array<std::uint8_t, 256U> exp{}, enc{}, payload{};
    const std::size_t pingLen = DecodeHex(kPing, exp);
    const auto pingEnc =
        BridgeFrameCodec::Encode(BridgeMessageType::Ping, 42U, AsBytes("gbx-ping"), enc);
    CHECK(pingEnc && *pingEnc == pingLen && std::memcmp(enc.data(), exp.data(), pingLen) == 0);
    const std::size_t tgLen = DecodeHex(kTg, exp);
    TelegramDigestMessage tg{1001ULL, 2002ULL, 1735000000ULL, 1U, {}, {}};
    CHECK(tg.sender.assign("Alice") && tg.preview.assign("Привет, Gearbox6!"));
    const auto pLen = BridgeMessageCodec::EncodeTelegramDigest(tg, payload);
    const auto fLen = BridgeFrameCodec::Encode(BridgeMessageType::TelegramDigest, 7U,
                                               {payload.data(), pLen.value()}, enc);
    CHECK(fLen && *fLen == tgLen && std::memcmp(enc.data(), exp.data(), tgLen) == 0);
    const auto dec = BridgeFrameCodec::Decode({exp.data(), tgLen});
    CHECK(dec && BridgeMessageCodec::DecodeTelegramDigest(dec->payload).value().preview.view() ==
                     "Привет, Gearbox6!");
}

void TestOutboxStorePersistence()
{
    static_assert(OutboxEntry::kMaxPayloadBytes == 384U);
    OfflineOutboxStore store{};
    for (std::size_t i = 0U; i < OfflineOutboxStore::kCapacity; ++i)
    {
        CHECK(
            store.Enqueue(OutboxEntryKind::TelegramReply, AsBytes("msg"), 1000ULL + i).has_value());
    }
    CHECK(store.IsFull() &&
          store.Enqueue(OutboxEntryKind::AiPrompt, AsBytes("x"), 2000ULL).error().code() ==
              StatusCode::QueueFull);
    store.Clear();
    std::array<std::uint8_t, 385U> big{};
    big.fill(0x5AU);
    CHECK(store.Enqueue(OutboxEntryKind::TelegramReply, big, 50ULL).error().code() ==
          StatusCode::MessageTooLarge);
    const auto id1 = store.Enqueue(OutboxEntryKind::TelegramReply, {big.data(), 384U}, 100ULL, 3U);
    const auto id2 = store.Enqueue(OutboxEntryKind::MailDraft, AsBytes("second"), 110ULL, 3U);
    CHECK(id1 && id2 && store.PeekReady(110ULL)->id == *id1 &&
          store.PeekReady(110ULL)->payloadLen == 384U);
    CHECK(OfflineOutboxStore::ComputeBackoffMs(1U) == 1000ULL &&
          OfflineOutboxStore::ComputeBackoffMs(10U) == 60000ULL);
    const auto r1 = store.RecordFailure(*id1, 200ULL);
    CHECK(r1 && *r1 && store.PeekReady(200ULL)->id == *id2 && store.PeekReady(1200ULL)->id == *id1);
    std::array<std::uint8_t, OfflineOutboxStore::kMaxCheckpointBytes> env{};
    std::array<std::uint8_t, OfflineOutboxStore::kMaxSerializedPayloadBytes> scratch{};
    const auto savedLen = store.SaveCheckpoint(env, scratch);
    OfflineOutboxStore restored{};
    CHECK(savedLen && restored.RestoreCheckpoint({env.data(), *savedLen}).is_ok() &&
          restored.Count() == 2U && restored.FindById(*id1)->payload[383] == 0x5AU &&
          restored.Acknowledge(*id2).is_ok() && restored.Count() == 1U);
    env[*savedLen - 1U] ^= 0x5AU;
    CHECK(!restored.RestoreCheckpoint({env.data(), *savedLen}).is_ok() && restored.Count() == 1U);
    CHECK(restored.RecordFailure(*id1, 1200ULL).value() &&
          !restored.RecordFailure(*id1, 5000ULL).value() && restored.IsEmpty() &&
          restored.DroppedPermanentCount() == 1U);
}

void TestBurstSyncFsm()
{
    OfflineOutboxStore outbox{};
    BurstSyncFsm fsm{outbox, BurstSyncConfig{10000ULL, 5000ULL, 4U}};
    const auto id1 = fsm.QueueOffline(OutboxEntryKind::TelegramReply, AsBytes("hi"), 100ULL);
    CHECK(fsm.State() == BurstSyncState::Idle && id1 && fsm.Metrics().offlineQueued == 1U);
    CHECK(fsm.RequestBurst(200ULL, false).code() == StatusCode::DeviceOffline);
    CHECK(fsm.RequestBurst(300ULL, true).is_ok() && fsm.IsRadioActive() &&
          fsm.RequestBurst(310ULL, true).code() == StatusCode::Busy);
    CHECK(fsm.OnConnected(400ULL).is_ok() && fsm.OnDeltasSynced(500ULL).is_ok());
    CHECK(fsm.NextPendingToFlush(550ULL)->id == *id1 && fsm.OnItemAcked(*id1, 600ULL).is_ok() &&
          fsm.State() == BurstSyncState::Cooldown && fsm.Metrics().itemsFlushed == 1U);
    CHECK(fsm.RequestBurst(1000ULL, true).code() == StatusCode::Busy && fsm.Tick(5600ULL).is_ok() &&
          fsm.State() == BurstSyncState::Idle);
    CHECK(fsm.RequestBurst(6000ULL, true).is_ok() && fsm.OnConnected(7000ULL).is_ok() &&
          fsm.Tick(16000ULL).code() == StatusCode::TimedOut && fsm.Metrics().leaseTimeouts == 1U);
}

void TestCborMiniCodec()
{
    std::array<std::uint8_t, 128U> buf{};
    std::array<std::uint8_t, 64U> exp{};
    auto checkHex = [&](std::span<const std::uint8_t> got, std::string_view hex, int line)
    {
        const std::size_t len = DecodeHex(hex, exp);
        Check(got.size() == len && std::memcmp(got.data(), exp.data(), len) == 0, "cbor_hex", line);
    };
    CborWriter w{buf};
    CHECK(w.WriteMapHeader(1U) && w.WriteText("token") && w.WriteText("secret-gbx-token"));
    checkHex(w.WrittenSpan(), "a165746f6b656e707365637265742d6762782d746f6b656e", __LINE__);
    CborReader r{w.WrittenSpan()};
    CHECK(r.ReadMapHeader().value() == 1U && r.ReadText().value() == "token" &&
          r.ReadText().value() == "secret-gbx-token" && r.IsAtEnd());
    CborWriter v{buf};
    CHECK(v.WriteArrayHeader(4U) && v.WriteUInt(1U) && v.WriteBool(true) && v.WriteBool(false) &&
          v.WriteNull());
    checkHex(v.WrittenSpan(), "8401f5f4f6", __LINE__);
    const std::array<std::uint8_t, 3U> bad{0xBFU, 0xFFU, 0x18U};
    const std::span<const std::uint8_t> bMap{bad.data(), 2U};
    const std::span<const std::uint8_t> bInt{bad.data() + 2U, 1U};
    CHECK(!CborReader{bMap}.ReadMapHeader() && !CborReader{bInt}.ReadUInt() &&
          !CborReader{{}}.ReadNull());
}

class MockQueueTransport final : public ISyncTransport
{
public:
    static constexpr std::size_t kMaxFrames = 8U;
    std::array<std::array<std::uint8_t, SyncSessionClient::kFullFrameBufferBytes>, kMaxFrames>
        m_q{};
    std::array<std::size_t, kMaxFrames> m_len{};
    std::size_t m_head{0U}, m_tail{0U};
    bool m_autoReply{true}, m_failJsonNext{false};
    void PushFrame(BridgeMessageType t, std::uint32_t seq, std::span<const std::uint8_t> pl)
    {
        const auto n = BridgeFrameCodec::Encode(t, seq, pl, m_q[m_tail]);
        CHECK(n.has_value());
        m_len[m_tail++] = n.value_or(0U);
    }
    gbx::foundation::Status Send(std::span<const std::uint8_t> bytes) noexcept override
    {
        const auto f = BridgeFrameCodec::Decode(bytes);
        if (!f)
        {
            return f.error();
        }
        if (!m_autoReply)
        {
            return gbx::foundation::Status::ok();
        }
        if (f->msgType == BridgeMessageType::Hello)
        {
            PushFrame(BridgeMessageType::HelloAck, f->seqId, {});
        }
        else if (f->msgType == BridgeMessageType::Ping)
        {
            PushFrame(BridgeMessageType::Pong, f->seqId, f->payload);
        }
        else if (f->msgType == BridgeMessageType::OutboxPush && m_failJsonNext)
        {
            m_failJsonNext = false;
            PushFrame(BridgeMessageType::OutboxAck, f->seqId,
                      AsBytes("{\"ok\":false,\"error\":\"unauthenticated\"}"));
        }
        else if (f->msgType == BridgeMessageType::OutboxPush)
        {
            std::array<std::uint8_t, 16U> cb{};
            CborWriter cw{cb};
            CHECK(cw.WriteMapHeader(1U) && cw.WriteText("ok") && cw.WriteBool(true));
            PushFrame(BridgeMessageType::OutboxAck, f->seqId, cw.WrittenSpan());
        }
        return gbx::foundation::Status::ok();
    }
    gbx::foundation::Expected<std::size_t> Receive(std::span<std::uint8_t> dst) noexcept override
    {
        if (m_head >= m_tail)
        {
            return gbx::foundation::unexpected(gbx::foundation::Status{StatusCode::WouldBlock});
        }
        const std::size_t n = m_len[m_head];
        if (dst.size() < n)
        {
            return gbx::foundation::unexpected(gbx::foundation::Status{StatusCode::BufferTooSmall});
        }
        std::memcpy(dst.data(), m_q[m_head++].data(), n);
        return n;
    }
};

struct RecordingSink final : public ISyncInboundSink
{
    std::size_t tgCount{0U}, mailCount{0U}, rssCount{0U}, aiCount{0U};
    void OnTelegramDigest(const TelegramDigestMessage& m) noexcept override
    {
        tgCount += (m.sender.view() == "Bob") ? 1U : 0U;
    }
    void OnMailDigest(const MailDigestMessage& m) noexcept override
    {
        mailCount += (m.subject.view() == "Hi") ? 1U : 0U;
    }
    void OnRssItem(const RssItemMessage& m) noexcept override
    {
        rssCount += (m.title.view() == "News") ? 1U : 0U;
    }
    void OnAiChunk(const AiChunkMessage& m) noexcept override
    {
        aiCount += (m.isFinal && m.tokenText.view() == "ok!") ? 1U : 0U;
    }
};

void TestAckValidationLargeBuffers()
{
    CHECK(!SyncSessionClient::IsAckOk({}) && SyncSessionClient::IsAckOk(AsBytes("{\"ok\":true}")));
    CHECK(SyncSessionClient::IsAckOk(AsBytes(" {\"op\":\"tg_send\", \"ok\": true} ")));
    CHECK(!SyncSessionClient::IsAckOk(AsBytes("{\"ok\":false,\"error\":\"unauthenticated\"}")));
    CHECK(!SyncSessionClient::IsAckOk(AsBytes("{\"error\":\"\\\"ok\\\":true\"}")));
    CHECK(!SyncSessionClient::IsAckOk(AsBytes("{\"not_ok\":true}")));
    CHECK(!SyncSessionClient::IsAckOk(AsBytes("{\"ok\":true,\"ok\":false}")));
    CHECK(!SyncSessionClient::IsAckOk(AsBytes("{\"ok\":true")));
    std::array<std::uint8_t, 32U> cb{};
    CborWriter cw{cb};
    CHECK(cw.WriteMapHeader(1U) && cw.WriteText("op") && cw.WriteText("noop"));
    CHECK(!SyncSessionClient::IsAckOk(cw.WrittenSpan()));

    OfflineOutboxStore outbox{};
    BurstSyncFsm fsm{outbox, BurstSyncConfig{10000ULL, 5000ULL, 8U}};
    MockQueueTransport mock{};
    std::array<std::uint8_t, SyncSessionClient::kFullFrameBufferBytes> txBuf{}, rxBuf{}, scrBuf{};
    SyncSessionClient client{mock, fsm, SyncIoBuffers{txBuf, rxBuf, scrBuf}};
    CHECK(client.RxCapacity() == SyncSessionClient::kFullFrameBufferBytes);
    CHECK(fsm.QueueOffline(OutboxEntryKind::TelegramReply, AsBytes("m1"), 100ULL) &&
          fsm.QueueOffline(OutboxEntryKind::MailDraft, AsBytes("m2"), 101ULL));
    CHECK(fsm.RequestBurst(200ULL, true) && client.HandshakeHello("tok-1", 250ULL) &&
          client.SendPing(300ULL) && fsm.OnDeltasSynced(310ULL));
    mock.m_failJsonNext = true;
    const auto flushed = client.FlushOutbox(320ULL);
    CHECK(flushed && *flushed == 1U && outbox.Count() == 1U && fsm.Metrics().itemsFailed == 1U);
    mock.m_autoReply = false;
    std::array<char, 2048U> bigJson{};
    const std::string_view pfx = "{\"ok\":true,\"pad\":\"";
    std::memcpy(bigJson.data(), pfx.data(), pfx.size());
    std::memset(bigJson.data() + pfx.size(), 'a', 1500U);
    bigJson[pfx.size() + 1500U] = '"';
    bigJson[pfx.size() + 1501U] = '}';
    mock.PushFrame(BridgeMessageType::OutboxAck, 99U,
                   AsBytes({bigJson.data(), pfx.size() + 1502U}));
    const auto bigAck = client.DrainResponseFrames(4U, nullptr, false);
    CHECK(bigAck && bigAck->payload.size() > 1500U && SyncSessionClient::IsAckOk(bigAck->payload));
}

void TestMultiFrameDrainBuilders()
{
    OfflineOutboxStore outbox{};
    BurstSyncFsm fsm{outbox};
    MockQueueTransport mock{};
    mock.m_autoReply = false;
    std::array<std::uint8_t, SyncSessionClient::kFullFrameBufferBytes> txBuf{}, rxBuf{}, scrBuf{};
    SyncSessionClient client{mock, fsm, SyncIoBuffers{txBuf, rxBuf, scrBuf}};
    RecordingSink sink{};
    client.SetInboundSink(&sink);

    std::array<std::uint8_t, 512U> pl{};
    TelegramDigestMessage tg{1ULL, 2ULL, 0ULL, 0U, {}, {}};
    MailDigestMessage mail{1ULL, 3ULL, 0ULL, 0U, {}, {}, {}};
    RssItemMessage rss{2ULL, 4ULL, 0ULL, 1U, {}, {}, {}};
    AiChunkMessage ai{9ULL, 0U, true, {}};
    CHECK(tg.sender.assign("Bob") && mail.subject.assign("Hi") && rss.title.assign("News") &&
          ai.tokenText.assign("ok!"));
    mock.PushFrame(BridgeMessageType::TelegramDigest, 7U,
                   {pl.data(), BridgeMessageCodec::EncodeTelegramDigest(tg, pl).value()});
    mock.PushFrame(BridgeMessageType::MailDigest, 7U,
                   {pl.data(), BridgeMessageCodec::EncodeMailDigest(mail, pl).value()});
    mock.PushFrame(BridgeMessageType::RssItem, 7U,
                   {pl.data(), BridgeMessageCodec::EncodeRssItem(rss, pl).value()});
    mock.PushFrame(BridgeMessageType::AiChunk, 7U,
                   {pl.data(), BridgeMessageCodec::EncodeAiChunk(ai, pl).value()});
    mock.PushFrame(BridgeMessageType::OutboxAck, 7U, AsBytes("{\"ok\":true,\"count\":4}"));
    const auto ack = client.TransactFrame(BridgeMessageType::OutboxPush, 7U, AsBytes("{}"));
    CHECK(ack && client.LastDrainedDataFrames() == 4U && sink.tgCount == 1U &&
          sink.mailCount == 1U && sink.rssCount == 1U && sink.aiCount == 1U);

    InboundBridgeMessage msg{};
    const auto rw = BridgeFrameCodec::Encode(
        BridgeMessageType::RssItem, 8U,
        {pl.data(), BridgeMessageCodec::EncodeRssItem(rss, pl).value()}, txBuf);
    CHECK(rw && client.IngestInboundFrame({txBuf.data(), *rw}, msg).is_ok() &&
          msg.msgType == BridgeMessageType::RssItem && msg.rss.title.view() == "News");

    const auto mId = MailSyncBackend::QueueOfflineDraft(outbox, 5U, "u@x.y", "Sub", "Body", 200ULL);
    CHECK(mId.has_value());
    CborReader mr{outbox.FindById(*mId)->PayloadSpan()};
    CHECK(mr.ReadMapHeader().value() == 5U && mr.ReadText().value() == "op" &&
          mr.ReadText().value() == "mail_send");
    const auto lLen = RssSyncBackend::BuildListFeedsFrame(11U, txBuf);
    const auto lDec = BridgeFrameCodec::Decode({txBuf.data(), lLen.value()});
    CborReader lr{lDec->payload};
    CHECK(lDec->msgType == BridgeMessageType::OutboxPush && lr.ReadMapHeader().value() == 1U &&
          lr.ReadText().value() == "op" && lr.ReadText().value() == "rss_list_feeds");
    const auto sLen = RssSyncBackend::BuildSyncItemsFrame(12U, true, 42ULL, true, 10ULL, 8U, txBuf);
    const auto sDec = BridgeFrameCodec::Decode({txBuf.data(), sLen.value()});
    CborReader sr{sDec->payload};
    CHECK(sDec->msgType == BridgeMessageType::RssItem && sr.ReadMapHeader().value() == 4U &&
          sr.ReadText().value() == "feed_id" && sr.ReadUInt().value() == 42ULL &&
          sr.ReadText().value() == "refresh" && sr.ReadBool().value());
}
} // namespace

int main()
{
    TestFrameCodecRejection();
    TestMessageCodecs();
    TestGoldenInteropWithPythonBridge();
    TestOutboxStorePersistence();
    TestBurstSyncFsm();
    TestCborMiniCodec();
    TestAckValidationLargeBuffers();
    TestMultiFrameDrainBuilders();
    std::printf("TEST_COMPANION_SYNC %s (%d failures)\n", g_failures ? "FAILED" : "OK", g_failures);
    return g_failures != 0 ? 1 : 0;
}
