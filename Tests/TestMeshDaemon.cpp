/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestMeshDaemon.cpp
 *
 * Unit tests for mesh radio daemon packet routing, dedupe, and duty cycling.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Api/MeshRadio/AckTracker.hpp"
#include "gbx/Api/MeshRadio/DuplicateFilter.hpp"
#include "gbx/Api/MeshRadio/MeshCoreCodec.hpp"
#include "gbx/Api/MeshRadio/MeshNodeDirectory.hpp"
#include "gbx/Api/MeshRadio/MeshtasticCodec.hpp"
#include "gbx/Environment/MeshRadioService/MeshDaemon.hpp"
#include "gbx/Environment/MeshRadioService/MeshStackPersister.hpp"
#include "gbx/Environment/MeshRadioService/VirtualLoraPipe.hpp"

namespace
{

namespace mr = gbx::api::mesh_radio;
namespace svc = gbx::environment::mesh_radio_service;
namespace fnd = gbx::foundation;

int g_failures = 0;

void Expect(bool cond, const char* expr, int line) noexcept
{
    if (!cond)
    {
        std::printf("FAIL [line %d]: %s\n", line, expr);
        ++g_failures;
    }
}

#define EXPECT_TRUE(cond) Expect((cond), #cond, __LINE__)

void TestMeshCoreCodec() noexcept
{
    mr::MeshCoreFrame frame{};
    frame.routeType = mr::MeshCoreRouteType::TransportFlood;
    frame.payloadType = mr::MeshCorePayloadType::GroupText;
    frame.transportCode = 0x11223344U;
    EXPECT_TRUE(mr::MeshCoreCodec::AppendPathHop(frame, 0xAAU).is_ok());
    EXPECT_TRUE(mr::MeshCoreCodec::AppendPathHop(frame, 0xBBU).is_ok());
    const std::string_view payload = "MeshCore v1 payload";
    frame.payloadLen = static_cast<std::uint8_t>(payload.size());
    std::memcpy(frame.payload.data(), payload.data(), payload.size());

    std::array<std::uint8_t, mr::MeshCoreCodec::kMaxFrameBytes> wire{};
    const auto enc = mr::MeshCoreCodec::Encode(frame, wire);
    EXPECT_TRUE(enc.has_value());
    const auto dec = mr::MeshCoreCodec::Decode(std::span<const std::uint8_t>{wire.data(), *enc});
    EXPECT_TRUE(dec.has_value());
    EXPECT_TRUE(dec->routeType == mr::MeshCoreRouteType::TransportFlood);
    EXPECT_TRUE(dec->transportCode == 0x11223344U);
    EXPECT_TRUE(dec->pathLen == 2U && dec->pathHashes[0] == 0xAAU && dec->pathHashes[1] == 0xBBU);
    EXPECT_TRUE(dec->payloadLen == payload.size());

    wire[*enc - 1U] ^= 0x80U;
    EXPECT_TRUE(!mr::MeshCoreCodec::Decode(std::span<const std::uint8_t>{wire.data(), *enc}));

    mr::MeshCoreFrame tooBig{};
    tooBig.payloadLen = 185U;
    EXPECT_TRUE(!mr::MeshCoreCodec::Encode(tooBig, wire).has_value());

    mr::MeshCoreFrame direct{};
    mr::MeshCoreDirectEnvelope env{};
    env.senderNode32 = 0x11111111U;
    env.recipientNode32 = 0x22222222U;
    env.packetId = 42U;
    env.flags = mr::MeshCoreDirectEnvelope::kFlagWantAck;
    const std::string_view cyr = "Привет, MeshCore!";
    env.textLen = static_cast<std::uint8_t>(cyr.size());
    std::memcpy(env.text.data(), cyr.data(), cyr.size());
    EXPECT_TRUE(mr::MeshCoreCodec::EncodeDirectEnvelope(env, direct).is_ok());
    const auto envDec = mr::MeshCoreCodec::DecodeDirectEnvelope(direct);
    EXPECT_TRUE(envDec.has_value() && envDec->WantAck() && envDec->TextView() == cyr);
    const auto len = mr::MeshCoreCodec::Encode(direct, wire);
    EXPECT_TRUE(len.has_value());
    std::uint8_t hops{};
    for (std::size_t i = 0; i < len.value_or(0); ++i)
        EXPECT_TRUE(!mr::MeshCoreCodec::DecodeDirectWire(std::span{wire}.first(i), hops));
    direct.payloadType = mr::MeshCorePayloadType::Ack;
    EXPECT_TRUE(!mr::MeshCoreCodec::DecodeDirectEnvelope(direct));
    direct.payloadLen = UINT8_MAX;
    EXPECT_TRUE(!mr::MeshCoreCodec::DecodeDirectEnvelope(direct));
}

void TestMeshtasticCodec() noexcept
{
    mr::MeshtasticPacket pkt{};
    pkt.toNode = 0x20000002U;
    pkt.fromNode = 0x10000001U;
    pkt.packetId = 0xCAFEBABEU;
    pkt.flags = mr::MeshtasticFlags{5U, true, true, 7U};
    pkt.channelHash = 0x33U;
    const std::string_view msg = "Проверка Meshtastic!";
    const auto msgSpan = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size()};
    EXPECT_TRUE(mr::MeshtasticCodec::SetPortPayload(pkt, mr::MeshtasticCodec::kPortTextMessage,
                                                    msgSpan, true)
                    .is_ok());

    std::array<std::uint8_t, mr::MeshtasticCodec::kMaxLoraFifoBytes> wire{};
    const auto enc = mr::MeshtasticCodec::Encode(pkt, wire);
    EXPECT_TRUE(enc.has_value() && *enc <= mr::MeshtasticCodec::kMaxLoraFifoBytes);
    const auto dec = mr::MeshtasticCodec::Decode(std::span<const std::uint8_t>{wire.data(), *enc});
    EXPECT_TRUE(dec.has_value());
    EXPECT_TRUE(dec->flags.hopLimit == 5U && dec->flags.hopStart == 7U);
    EXPECT_TRUE(dec->flags.wantAck && dec->flags.viaMqtt);
    std::uint8_t port = 0U;
    const auto body = mr::MeshtasticCodec::ExtractPortPayload(*dec, port);
    EXPECT_TRUE(body.has_value() && port == mr::MeshtasticCodec::kPortTextMessage);
    const std::string_view decodedText{reinterpret_cast<const char*>(body->data()), body->size()};
    EXPECT_TRUE(decodedText == msg);
    for (std::size_t i = 0; i < *enc; ++i)
        EXPECT_TRUE(!mr::MeshtasticCodec::Decode(std::span{wire}.first(i)));
    mr::MeshtasticPacket malformed{};
    malformed.payloadLen = UINT8_MAX;
    malformed.payload[0] = mr::MeshtasticCodec::kPortTextMessage;
    malformed.payload[1] = UINT8_MAX - 2U;
    EXPECT_TRUE(!mr::MeshtasticCodec::ExtractPortPayload(malformed, port));
    malformed.payloadLen = 3;
    malformed.payload[0] = mr::MeshtasticCodec::kPortRoutingAck;
    malformed.payload[1] = 1;
    EXPECT_TRUE(!mr::MeshtasticCodec::ExtractPortPayload(malformed, port));

    wire[4U] ^= 0x01U;
    EXPECT_TRUE(!mr::MeshtasticCodec::Decode(std::span<const std::uint8_t>{wire.data(), *enc}));

    mr::MeshtasticPacket full{};
    full.payloadLen = static_cast<std::uint8_t>(mr::MeshtasticCodec::kMaxPayloadBytes);
    EXPECT_TRUE(mr::MeshtasticCodec::Encode(full, wire).has_value());
    full.payloadLen = static_cast<std::uint8_t>(mr::MeshtasticCodec::kMaxPayloadBytes + 1U);
    EXPECT_TRUE(!mr::MeshtasticCodec::Encode(full, wire).has_value());
}

void TestDuplicateFilter() noexcept
{
    mr::DuplicateFilter filter{1000ULL};
    EXPECT_TRUE(filter.Observe(0x10U, 1U, 100ULL));
    EXPECT_TRUE(!filter.Observe(0x10U, 1U, 500ULL));
    EXPECT_TRUE(filter.DuplicatesDropped() == 1ULL);
    EXPECT_TRUE(filter.Observe(0x10U, 1U, 1100ULL));

    for (std::uint32_t i = 0U; i < mr::DuplicateFilter::kCapacity; ++i)
    {
        EXPECT_TRUE(filter.Observe(0x20U, 1000U + i, 2000ULL));
    }
    EXPECT_TRUE(filter.StoredCount() == mr::DuplicateFilter::kCapacity);
    EXPECT_TRUE(!filter.Contains(0x10U, 1U, 2000ULL));

    std::array<std::uint8_t, mr::DuplicateFilter::kMaxCheckpointBytes> ckpt{};
    std::array<std::uint8_t, mr::DuplicateFilter::kMaxSerializedPayloadBytes> scratch{};
    const auto saved = filter.SaveCheckpoint(ckpt, scratch);
    EXPECT_TRUE(saved.has_value());

    mr::DuplicateFilter restored{};
    EXPECT_TRUE(
        restored.RestoreCheckpoint(std::span<const std::uint8_t>{ckpt.data(), *saved}).is_ok());
    EXPECT_TRUE(restored.Contains(0x20U, 1000U, 2500ULL));
    EXPECT_TRUE(restored.DuplicatesDropped() == 1ULL);
    ckpt[*saved - 1U] ^= 0xFFU;
    EXPECT_TRUE(
        !restored.RestoreCheckpoint(std::span<const std::uint8_t>{ckpt.data(), *saved}).is_ok());
}

void TestNodeDirectoryAckTracker() noexcept
{
    mr::MeshNodeDirectory dir{};
    std::array<std::uint8_t, mr::kX25519PublicKeyBytes> keyA{};
    std::array<std::uint8_t, mr::kX25519PublicKeyBytes> keyB{};
    keyA[0] = 0x11U;
    keyB[0] = 0x22U;

    mr::NodeIdentity idA{};
    mr::NodeIdentity idB{};
    EXPECT_TRUE(mr::NodeIdentity::try_from_node_number_with_x25519(0xAAAA0001U, keyA, idA).is_ok());
    EXPECT_TRUE(mr::NodeIdentity::try_from_node_number_with_x25519(0xAAAA0001U, keyB, idB).is_ok());
    mr::NodeRecord recA{};
    recA.identity = idA;
    recA.is_favorite = true;
    recA.last_heard_utc.unix_seconds = 100;
    EXPECT_TRUE(recA.short_name.assign("ALFA"));
    EXPECT_TRUE(dir.Upsert(recA).has_value());

    mr::NodeRecord spoof{};
    spoof.identity = idB;
    spoof.last_heard_utc.unix_seconds = 200;
    const auto trust = dir.Upsert(spoof);
    EXPECT_TRUE(trust.has_value() && *trust == mr::KeyTrustState::KeyConflictAlert);
    const auto* found = dir.FindByNodeNumber32(mr::NodeNumber32{0xAAAA0001U});
    EXPECT_TRUE(found != nullptr && found->identity.x25519_encryption_public_key()[0] == 0x11U);

    mr::NodeRecord stale{};
    stale.identity = mr::NodeIdentity::from_node_number32(0xBBBB0002U);
    stale.last_heard_utc.unix_seconds = 50;
    EXPECT_TRUE(dir.Upsert(stale).has_value());
    EXPECT_TRUE(dir.PurgeStale(500, 100) == 1U);
    EXPECT_TRUE(dir.Count() == 1U && dir.FavoriteCount() == 1U);

    std::array<std::uint8_t, mr::MeshNodeDirectory::kMaxCheckpointBytes> ckpt{};
    std::array<std::uint8_t, mr::MeshNodeDirectory::kMaxSerializedPayloadBytes> scratch{};
    const auto saved = dir.SaveCheckpoint(ckpt, scratch);
    EXPECT_TRUE(saved.has_value());
    mr::MeshNodeDirectory restored{};
    EXPECT_TRUE(
        restored.RestoreCheckpoint(std::span<const std::uint8_t>{ckpt.data(), *saved}).is_ok());
    EXPECT_TRUE(restored.Count() == 1U && restored.KeyConflictCount() == 1U);

    mr::AckTracker ack{};
    EXPECT_TRUE(
        ack.Track(mr::PacketId{77U}, mr::MeshProtocolKind::MeshCore, idA, 1000ULL, 2U).is_ok());
    const auto rcpt = ack.Acknowledge(mr::PacketId{77U}, idA, -72, 28, 1250ULL);
    EXPECT_TRUE(rcpt.has_value() && rcpt->is_confirmed_delivered());
    EXPECT_TRUE(rcpt->round_trip_time_ms == 250U);

    EXPECT_TRUE(
        ack.Track(mr::PacketId{88U}, mr::MeshProtocolKind::Meshtastic, idA, 2000ULL, 2U).is_ok());
    mr::DeliveryReceipt out{};
    EXPECT_TRUE(ack.PollRetryOrExpire(2500ULL, out) == mr::AckPollAction::RetryDue);
    EXPECT_TRUE(ack.PollRetryOrExpire(3600ULL, out) == mr::AckPollAction::Exhausted);
    EXPECT_TRUE(out.stage == mr::DeliveryStage::MaxRetransmissionsExceeded);
}

void TestVirtualLoraPipe() noexcept
{
    svc::VirtualLoraPipe pipe{};
    const svc::LoraRfParams mcRf{869525000U, 250000U, 10U, 0x1424U};
    const svc::LoraRfParams mtRf{869525000U, 250000U, 11U, 0x2B24U};
    const auto epA = pipe.RegisterEndpoint(mcRf);
    const auto epB = pipe.RegisterEndpoint(mcRf);
    const auto epC = pipe.RegisterEndpoint(mtRf);
    EXPECT_TRUE(epA.has_value() && epB.has_value() && epC.has_value());

    const std::array<std::uint8_t, 5U> data{1U, 2U, 3U, 4U, 5U};
    EXPECT_TRUE(pipe.Transmit(*epA, mcRf, data).is_ok());
    svc::PipeRxFrame rx{};
    EXPECT_TRUE(pipe.Receive(*epB, rx).value() && rx.frameLen == 5U && !rx.crcError);
    EXPECT_TRUE(!pipe.Receive(*epC, rx).value());

    svc::PipeFaultConfig faults{};
    faults.dropNext = true;
    pipe.SetFaultConfig(faults);
    EXPECT_TRUE(pipe.Transmit(*epA, mcRf, data).is_ok());
    EXPECT_TRUE(!pipe.Receive(*epB, rx).value() && pipe.DroppedCount() == 1ULL);

    faults.dropNext = false;
    faults.crcErrorNext = true;
    pipe.SetFaultConfig(faults);
    EXPECT_TRUE(pipe.Transmit(*epA, mcRf, data).is_ok());
    EXPECT_TRUE(pipe.Receive(*epB, rx).value() && rx.crcError);

    std::array<std::uint8_t, svc::VirtualLoraPipe::kMaxUdpDatagramBytes> udp{};
    const auto enc = svc::VirtualLoraPipe::EncodeUdpDatagram(mcRf, data, -75, 24, false, udp);
    EXPECT_TRUE(enc.has_value());
    const auto dec =
        svc::VirtualLoraPipe::DecodeUdpDatagram(std::span<const std::uint8_t>{udp.data(), *enc});
    EXPECT_TRUE(dec.has_value() && dec->rf.Matches(mcRf) && dec->rssiDbm == -75);
}

void CheckReplayReceipts(svc::MeshDaemon& sender, svc::MeshDaemon& receiver) noexcept
{
    constexpr std::uint32_t id = 0x8000002AU;
    constexpr auto proto = mr::MeshProtocolKind::MeshCore;
    for (std::uint64_t now : {1031ULL, 1036ULL})
    {
        const auto tx =
            sender.QueueDirectTextForProtocol(proto, 0x20000002U, "repeat", true, 3, now, id);
        EXPECT_TRUE(tx && tx->raw() == id && sender.Pump(now).is_ok());
        EXPECT_TRUE(receiver.Pump(now + 1).is_ok());
        svc::MeshReceivedText msg{};
        EXPECT_TRUE(receiver.PopReceivedMessage(msg) == (now == 1031));
        EXPECT_TRUE(receiver.Pump(now + 2).is_ok() && sender.Pump(now + 3).is_ok());
        mr::DeliveryReceipt ack{};
        EXPECT_TRUE(sender.PopReceipt(ack) && ack.is_confirmed_delivered() &&
                    ack.packet_id.raw() == id);
    }
    const auto broadcast = sender.QueueDirectTextForProtocol(proto, mr::kBroadcastNodeNumber32,
                                                             "broadcast", false, 3, 1041, id + 1);
    mr::DeliveryReceipt sent{};
    EXPECT_TRUE(broadcast && !sender.PopReceipt(sent) && sender.Pump(1041).is_ok());
    EXPECT_TRUE(sender.PopReceipt(sent) && sent.stage == mr::DeliveryStage::TransmittedOverAir);
    svc::MeshReceivedText msg{};
    EXPECT_TRUE(receiver.Pump(1042).is_ok() && receiver.PopReceivedMessage(msg) && msg.broadcast);
}

void TestMeshDaemonEndToEnd() noexcept
{
    svc::MeshDaemon denied{};
    svc::MeshDaemonConfig badCfg{};
    badCfg.capabilityName = "cap:storage.read";
    EXPECT_TRUE(denied.Init(badCfg).code() == fnd::StatusCode::CapabilityMissing);

    svc::VirtualLoraPipe pipe{};
    svc::MeshDaemon nodeA{};
    svc::MeshDaemon nodeB{};
    const svc::MeshDaemonConfig cfgA{0x10000001U,
                                     "NODA",
                                     "Узел Альфа",
                                     svc::MeshDaemon::kCapMeshRadioRaw,
                                     svc::MeshDaemon::kRequiredCapability,
                                     mr::MeshProtocolKind::MeshCore,
                                     mr::RadioRegionCode::Eu868,
                                     mr::ModemPresetKind::MeshCoreStandard};
    svc::MeshDaemonConfig cfgB = cfgA;
    cfgB.localNodeNum = 0x20000002U;
    cfgB.shortName = "NODB";
    cfgB.longName = "Узел Бета";
    EXPECT_TRUE(nodeA.Init(cfgA).is_ok() && nodeB.Init(cfgB).is_ok());
    EXPECT_TRUE(nodeA.AttachPipe(pipe).is_ok() && nodeB.AttachPipe(pipe).is_ok());

    const std::string_view mcMsg = "Привет, мир MeshCore!";
    const auto mcId = nodeA.QueueDirectText(0x20000002U, mcMsg, true, 3U, 1000ULL);
    EXPECT_TRUE(mcId.has_value());
    EXPECT_TRUE(nodeA.Pump(1000ULL).is_ok());
    EXPECT_TRUE(nodeB.Pump(1010ULL).is_ok());
    svc::MeshReceivedText rx{};
    EXPECT_TRUE(nodeB.PopReceivedMessage(rx) && rx.utf8Text.view() == mcMsg);
    EXPECT_TRUE(nodeB.Pump(1020ULL).is_ok());
    EXPECT_TRUE(nodeA.Pump(1030ULL).is_ok());
    mr::DeliveryReceipt rcpt{};
    EXPECT_TRUE(nodeA.PopReceipt(rcpt) && rcpt.is_confirmed_delivered());

    CheckReplayReceipts(nodeA, nodeB);
    const auto parkedId = nodeA.QueueDirectTextForProtocol(
        mr::MeshProtocolKind::Meshtastic, 0x20000002U, "Отложено для MT", false, 3U, 1050ULL);
    EXPECT_TRUE(parkedId.has_value() && nodeA.Telemetry(1050ULL).parkedTxCount == 1U);

    const auto swA =
        nodeA.HotSwitch(mr::MeshProtocolKind::Meshtastic, mr::RadioRegionCode::Eu868,
                        mr::ModemPresetKind::LongFast, fnd::MonotonicTime{1100ULL * 1000000ULL});
    const auto swB =
        nodeB.HotSwitch(mr::MeshProtocolKind::Meshtastic, mr::RadioRegionCode::Eu868,
                        mr::ModemPresetKind::LongFast, fnd::MonotonicTime{1100ULL * 1000000ULL});
    EXPECT_TRUE(swA.has_value() && swA->met_realtime_budget() && swB.has_value());
    EXPECT_TRUE(nodeA.ActiveProtocol() == mr::MeshProtocolKind::Meshtastic);
    EXPECT_TRUE(nodeA.Telemetry(1100ULL).queuedTxCount == 1U);
    EXPECT_TRUE(nodeA.Pump(1110ULL).is_ok() && nodeB.Pump(1120ULL).is_ok());
    EXPECT_TRUE(nodeB.PopReceivedMessage(rx) && rx.utf8Text.view() == "Отложено для MT");

    const std::string_view mtMsg = "Проверка связи Meshtastic!";
    const auto mtId = nodeA.QueueDirectText(0x20000002U, mtMsg, true, 3U, 1200ULL);
    EXPECT_TRUE(mtId.has_value());
    EXPECT_TRUE(nodeA.Pump(1200ULL).is_ok() && nodeB.Pump(1210ULL).is_ok());
    EXPECT_TRUE(nodeB.PopReceivedMessage(rx) && rx.utf8Text.view() == mtMsg);
    EXPECT_TRUE(nodeB.Pump(1220ULL).is_ok() && nodeA.Pump(1230ULL).is_ok());
    EXPECT_TRUE(nodeA.PopReceipt(rcpt) && rcpt.is_confirmed_delivered());
}

void TestMeshDaemonCadPersistence() noexcept
{
    svc::VirtualLoraPipe pipe{};
    svc::MeshDaemon nodeA{};
    const svc::MeshDaemonConfig cfgA{0x10000001U,
                                     "NODA",
                                     "Узел Альфа",
                                     svc::MeshDaemon::kCapMeshRadioRaw,
                                     svc::MeshDaemon::kRequiredCapability,
                                     mr::MeshProtocolKind::MeshCore,
                                     mr::RadioRegionCode::Eu868,
                                     mr::ModemPresetKind::MeshCoreStandard};
    EXPECT_TRUE(nodeA.Init(cfgA).is_ok() && nodeA.AttachPipe(pipe).is_ok());
    EXPECT_TRUE(nodeA
                    .HotSwitch(mr::MeshProtocolKind::Meshtastic, mr::RadioRegionCode::Eu868,
                               mr::ModemPresetKind::LongFast,
                               fnd::MonotonicTime{1100ULL * 1000000ULL})
                    .has_value());

    svc::PipeFaultConfig busy{};
    busy.forceChannelBusy = true;
    pipe.SetFaultConfig(busy);
    EXPECT_TRUE(nodeA.QueueDirectText(0x20000002U, "CAD test", false, 3U, 1300ULL).has_value());
    EXPECT_TRUE(nodeA.Pump(1300ULL).is_ok());
    EXPECT_TRUE(nodeA.Telemetry(1300ULL).cadBackoffCount == 1ULL);
    pipe.SetFaultConfig(svc::PipeFaultConfig{});

    std::array<std::uint8_t, svc::MeshStackPersister::kMaxCheckpointBytes> ckpt{};
    std::array<std::uint8_t, svc::MeshStackPersister::kMaxSerializedPayloadBytes> scratch{};
    const auto saved = nodeA.SaveStackState(ckpt, scratch);
    EXPECT_TRUE(saved.has_value());
    svc::MeshDaemon restarted{};
    EXPECT_TRUE(restarted.Init(cfgA).is_ok());
    EXPECT_TRUE(
        restarted.LoadStackState(std::span<const std::uint8_t>{ckpt.data(), *saved}).is_ok());
    EXPECT_TRUE(restarted.ActiveProtocol() == mr::MeshProtocolKind::Meshtastic);
    EXPECT_TRUE(restarted.Telemetry(1400ULL).switchCount == 1U);
    ckpt[*saved - 1U] ^= 0x55U;
    EXPECT_TRUE(
        !restarted.LoadStackState(std::span<const std::uint8_t>{ckpt.data(), *saved}).is_ok());
}

} // namespace

int main()
{
    TestMeshCoreCodec();
    TestMeshtasticCodec();
    TestDuplicateFilter();
    TestNodeDirectoryAckTracker();
    TestVirtualLoraPipe();
    TestMeshDaemonEndToEnd();
    TestMeshDaemonCadPersistence();
    if (g_failures == 0)
    {
        std::printf("PASS: TestMeshDaemon (all checks green)\n");
        return 0;
    }
    std::printf("FAIL: TestMeshDaemon (%d failures)\n", g_failures);
    return 1;
}
