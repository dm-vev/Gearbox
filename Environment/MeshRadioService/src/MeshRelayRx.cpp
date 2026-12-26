/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   MeshRelayRx.cpp
 *
 * Incoming LoRa wire decryption, deduplication, multi-hop relay, and GPS coordinate dispatch.
 */

#include "gbx/Environment/MeshRadioService/MeshRelayEngine.hpp"

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::environment::mesh_radio_service
{
namespace mr = api::mesh_radio;
namespace fnd = foundation;

fnd::Expected<MeshRelayResult>
MeshRelayEngine::HandleMeshtasticWire(std::span<const std::uint8_t> wireBytes, std::int16_t rssiDbm,
                                      std::int8_t snrQuarterDb, std::uint64_t nowMs,
                                      std::span<std::uint8_t> outRelayWire) noexcept
{
    const auto pktRes = mr::MeshtasticCodec::Decode(wireBytes);
    if (!pktRes.has_value())
    {
        return fnd::unexpected(pktRes.error());
    }
    mr::MeshtasticPacket pkt = *pktRes;
    MeshRelayResult res{};
    res.senderNode32 = pkt.fromNode;
    res.packetId = pkt.packetId;
    if (!m_meshtasticDedup.Observe(pkt.fromNode, pkt.packetId, nowMs))
    {
        res.duplicateDropped = true;
        return res;
    }

    const std::uint8_t hops =
        (pkt.flags.hopStart >= pkt.flags.hopLimit)
            ? static_cast<std::uint8_t>(pkt.flags.hopStart - pkt.flags.hopLimit)
            : 0U;
    bool decrypted = false;
    std::array<std::uint8_t, mr::MeshtasticPacket::kMaxPayloadBytes> plain{};
    for (const auto& ch : m_channels)
    {
        if (!ch.active || ch.channelHash != pkt.channelHash)
        {
            continue;
        }
        if (!mr::MeshChannelCrypto::TransformMeshtasticPayload(ch.PskSpan(), pkt.packetId,
                                                               pkt.fromNode, pkt.PayloadSpan(),
                                                               {plain.data(), pkt.payloadLen})
                 .is_ok())
        {
            continue;
        }
        const auto proto = mr::MeshtasticProtoCodec::DecodeData({plain.data(), pkt.payloadLen});
        if (!proto.has_value() || proto->portNum == mr::MeshtasticPortNum::UnknownApp)
        {
            continue;
        }
        decrypted = true;
        res.acceptedForLocal = true;
        if (proto->portNum == mr::MeshtasticPortNum::TextMessageApp)
        {
            static_cast<void>(res.decodedText.assign(std::string_view{
                reinterpret_cast<const char*>(proto->payload.data()), proto->payloadLen}));
            UpdateNodeTelemetry(pkt.fromNode, mr::MeshProtocolKind::Meshtastic, hops, rssiDbm,
                                snrQuarterDb, nowMs, nullptr);
        }
        else if (proto->portNum == mr::MeshtasticPortNum::PositionApp)
        {
            if (const auto pos = mr::MeshtasticProtoCodec::DecodePosition(proto->PayloadSpan());
                pos.has_value())
            {
                UpdateNodeTelemetry(pkt.fromNode, mr::MeshProtocolKind::Meshtastic, hops, rssiDbm,
                                    snrQuarterDb, nowMs, &(*pos));
                PushGpsEvent(MeshGpsCoordinateEvent{
                    mr::MeshProtocolKind::Meshtastic, pkt.fromNode, pos->latitudeI, pos->longitudeI,
                    pos->altitudeMeters, rssiDbm, snrQuarterDb, hops, nowMs});
                res.positionPublished = true;
            }
        }
        break;
    }
    res.decryptFailed = !decrypted;

    if (m_relayEnabled && pkt.flags.hopLimit > 0U && pkt.toNode != m_localNodeNum &&
        pkt.fromNode != m_localNodeNum && !outRelayWire.empty())
    {
        pkt.flags.hopLimit = static_cast<std::uint8_t>(pkt.flags.hopLimit - 1U);
        pkt.relayNode = static_cast<std::uint8_t>(m_localNodeNum & 0xFFU);
        if (const auto enc = mr::MeshtasticCodec::Encode(pkt, outRelayWire); enc.has_value())
        {
            res.shouldRelay = true;
            res.relayWireBytes = *enc;
            ++m_relayedCount;
        }
    }
    return res;
}

fnd::Expected<MeshRelayResult>
MeshRelayEngine::HandleMeshCoreWire(std::span<const std::uint8_t> wireBytes, std::int16_t rssiDbm,
                                    std::int8_t snrQuarterDb, std::uint64_t nowMs,
                                    std::span<std::uint8_t> outRelayWire) noexcept
{
    const auto frameRes = mr::MeshCoreCodec::Decode(wireBytes);
    if (!frameRes.has_value())
    {
        return fnd::unexpected(frameRes.error());
    }
    mr::MeshCoreFrame frame = *frameRes;
    if (frame.payloadLen < 8U + mr::MeshChannelCrypto::kMeshCoreMacBytes)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    const std::uint32_t sender = fnd::read_little_endian_u32(frame.payload.data());
    const std::uint32_t pktId = fnd::read_little_endian_u32(frame.payload.data() + 4U);
    MeshRelayResult res{};
    res.senderNode32 = sender;
    res.packetId = pktId;
    if (!m_meshCoreDedup.Observe(sender, pktId, nowMs))
    {
        res.duplicateDropped = true;
        return res;
    }

    const std::span<const std::uint8_t> cipherSpan{frame.payload.data() + 8U,
                                                   frame.payloadLen - 8U};
    std::array<std::uint8_t, mr::MeshCoreFrame::kMaxPayloadBytes> plain{};
    bool opened = false;
    for (const auto& ch : m_channels)
    {
        if (!ch.active || ch.pskLen != 32U)
        {
            continue;
        }
        const auto dec = mr::MeshChannelCrypto::OpenMeshCorePayload(
            std::span<const std::uint8_t, 32U>{ch.psk}, sender, pktId, cipherSpan, plain);
        if (dec.has_value())
        {
            opened = true;
            res.acceptedForLocal = true;
            static_cast<void>(res.decodedText.assign(
                std::string_view{reinterpret_cast<const char*>(plain.data()), *dec}));
            UpdateNodeTelemetry(sender, mr::MeshProtocolKind::MeshCore, frame.pathLen, rssiDbm,
                                snrQuarterDb, nowMs, nullptr);
            break;
        }
    }
    res.decryptFailed = !opened;

    const auto localHopHash =
        static_cast<std::uint8_t>((m_localNodeNum ^ (m_localNodeNum >> 8U)) & 0xFFU);
    bool alreadyInPath = false;
    for (std::uint8_t i = 0U; i < frame.pathLen; ++i)
    {
        if (frame.pathHashes[i] == localHopHash)
        {
            alreadyInPath = true;
        }
    }
    if (m_relayEnabled && frame.routeType == mr::MeshCoreRouteType::Flood && !alreadyInPath &&
        sender != m_localNodeNum && frame.pathLen < mr::MeshCoreFrame::kMaxPathHops &&
        !outRelayWire.empty())
    {
        if (mr::MeshCoreCodec::AppendPathHop(frame, localHopHash).is_ok())
        {
            if (const auto enc = mr::MeshCoreCodec::Encode(frame, outRelayWire); enc.has_value())
            {
                res.shouldRelay = true;
                res.relayWireBytes = *enc;
                ++m_relayedCount;
            }
        }
    }
    return res;
}

fnd::Expected<MeshRelayResult>
MeshRelayEngine::ProcessIncomingWire(std::span<const std::uint8_t> wireBytes, std::int16_t rssiDbm,
                                     std::int8_t snrQuarterDb, std::uint64_t nowMs,
                                     std::span<std::uint8_t> outRelayWire) noexcept
{
    return (m_activeProtocol == mr::MeshProtocolKind::Meshtastic)
               ? HandleMeshtasticWire(wireBytes, rssiDbm, snrQuarterDb, nowMs, outRelayWire)
               : HandleMeshCoreWire(wireBytes, rssiDbm, snrQuarterDb, nowMs, outRelayWire);
}

} // namespace gbx::environment::mesh_radio_service
