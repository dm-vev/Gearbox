/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   MeshRelayEngine.cpp
 *
 * Encrypted MeshCore and Meshtastic TX/RX coordinator, relay flooder, and protocol switcher.
 */

#include "gbx/Environment/MeshRadioService/MeshRelayEngine.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::environment::mesh_radio_service
{
namespace mr = api::mesh_radio;
namespace fnd = foundation;

MeshRelayEngine::MeshRelayEngine(std::uint32_t localNodeNum) noexcept
    : m_localNodeNum(localNodeNum)
{
}

fnd::Status MeshRelayEngine::SetLocalNode(std::uint32_t localNodeNum) noexcept
{
    if (localNodeNum == 0U || localNodeNum == mr::kBroadcastNodeNumber32)
    {
        return fnd::StatusCode::InvalidArgument;
    }
    m_localNodeNum = localNodeNum;
    return fnd::StatusCode::Ok;
}

fnd::Status MeshRelayEngine::ConfigureChannel(std::size_t slotIndex, std::string_view name,
                                              std::span<const std::uint8_t> rawPsk) noexcept
{
    if (slotIndex >= kMaxChannels || name.empty() || rawPsk.size() > 32U)
    {
        return fnd::StatusCode::InvalidArgument;
    }
    std::array<std::uint8_t, 32U> expanded{};
    const auto expLen = mr::MeshChannelCrypto::ExpandMeshtasticPsk(rawPsk, expanded);
    if (!expLen.has_value())
    {
        return expLen.error();
    }
    MeshChannelSlot& slot = m_channels[slotIndex];
    slot = MeshChannelSlot{};
    if (!slot.name.assign(name))
    {
        return fnd::StatusCode::BufferTooSmall;
    }
    slot.pskLen = static_cast<std::uint8_t>(rawPsk.size());
    if (!rawPsk.empty())
    {
        std::memcpy(slot.psk.data(), rawPsk.data(), rawPsk.size());
    }
    slot.channelHash = mr::MeshChannelCrypto::ComputeMeshtasticChannelHash(
        name, std::span<const std::uint8_t>{expanded.data(), *expLen});
    slot.active = true;
    return fnd::StatusCode::Ok;
}

fnd::Status MeshRelayEngine::HotSwitchProtocol(mr::MeshProtocolKind nextProtocol) noexcept
{
    if (nextProtocol != m_activeProtocol)
    {
        m_activeProtocol = nextProtocol;
        ++m_hotSwitchCount;
    }
    return fnd::StatusCode::Ok;
}

void MeshRelayEngine::PushGpsEvent(const MeshGpsCoordinateEvent& ev) noexcept
{
    if (m_gpsCount >= kMaxGpsEvents)
    {
        m_gpsHead = (m_gpsHead + 1U) % kMaxGpsEvents;
        --m_gpsCount;
    }
    m_gpsRing[(m_gpsHead + m_gpsCount) % kMaxGpsEvents] = ev;
    ++m_gpsCount;
}

bool MeshRelayEngine::PopGpsEvent(MeshGpsCoordinateEvent& outEvent) noexcept
{
    if (m_gpsCount == 0U)
    {
        return false;
    }
    outEvent = m_gpsRing[m_gpsHead];
    m_gpsHead = (m_gpsHead + 1U) % kMaxGpsEvents;
    --m_gpsCount;
    return true;
}

void MeshRelayEngine::UpdateNodeTelemetry(std::uint32_t senderNode, mr::MeshProtocolKind proto,
                                          std::uint8_t hopsAway, std::int16_t rssiDbm,
                                          std::int8_t snrQuarterDb, std::uint64_t nowMs,
                                          const mr::MeshtasticPositionProto* pos) noexcept
{
    mr::NodeRecord rec{};
    rec.identity = mr::NodeIdentity::from_node_number32(senderNode);
    rec.protocol = proto;
    rec.hops_away = hopsAway;
    rec.last_heard_utc = api::system::UtcTimestamp{static_cast<std::int64_t>(nowMs / 1000ULL)};
    rec.last_rssi_dbm = rssiDbm;
    rec.last_snr_quarter_db = snrQuarterDb;
    if (pos != nullptr && (pos->latitudeI != 0 || pos->longitudeI != 0))
    {
        mr::NodeKnownPosition kp{};
        kp.latitude_e7 = pos->latitudeI;
        kp.longitude_e7 = pos->longitudeI;
        kp.altitude_mm = pos->altitudeMeters * 1000;
        kp.fix_timestamp_utc = rec.last_heard_utc;
        rec.last_known_position.emplace(kp);
    }
    static_cast<void>(m_nodeDir.Upsert(rec));
}

fnd::Expected<std::size_t> MeshRelayEngine::EncodeMeshtasticText(
    std::size_t channelSlot, std::uint32_t toNode, std::uint32_t packetId, std::uint8_t hopLimit,
    bool wantAck, std::string_view text, std::span<std::uint8_t> outWire) const noexcept
{
    if (channelSlot >= kMaxChannels || !m_channels[channelSlot].active ||
        text.size() > mr::MeshtasticDataProto::kMaxPayloadBytes)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidArgument});
    }
    mr::MeshtasticDataProto data{};
    data.portNum = mr::MeshtasticPortNum::TextMessageApp;
    data.payloadLen = static_cast<std::uint8_t>(text.size());
    std::memcpy(data.payload.data(), text.data(), text.size());

    std::array<std::uint8_t, mr::MeshtasticPacket::kMaxPayloadBytes> plain{};
    const auto pLen = mr::MeshtasticProtoCodec::EncodeData(data, plain);
    if (!pLen.has_value())
    {
        return fnd::unexpected(pLen.error());
    }
    mr::MeshtasticPacket pkt{};
    pkt.toNode = toNode;
    pkt.fromNode = m_localNodeNum;
    pkt.packetId = packetId;
    pkt.flags = mr::MeshtasticFlags{hopLimit, wantAck, false, hopLimit};
    pkt.channelHash = m_channels[channelSlot].channelHash;
    pkt.payloadLen = static_cast<std::uint8_t>(*pLen);
    if (const auto st = mr::MeshChannelCrypto::TransformMeshtasticPayload(
            m_channels[channelSlot].PskSpan(), packetId, m_localNodeNum, {plain.data(), *pLen},
            {pkt.payload.data(), *pLen});
        !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    return mr::MeshtasticCodec::Encode(pkt, outWire);
}

fnd::Expected<std::size_t> MeshRelayEngine::EncodeMeshtasticPosition(
    std::size_t channelSlot, std::uint32_t packetId, std::uint8_t hopLimit,
    const mr::MeshtasticPositionProto& pos, std::span<std::uint8_t> outWire) const noexcept
{
    if (channelSlot >= kMaxChannels || !m_channels[channelSlot].active)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidArgument});
    }
    std::array<std::uint8_t, 64U> posBuf{};
    const auto posLen = mr::MeshtasticProtoCodec::EncodePosition(pos, posBuf);
    if (!posLen.has_value())
    {
        return fnd::unexpected(posLen.error());
    }
    mr::MeshtasticDataProto data{};
    data.portNum = mr::MeshtasticPortNum::PositionApp;
    data.payloadLen = static_cast<std::uint8_t>(*posLen);
    std::memcpy(data.payload.data(), posBuf.data(), *posLen);

    std::array<std::uint8_t, mr::MeshtasticPacket::kMaxPayloadBytes> plain{};
    const auto pLen = mr::MeshtasticProtoCodec::EncodeData(data, plain);
    if (!pLen.has_value())
    {
        return fnd::unexpected(pLen.error());
    }
    mr::MeshtasticPacket pkt{};
    pkt.toNode = mr::kBroadcastNodeNumber32;
    pkt.fromNode = m_localNodeNum;
    pkt.packetId = packetId;
    pkt.flags = mr::MeshtasticFlags{hopLimit, false, false, hopLimit};
    pkt.channelHash = m_channels[channelSlot].channelHash;
    pkt.payloadLen = static_cast<std::uint8_t>(*pLen);
    if (const auto st = mr::MeshChannelCrypto::TransformMeshtasticPayload(
            m_channels[channelSlot].PskSpan(), packetId, m_localNodeNum, {plain.data(), *pLen},
            {pkt.payload.data(), *pLen});
        !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    return mr::MeshtasticCodec::Encode(pkt, outWire);
}

fnd::Expected<std::size_t>
MeshRelayEngine::EncodeMeshCoreEncrypted(std::size_t channelSlot, std::uint32_t packetId,
                                         std::string_view text, bool floodRoute,
                                         std::span<std::uint8_t> outWire) const noexcept
{
    if (channelSlot >= kMaxChannels || !m_channels[channelSlot].active ||
        m_channels[channelSlot].pskLen != 32U || text.size() > 160U)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidArgument});
    }
    mr::MeshCoreFrame frame{};
    frame.routeType = floodRoute ? mr::MeshCoreRouteType::Flood : mr::MeshCoreRouteType::Direct;
    frame.payloadType = mr::MeshCorePayloadType::GroupText;
    fnd::write_little_endian_u32(frame.payload.data() + 0U, m_localNodeNum);
    fnd::write_little_endian_u32(frame.payload.data() + 4U, packetId);
    const auto sealed = mr::MeshChannelCrypto::SealMeshCorePayload(
        std::span<const std::uint8_t, 32U>{m_channels[channelSlot].psk}, m_localNodeNum, packetId,
        {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()},
        {frame.payload.data() + 8U, frame.payload.size() - 8U});
    if (!sealed.has_value())
    {
        return fnd::unexpected(sealed.error());
    }
    frame.payloadLen = static_cast<std::uint8_t>(8U + *sealed);
    return mr::MeshCoreCodec::Encode(frame, outWire);
}

} // namespace gbx::environment::mesh_radio_service
