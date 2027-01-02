/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   MeshDaemonRx.cpp
 *
 * Inbound MeshCore/Meshtastic frame decoding, duplicate suppression, node
 * directory updates, ACK receipt handling, and Pump() orchestration.
 */
#include "gbx/Environment/MeshRadioService/MeshDaemon.hpp"

#include "gbx/Api/MeshRadio/MeshCoreCodec.hpp"
#include "gbx/Api/MeshRadio/MeshtasticCodec.hpp"

namespace gbx::environment::mesh_radio_service
{
namespace mr = api::mesh_radio;
namespace fnd = foundation;

void MeshDaemon::AcceptIncomingText(mr::MeshProtocolKind proto, std::uint32_t sender,
                                    std::uint32_t pktId, std::string_view text, bool wantAck,
                                    bool broadcast, const PipeRxFrame& frame, std::uint8_t hops,
                                    std::uint64_t nowMs) noexcept
{
    auto& dedup = (proto == mr::MeshProtocolKind::MeshCore) ? m_meshCoreDedup : m_meshtasticDedup;
    if (!dedup.Observe(sender, pktId, nowMs))
    {
        ++m_duplicatesDropped;
        return;
    }
    mr::NodeRecord rec{};
    rec.identity = mr::NodeIdentity::from_node_number32(sender);
    rec.protocol = proto;
    rec.hops_away = hops;
    rec.last_heard_utc = api::system::UtcTimestamp{static_cast<std::int64_t>(nowMs / 1000ULL)};
    rec.last_rssi_dbm = frame.rssiDbm;
    rec.last_snr_quarter_db = frame.snrQuarterDb;
    MeshReceivedText msg{proto, pktId,   sender, broadcast, frame.rssiDbm, frame.snrQuarterDb,
                         hops,  wantAck, {}};
    if (!msg.utf8Text.assign(text))
    {
        return;
    }
    static_cast<void>(m_nodeDirectory.Upsert(rec));
    PushRing(m_inbox, m_inboxHead, m_inboxCount, msg);
    ++m_rxFramesAccepted;
    // Queue an immediate ACK only for unicast frames requesting confirmation.
    if (wantAck && m_txCount < kMaxTxQueue)
    {
        m_txQueue[m_txCount++] = MeshQueuedTx{proto, pktId, sender, 3U, false, true, 0U, nowMs, {}};
    }
}

void MeshDaemon::HandleMeshCoreRx(const PipeRxFrame& frame, std::uint64_t nowMs) noexcept
{
    std::uint8_t hops = 0U;
    const auto env = mr::MeshCoreCodec::DecodeDirectWire(frame.DataSpan(), hops);
    if (!env.has_value())
    {
        ++m_rxCrcErrors;
        return;
    }
    const bool broadcast = env->recipientNode32 == mr::kBroadcastNodeNumber32;
    if (env->recipientNode32 != m_localNodeNum && (!broadcast || env->IsAck()))
    {
        return;
    }
    if (!env->IsAck())
    {
        AcceptIncomingText(mr::MeshProtocolKind::MeshCore, env->senderNode32, env->packetId,
                           env->TextView(), env->WantAck() && !broadcast, broadcast, frame, hops,
                           nowMs);
        return;
    }
    if (const auto rcpt = m_ackTracker.Acknowledge(
            mr::PacketId{env->packetId}, mr::NodeIdentity::from_node_number32(env->senderNode32),
            frame.rssiDbm, frame.snrQuarterDb, nowMs);
        rcpt.has_value())
    {
        PushRing(m_receipts, m_receiptHead, m_receiptCount, *rcpt);
    }
}

void MeshDaemon::HandleMeshtasticRx(const PipeRxFrame& frame, std::uint64_t nowMs) noexcept
{
    mr::MeshtasticPacket pkt{};
    std::uint8_t port = 0U;
    std::uint8_t hops = 0U;
    const auto body = mr::MeshtasticCodec::DecodePortWire(frame.DataSpan(), pkt, port, hops);
    if (!body.has_value())
    {
        ++m_rxCrcErrors;
        return;
    }
    if (pkt.toNode != m_localNodeNum && pkt.toNode != mr::kBroadcastNodeNumber32)
    {
        return;
    }
    if (port == mr::MeshtasticCodec::kPortRoutingAck && pkt.toNode == m_localNodeNum)
    {
        if (const auto rcpt = m_ackTracker.Acknowledge(
                mr::PacketId{pkt.packetId}, mr::NodeIdentity::from_node_number32(pkt.fromNode),
                frame.rssiDbm, frame.snrQuarterDb, nowMs);
            rcpt.has_value())
        {
            PushRing(m_receipts, m_receiptHead, m_receiptCount, *rcpt);
        }
    }
    else if (port == mr::MeshtasticCodec::kPortTextMessage)
    {
        AcceptIncomingText(mr::MeshProtocolKind::Meshtastic, pkt.fromNode, pkt.packetId,
                           {reinterpret_cast<const char*>(body->data()), body->size()},
                           pkt.flags.wantAck && pkt.toNode == m_localNodeNum,
                           pkt.toNode == mr::kBroadcastNodeNumber32, frame, hops, nowMs);
    }
}

void MeshDaemon::ProcessRxQueue(std::uint64_t nowMs) noexcept
{
    for (PipeRxFrame frame{}; m_pipe != nullptr;)
    {
        const auto has = m_pipe->Receive(m_pipeEndpointId, frame);
        if (!has.has_value() || !*has)
        {
            break;
        }
        // Skip corrupted frames without invoking protocol decoders.
        if (frame.crcError)
        {
            ++m_rxCrcErrors;
            continue;
        }
        (ActiveProtocol() == mr::MeshProtocolKind::MeshCore) ? HandleMeshCoreRx(frame, nowMs)
                                                             : HandleMeshtasticRx(frame, nowMs);
    }
}

fnd::Status MeshDaemon::Pump(std::uint64_t nowMs, MeshTxSink sink) noexcept
{
    if (const auto st = CheckCapability(); !st.is_ok())
    {
        return st;
    }
    mr::DeliveryReceipt rcpt{};
    for (std::size_t k = 0U; k < mr::AckTracker::kCapacity; ++k)
    {
        const auto act = m_ackTracker.PollRetryOrExpire(nowMs, rcpt);
        if (act == mr::AckPollAction::None)
        {
            break;
        }
        if (act == mr::AckPollAction::Exhausted)
        {
            PushRing(m_receipts, m_receiptHead, m_receiptCount, rcpt);
        }
    }
    const auto txSt = ProcessNextTx(nowMs, sink);
    ProcessRxQueue(nowMs);
    return txSt;
}

} // namespace gbx::environment::mesh_radio_service
