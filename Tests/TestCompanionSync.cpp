/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestCompanionSync.cpp
 * Unit tests for companion bridge sync framing, retries, and state deltas.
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
#include "gbx/Environment/CompanionSyncService/SyncSessionClient.hpp"
#include "gbx/Foundation/Status.hpp"

namespace
{

using gbx::api::companion::AiChunkMessage;
using gbx::api::companion::BackupChunkMessage;
using gbx::api::companion::BridgeFrameCodec;
using gbx::api::companion::BridgeMessageCodec;
using gbx::api::companion::BridgeMessageType;
using gbx::api::companion::CborReader;
using gbx::api::companion::CborWriter;
using gbx::api::companion::MailDigestMessage;
using gbx::api::companion::RssItemMessage;
using gbx::api::companion::TelegramDigestMessage;
using gbx::environment::companion_sync_service::BurstSyncConfig;
using gbx::environment::companion_sync_service::BurstSyncFsm;
using gbx::environment::companion_sync_service::BurstSyncState;
using gbx::environment::companion_sync_service::ISyncTransport;
using gbx::environment::companion_sync_service::OfflineOutboxStore;
using gbx::environment::companion_sync_service::OutboxEntryKind;
using gbx::environment::companion_sync_service::SyncSessionClient;
using gbx::foundation::StatusCode;

int g_failures = 0;

void Check(bool cond, const char* expr, int line)
{
    if (!cond)
    {
        std::printf("FAIL line %d: %s\n", line, expr);
        g_failures += 1;
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

[[nodiscard]] std::uint8_t HexNibble(char c) noexcept
{
    return static_cast<std::uint8_t>((c >= '0' && c <= '9') ? (c - '0') : (c - 'a' + 10));
}

template <std::size_t N>
[[nodiscard]] std::size_t DecodeHex(std::string_view hex, std::array<std::uint8_t, N>& out) noexcept
{
    const std::size_t bytes = hex.size() / 2U;
    for (std::size_t i = 0U; i < bytes; ++i)
    {
        out[i] =
            static_cast<std::uint8_t>((HexNibble(hex[i * 2U]) << 4U) | HexNibble(hex[i * 2U + 1U]));
    }
    return bytes;
}

[[nodiscard]] std::span<const std::uint8_t> AsBytes(std::string_view text) noexcept
{
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

void TestFrameCodecRejection()
{
    std::array<std::uint8_t, 128U> buf{};
    const auto emptyLen = BridgeFrameCodec::Encode(BridgeMessageType::Ping, 9U, {}, buf);
    const auto emptyDecoded = BridgeFrameCodec::Decode({buf.data(), emptyLen.value()});
    CHECK(emptyLen && emptyLen.value() == BridgeFrameCodec::kMinFrameBytes && emptyDecoded &&
          emptyDecoded.value().seqId == 9U && emptyDecoded.value().payload.empty());
    const auto payload = AsBytes("hello-bridge");
    const auto len = BridgeFrameCodec::Encode(BridgeMessageType::OutboxPush, 77U, payload, buf);
    const auto decoded = BridgeFrameCodec::Decode({buf.data(), len.value()});
    CHECK(len && decoded && decoded.value().msgType == BridgeMessageType::OutboxPush &&
          decoded.value().seqId == 77U && decoded.value().payload.size() == payload.size());
    std::array<std::uint8_t, 8U> tiny{};
    CHECK(BridgeFrameCodec::Encode(BridgeMessageType::Ping, 1U, payload, tiny).error().code() ==
          StatusCode::BufferTooSmall);
    CHECK(BridgeFrameCodec::Decode({buf.data(), 10U}).error().code() == StatusCode::BufferTooSmall);
    auto corrupt = [&](std::size_t idx, std::uint8_t xorVal, std::size_t extra, StatusCode exp)
    {
        auto copy = buf;
        copy[idx] ^= xorVal;
        CHECK(BridgeFrameCodec::Decode({copy.data(), len.value() + extra}).error().code() == exp);
    };
    corrupt(0U, 0xFFU, 0U, StatusCode::InvalidPackageMagic);
    corrupt(4U, 0x03U, 0U, StatusCode::SchemaVersionMismatch);
    corrupt(6U, 0x60U, 0U, StatusCode::MalformedPayload);
    corrupt(len.value() - 1U, 0x01U, 0U, StatusCode::ChecksumMismatch);
    corrupt(BridgeFrameCodec::kHeaderBytes, 0x10U, 0U, StatusCode::ChecksumMismatch);
    corrupt(0U, 0x00U, 1U, StatusCode::MalformedPayload);
}

void TestMessageCodecs()
{
    std::array<std::uint8_t, 1024U> buf{};

    TelegramDigestMessage tg{};
    tg.dialogId = 1001ULL;
    tg.messageId = 2002ULL;
    tg.timestampUtcSec = 1735000000ULL;
    tg.flags = TelegramDigestMessage::kFlagOutgoing;
    CHECK(tg.sender.assign("Alice"));
    CHECK(tg.preview.assign("Привет, Gearbox6!"));
    const auto tgLen = BridgeMessageCodec::EncodeTelegramDigest(tg, buf);
    CHECK(tgLen.has_value());
    const auto tgDec =
        BridgeMessageCodec::DecodeTelegramDigest(std::span{buf.data(), tgLen.value()});
    CHECK(tgDec.has_value() && tgDec.value().dialogId == 1001ULL);
    CHECK(tgDec.value().sender.view() == "Alice");
    CHECK(tgDec.value().preview.view() == "Привет, Gearbox6!");
    CHECK(BridgeMessageCodec::DecodeTelegramDigest(std::span{buf.data(), tgLen.value() + 1U})
              .error()
              .code() == StatusCode::MalformedPayload);

    MailDigestMessage mail{};
    mail.accountId = 1ULL;
    mail.messageUid = 99ULL;
    mail.timestampUtcSec = 1735000001ULL;
    mail.flags = MailDigestMessage::kFlagSeen | MailDigestMessage::kFlagHasAttachment;
    CHECK(mail.sender.assign("  ops@example.org  "));
    CHECK(mail.subject.assign("Sync Status"));
    CHECK(mail.snippet.assign("All nominal"));
    const auto mailLen = BridgeMessageCodec::EncodeMailDigest(mail, buf);
    CHECK(mailLen.has_value());
    const auto mailDec =
        BridgeMessageCodec::DecodeMailDigest(std::span{buf.data(), mailLen.value()});
    CHECK(mailDec.has_value() && mailDec.value().sender.view() == "ops@example.org");
    CHECK(mailDec.value().subject.view() == "Sync Status");

    RssItemMessage rss{};
    rss.feedId = 4ULL;
    rss.articleId = 12ULL;
    rss.publishedUtcSec = 1735000002ULL;
    rss.readMinutes = 3U;
    CHECK(rss.title.assign("Release Notes"));
    CHECK(rss.url.assign("https://example.org/post"));
    CHECK(rss.summary.assign("Compact digest"));
    const auto rssLen = BridgeMessageCodec::EncodeRssItem(rss, buf);
    CHECK(rssLen.has_value());
    const auto rssDec = BridgeMessageCodec::DecodeRssItem(std::span{buf.data(), rssLen.value()});
    CHECK(rssDec.has_value() && rssDec.value().articleId == 12ULL);
    CHECK(rssDec.value().url.view() == "https://example.org/post");

    AiChunkMessage ai{};
    ai.requestId = 77ULL;
    ai.chunkIndex = 2U;
    ai.isFinal = true;
    CHECK(ai.tokenText.assign("token"));
    const auto aiLen = BridgeMessageCodec::EncodeAiChunk(ai, buf);
    CHECK(aiLen.has_value());
    const auto aiDec = BridgeMessageCodec::DecodeAiChunk(std::span{buf.data(), aiLen.value()});
    CHECK(aiDec.has_value() && aiDec.value().isFinal && aiDec.value().tokenText.view() == "token");
    buf[12] = 2U;
    CHECK(BridgeMessageCodec::DecodeAiChunk(std::span{buf.data(), aiLen.value()}).error().code() ==
          StatusCode::MalformedPayload);

    const std::array<std::uint8_t, 4U> cipher{0xDE, 0xAD, 0xBE, 0xEF};
    const BackupChunkMessage bk{55ULL, 0U, 2U, 1024U, cipher};
    const auto bkLen = BridgeMessageCodec::EncodeBackupChunk(bk, buf);
    CHECK(bkLen.has_value());
    const auto bkDec = BridgeMessageCodec::DecodeBackupChunk(std::span{buf.data(), bkLen.value()});
    CHECK(bkDec.has_value() && bkDec.value().ciphertext.size() == 4U);
    CHECK(bkDec.value().ciphertext[0] == 0xDE && bkDec.value().ciphertext[3] == 0xEF);
    const BackupChunkMessage badBk{55ULL, 2U, 2U, 1024U, cipher};
    CHECK(BridgeMessageCodec::EncodeBackupChunk(badBk, buf).error().code() ==
          StatusCode::InvalidArgument);
}

void TestGoldenInteropWithPythonBridge()
{
    constexpr std::string_view kPingGolden =
        "47524258010003002a000000080000006762782d70696e6746d41555";
    constexpr std::string_view kTgGolden =
        "4752425801000a000700000039000000e903000000000000d207000000000000c0ff69670000000001050041"
        "6c6963651700d09fd180d0b8d0b2d0b5d1822c2047656172626f7836218925c1bf";

    std::array<std::uint8_t, 256U> expected{};
    std::array<std::uint8_t, 256U> encoded{};

    const std::size_t pingExpLen = DecodeHex(kPingGolden, expected);
    const auto pingEncLen =
        BridgeFrameCodec::Encode(BridgeMessageType::Ping, 42U, AsBytes("gbx-ping"), encoded);
    CHECK(pingEncLen.has_value() && pingEncLen.value() == pingExpLen);
    CHECK(std::memcmp(encoded.data(), expected.data(), pingExpLen) == 0);

    const std::size_t tgExpLen = DecodeHex(kTgGolden, expected);
    TelegramDigestMessage tg{};
    tg.dialogId = 1001ULL;
    tg.messageId = 2002ULL;
    tg.timestampUtcSec = 1735000000ULL;
    tg.flags = TelegramDigestMessage::kFlagOutgoing;
    CHECK(tg.sender.assign("Alice"));
    CHECK(tg.preview.assign("Привет, Gearbox6!"));
    std::array<std::uint8_t, 128U> payload{};
    const auto payloadLen = BridgeMessageCodec::EncodeTelegramDigest(tg, payload);
    CHECK(payloadLen.has_value());
    const auto frameLen =
        BridgeFrameCodec::Encode(BridgeMessageType::TelegramDigest, 7U,
                                 std::span{payload.data(), payloadLen.value()}, encoded);
    CHECK(frameLen.has_value() && frameLen.value() == tgExpLen);
    CHECK(std::memcmp(encoded.data(), expected.data(), tgExpLen) == 0);

    const auto decoded = BridgeFrameCodec::Decode(std::span{expected.data(), tgExpLen});
    CHECK(decoded.has_value() && decoded.value().msgType == BridgeMessageType::TelegramDigest);
    const auto tgDec = BridgeMessageCodec::DecodeTelegramDigest(decoded.value().payload);
    CHECK(tgDec.has_value() && tgDec.value().preview.view() == "Привет, Gearbox6!");
}

void TestOutboxStorePersistence()
{
    OfflineOutboxStore store{};
    for (std::size_t i = 0U; i < OfflineOutboxStore::kCapacity; ++i)
    {
        CHECK(
            store.Enqueue(OutboxEntryKind::TelegramReply, AsBytes("msg"), 1000ULL + i).has_value());
    }
    CHECK(store.IsFull());
    CHECK(store.Enqueue(OutboxEntryKind::AiPrompt, AsBytes("overflow"), 2000ULL).error().code() ==
          StatusCode::QueueFull);

    store.Clear();
    const auto id1 = store.Enqueue(OutboxEntryKind::TelegramReply, AsBytes("first"), 100ULL, 3U);
    const auto id2 = store.Enqueue(OutboxEntryKind::MailDraft, AsBytes("second"), 110ULL, 3U);
    CHECK(id1.has_value() && id2.has_value() && id1.value() < id2.value());
    CHECK(store.PeekReady(110ULL)->id == id1.value());

    CHECK(OfflineOutboxStore::ComputeBackoffMs(1U) == 1000ULL);
    CHECK(OfflineOutboxStore::ComputeBackoffMs(2U) == 2000ULL);
    CHECK(OfflineOutboxStore::ComputeBackoffMs(3U) == 4000ULL);
    CHECK(OfflineOutboxStore::ComputeBackoffMs(10U) == 60000ULL);

    const auto r1 = store.RecordFailure(id1.value(), 200ULL);
    CHECK(r1.has_value() && r1.value());
    CHECK(store.PeekReady(200ULL)->id == id2.value());
    CHECK(store.PeekReady(1200ULL)->id == id1.value());

    std::array<std::uint8_t, OfflineOutboxStore::kMaxCheckpointBytes> env{};
    std::array<std::uint8_t, OfflineOutboxStore::kMaxSerializedPayloadBytes> scratch{};
    const auto savedLen = store.SaveCheckpoint(env, scratch);
    CHECK(savedLen.has_value());

    OfflineOutboxStore restored{};
    CHECK(restored.RestoreCheckpoint(std::span{env.data(), savedLen.value()}).is_ok());
    CHECK(restored.Count() == 2U);
    CHECK(restored.PeekReady(200ULL)->id == id2.value());
    CHECK(restored.Acknowledge(id2.value()).is_ok());
    CHECK(restored.Count() == 1U);

    // Corrupt checkpoint must leave live state untouched (atomic restore).
    env[savedLen.value() - 1U] ^= 0x5AU;
    CHECK(!restored.RestoreCheckpoint(std::span{env.data(), savedLen.value()}).is_ok());
    CHECK(restored.Count() == 1U);
    CHECK(restored.FindById(id1.value()) != nullptr);

    const auto r2 = restored.RecordFailure(id1.value(), 1200ULL);
    const auto r3 = restored.RecordFailure(id1.value(), 5000ULL);
    CHECK(r2.has_value() && r2.value());
    CHECK(r3.has_value() && !r3.value());
    CHECK(restored.IsEmpty() && restored.DroppedPermanentCount() == 1U);
    CHECK(restored.Acknowledge(id1.value()).code() == StatusCode::NotFound);
}

void TestBurstSyncFsm()
{
    OfflineOutboxStore outbox{};
    BurstSyncFsm fsm{outbox, BurstSyncConfig{10000ULL, 5000ULL, 4U}};

    CHECK(fsm.State() == BurstSyncState::Idle);
    const auto id1 = fsm.QueueOffline(OutboxEntryKind::TelegramReply, AsBytes("hi"), 100ULL);
    CHECK(id1.has_value() && fsm.Metrics().offlineQueued == 1U);

    CHECK(fsm.RequestBurst(200ULL, false).code() == StatusCode::DeviceOffline);
    CHECK(fsm.State() == BurstSyncState::Idle);

    CHECK(fsm.RequestBurst(300ULL, true).is_ok());
    CHECK(fsm.State() == BurstSyncState::Connecting && fsm.IsRadioActive());
    CHECK(fsm.RequestBurst(310ULL, true).code() == StatusCode::Busy);
    CHECK(fsm.OnConnected(400ULL).is_ok() && fsm.State() == BurstSyncState::Syncing);
    CHECK(fsm.OnDeltasSynced(500ULL).is_ok() && fsm.State() == BurstSyncState::Flushing);

    const auto* item = fsm.NextPendingToFlush(550ULL);
    CHECK(item != nullptr && item->id == id1.value());
    CHECK(fsm.OnItemAcked(id1.value(), 600ULL).is_ok());
    CHECK(fsm.State() == BurstSyncState::Cooldown && !fsm.IsRadioActive());
    CHECK(fsm.Metrics().burstsCompleted == 1U && fsm.Metrics().itemsFlushed == 1U);
    CHECK(fsm.RequestBurst(1000ULL, true).code() == StatusCode::Busy);
    CHECK(fsm.Tick(5600ULL).is_ok() && fsm.State() == BurstSyncState::Idle);

    // Burst lease timeout test from Syncing state.
    CHECK(fsm.RequestBurst(6000ULL, true).is_ok());
    CHECK(fsm.OnConnected(7000ULL).is_ok());
    CHECK(fsm.Tick(16000ULL).code() == StatusCode::TimedOut);
    CHECK(fsm.State() == BurstSyncState::Cooldown && fsm.Metrics().leaseTimeouts == 1U);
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
    CborWriter n{buf};
    const std::array<std::uint8_t, 3U> raw{1U, 2U, 3U};
    CHECK(n.WriteUInt(1000U) && n.WriteNegInt(-100) && n.WriteText("Привет") && n.WriteBytes(raw));
    CborReader nr{n.WrittenSpan()};
    CHECK(nr.ReadUInt().value() == 1000U && nr.ReadNegInt().value() == -100 &&
          nr.ReadText().value() == "Привет" && nr.ReadBytes().value().size() == 3U && nr.IsAtEnd());
    const std::array<std::uint8_t, 3U> bad{0xBFU, 0xFFU, 0x18U};
    const std::span<const std::uint8_t> bMap{bad.data(), 2U};
    const std::span<const std::uint8_t> bInt{bad.data() + 2U, 1U};
    CHECK(!CborReader{bMap}.ReadMapHeader() && !CborReader{bInt}.ReadUInt() &&
          !CborReader{{}}.ReadNull());
}

class MockSyncTransport final : public ISyncTransport
{
public:
    bool m_failNext{false};
    std::array<std::uint8_t, 256U> m_resp{};
    std::size_t m_respLen{0U};
    [[nodiscard]] gbx::foundation::Status
    Send(std::span<const std::uint8_t> bytes) noexcept override
    {
        const auto f = BridgeFrameCodec::Decode(bytes);
        if (!f)
        {
            return f.error();
        }
        if (f->msgType == BridgeMessageType::Hello)
        {
            CborReader r{f->payload};
            if (!r.ReadMapHeader() || r.ReadText().value() != "token" ||
                r.ReadText().value() != "tok-1")
            {
                return StatusCode::AuthenticationFailed;
            }
            m_respLen =
                BridgeFrameCodec::Encode(BridgeMessageType::HelloAck, f->seqId, {}, m_resp).value();
        }
        else if (f->msgType == BridgeMessageType::Ping)
        {
            m_respLen =
                BridgeFrameCodec::Encode(BridgeMessageType::Pong, f->seqId, f->payload, m_resp)
                    .value();
        }
        else if (f->msgType == BridgeMessageType::OutboxPush)
        {
            std::array<std::uint8_t, 16U> cb{};
            CborWriter cw{cb};
            CHECK(cw.WriteMapHeader(1U) && cw.WriteText("ok") && cw.WriteBool(!m_failNext));
            m_failNext = false;
            m_respLen = BridgeFrameCodec::Encode(BridgeMessageType::OutboxAck, f->seqId,
                                                 cw.WrittenSpan(), m_resp)
                            .value();
        }
        return gbx::foundation::Status::ok();
    }
    [[nodiscard]] gbx::foundation::Expected<std::size_t>
    Receive(std::span<std::uint8_t> dst) noexcept override
    {
        std::memcpy(dst.data(), m_resp.data(), m_respLen);
        return m_respLen;
    }
};

void TestSyncSessionClient()
{
    OfflineOutboxStore outbox{};
    BurstSyncFsm fsm{outbox, BurstSyncConfig{10000ULL, 5000ULL, 8U}};
    MockSyncTransport mock{};
    SyncSessionClient client{mock, fsm};
    CHECK(client.SendPing(10ULL).code() == StatusCode::AuthenticationFailed);
    CHECK(fsm.QueueOffline(OutboxEntryKind::TelegramReply, AsBytes("m1"), 100ULL) &&
          fsm.QueueOffline(OutboxEntryKind::MailDraft, AsBytes("m2"), 101ULL));
    CHECK(fsm.RequestBurst(200ULL, true) && client.HandshakeHello("tok-1", 250ULL) &&
          client.IsAuthenticated());
    CHECK(fsm.State() == BurstSyncState::Syncing && client.SendPing(300ULL) &&
          fsm.OnDeltasSynced(310ULL));
    mock.m_failNext = true;
    const auto flushed = client.FlushOutbox(320ULL);
    CHECK(flushed && flushed.value() == 1U && outbox.Count() == 1U &&
          fsm.Metrics().itemsFailed == 1U && fsm.Metrics().itemsFlushed == 1U);
    TelegramDigestMessage tg{7ULL, 9ULL, 0ULL, 0U, {}, {}}, outTg{};
    CHECK(tg.sender.assign("Bob") && tg.preview.assign("ping"));
    std::array<std::uint8_t, 128U> payload{};
    std::array<std::uint8_t, 256U> wire{};
    const auto pLen = BridgeMessageCodec::EncodeTelegramDigest(tg, payload);
    const auto wLen = BridgeFrameCodec::Encode(BridgeMessageType::TelegramDigest, 55U,
                                               {payload.data(), pLen.value()}, wire);
    CHECK(client.IngestInboundFrame({wire.data(), wLen.value()}, outTg) &&
          outTg.sender.view() == "Bob");
    wire[wLen.value() - 1U] ^= 0xFFU;
    CHECK(!client.IngestInboundFrame({wire.data(), wLen.value()}, outTg));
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
    TestSyncSessionClient();

    if (g_failures != 0)
    {
        std::printf("TEST_COMPANION_SYNC FAILED (%d failures)\n", g_failures);
        return 1;
    }
    std::printf("TEST_COMPANION_SYNC OK\n");
    return 0;
}
