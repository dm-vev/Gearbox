/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   MeshChatController.cpp — Dual-stack MeshCore/Meshtastic threads & checkpoints.
 */
#include "gbx/Applications/MeshCommunicator/MeshChatController.hpp"

#include <bit>
#include <cstring>
#include <type_traits>

#include "gbx/Api/MeshRadio/RadioRegion.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::apps::mesh_communicator
{
namespace fnd = foundation;
namespace mr = api::mesh_radio;

namespace
{
static_assert(std::endian::native == std::endian::little);

template <std::size_t Cap> void CopyUtf8(fnd::StaticString<Cap>& dst, std::string_view src) noexcept
{
    if (!dst.assign(src.substr(0U, fnd::utf8::safe_prefix_length(src, Cap))))
    {
        dst.clear();
    }
}

[[nodiscard]] bool IsProto(std::uint8_t raw) noexcept
{
    return raw <= static_cast<std::uint8_t>(mr::MeshProtocolKind::Meshtastic);
}

template <std::size_t Cap>
void PackStr(const fnd::StaticString<Cap>& src, std::uint16_t& len,
             std::array<char, Cap>& dst) noexcept
{
    len = static_cast<std::uint16_t>(src.size());
    std::memcpy(dst.data(), src.view().data(), len);
}

template <std::size_t Cap>
[[nodiscard]] bool UnpackStr(std::uint16_t len, const std::array<char, Cap>& src,
                             fnd::StaticString<Cap>& dst) noexcept
{
    return len <= Cap && dst.assign(std::string_view{src.data(), len});
}

template <typename Pod> [[nodiscard]] bool PutPod(fnd::BinaryWriter& w, const Pod& p) noexcept
{
    static_assert(std::is_trivially_copyable_v<Pod>);
    std::array<std::uint8_t, sizeof(Pod)> b{};
    std::memcpy(b.data(), &p, sizeof(Pod));
    return w.WriteBytes(b).is_ok();
}

template <typename Pod> [[nodiscard]] bool GetPod(fnd::BinaryReader& r, Pod& p) noexcept
{
    static_assert(std::is_trivially_copyable_v<Pod>);
    std::array<std::uint8_t, sizeof(Pod)> b{};
    if (!r.ReadBytes(b).is_ok())
    {
        return false;
    }
    std::memcpy(&p, b.data(), sizeof(Pod));
    return true;
}

struct WireHeader
{
    std::uint32_t localId{}, switches{}, nextPkt{}, targetNode{}, roundTripMs{}, dirBytes{};
    std::uint8_t proto{}, filter{}, selected{}, threadCount{}, traceFlags{}, traceProto{};
    std::int8_t destSnr{};
    std::uint8_t outHops{}, retHops{};
};

struct WireThread
{
    std::uint64_t lastActivityMs{};
    std::uint32_t peerNode32{};
    std::uint16_t unreadCount{}, titleLen{}, previewLen{}, draftLen{};
    std::uint8_t protocol{}, parked{};
    std::array<char, MeshThreadRecord::kMaxTitleBytes> title{};
    std::array<char, MeshThreadRecord::kMaxPreviewBytes> preview{};
    std::array<char, MeshThreadRecord::kMaxDraftBytes> draft{};
};
} // namespace

fnd::Status MeshChatController::UpsertThread(std::uint32_t peer, mr::MeshProtocolKind proto,
                                             std::string_view titleUtf8) noexcept
{
    if (peer == 0U || !mr::MeshCoreCodec::IsValidUtf8(titleUtf8))
    {
        return fnd::StatusCode::InvalidArgument;
    }
    std::size_t idx = FindThreadIndex(peer, proto);
    if (idx == kMaxThreads)
    {
        if (m_threadCount >= kMaxThreads)
        {
            return fnd::StatusCode::QueueFull;
        }
        idx = m_threadCount++;
        m_threads[idx] = MeshThreadRecord{peer, proto, {}, {}, {}, 0U, proto != m_activeProtocol};
    }
    if (!titleUtf8.empty())
    {
        CopyUtf8(m_threads[idx].title, titleUtf8);
    }
    return fnd::Status::ok();
}

fnd::Expected<WireComposeResult>
MeshChatController::ComposeWireMessage(std::string_view text, std::span<std::uint8_t> outWire,
                                       std::uint64_t nowMs) noexcept
{
    if (m_selectedThread >= m_threadCount)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidState});
    }
    MeshThreadRecord& th = m_threads[m_selectedThread];
    if (th.protocol != m_activeProtocol)
    {
        return fnd::unexpected(mr::make_mesh_radio_status(mr::MeshRadioError::ProtocolMismatch));
    }
    if (text.empty())
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidArgument});
    }
    if (const auto st = ValidateText(th.protocol, text); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    const auto raw = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
    const auto enc =
        (th.protocol == mr::MeshProtocolKind::MeshCore)
            ? mr::MeshCoreCodec::EncodeDirectWire(m_localNode32, th.peerNode32, m_nextPacketId,
                                                  text, true, false, outWire)
            : mr::MeshtasticCodec::EncodePortWire(m_localNode32, th.peerNode32, m_nextPacketId, 3U,
                                                  true, mr::MeshtasticCodec::kPortTextMessage, raw,
                                                  true, outWire);
    if (!enc.has_value())
    {
        return fnd::unexpected(enc.error());
    }
    const auto peer = mr::NodeIdentity::from_node_number32(th.peerNode32);
    if (const auto st = m_ackTracker.Track(mr::PacketId{m_nextPacketId}, th.protocol, peer, nowMs);
        !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    CopyUtf8(th.lastPreview, text);
    th.lastActivityMs = nowMs;
    if (text == th.draftUtf8.view())
    {
        th.draftUtf8.clear();
    }
    return WireComposeResult{m_nextPacketId++, *enc, th.protocol};
}

fnd::Expected<std::uint32_t> MeshChatController::IngestWireMessage(
    mr::MeshProtocolKind proto, std::span<const std::uint8_t> wire, std::uint64_t nowMs) noexcept
{
    std::uint32_t sender = 0U, pktId = 0U;
    std::uint8_t hops = 0U, port = 0U;
    std::string_view text{};
    mr::MeshCoreDirectEnvelope mcEnv{};
    mr::MeshtasticPacket mtPkt{};
    if (proto == mr::MeshProtocolKind::MeshCore)
    {
        const auto dec = mr::MeshCoreCodec::DecodeDirectWire(wire, hops);
        if (!dec.has_value())
        {
            return fnd::unexpected(dec.error());
        }
        mcEnv = *dec;
        sender = mcEnv.recipientNode32 == mr::kBroadcastNodeNumber32 ? mcEnv.recipientNode32
                                                                     : mcEnv.senderNode32;
        pktId = mcEnv.packetId;
        text = mcEnv.TextView();
    }
    else
    {
        const auto body = mr::MeshtasticCodec::DecodePortWire(wire, mtPkt, port, hops);
        if (!body.has_value() || port != mr::MeshtasticCodec::kPortTextMessage)
        {
            return fnd::unexpected(body.has_value() ? fnd::Status{fnd::StatusCode::MalformedPayload}
                                                    : body.error());
        }
        sender = mtPkt.toNode == mr::kBroadcastNodeNumber32 ? mtPkt.toNode : mtPkt.fromNode;
        pktId = mtPkt.packetId;
        text = std::string_view{reinterpret_cast<const char*>(body->data()), body->size()};
    }
    if (const auto st = UpsertThread(sender, proto, ""); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    const std::size_t idx = FindThreadIndex(sender, proto);
    if (idx >= kMaxThreads)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InternalError});
    }
    CopyUtf8(m_threads[idx].lastPreview, text);
    m_threads[idx].lastActivityMs = nowMs;
    if ((idx != m_selectedThread || proto != m_activeProtocol) &&
        m_threads[idx].unreadCount < 0xFFFFU)
    {
        ++m_threads[idx].unreadCount;
    }
    return pktId;
}

fnd::Expected<std::size_t>
MeshChatController::SaveCheckpoint(std::span<std::uint8_t> destination,
                                   std::span<std::uint8_t> scratch) const noexcept
{
    const std::size_t hdrBytes = sizeof(WireHeader) + m_threadCount * sizeof(WireThread);
    if (scratch.size() < hdrBytes)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    const auto dirLen = m_nodes.SaveCheckpoint(scratch.subspan(hdrBytes), destination);
    if (!dirLen.has_value())
    {
        return fnd::unexpected(dirLen.error());
    }
#if SIZE_MAX > UINT32_MAX
    if (*dirLen > 0xFFFFFFFFULL)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::OutOfRange});
    }
#endif
    WireHeader h{m_localNode32,
                 m_switchCount,
                 m_nextPacketId,
                 m_latestTraceroute.targetNode32,
                 m_latestTraceroute.roundTripMs,
                 static_cast<std::uint32_t>(*dirLen),
                 static_cast<std::uint8_t>(m_activeProtocol),
                 static_cast<std::uint8_t>(m_nodeFilter),
                 static_cast<std::uint8_t>(m_selectedThread),
                 static_cast<std::uint8_t>(m_threadCount),
                 static_cast<std::uint8_t>((m_latestTraceroute.hasReport ? 1U : 0U) |
                                           (m_latestTraceroute.destinationReached ? 2U : 0U)),
                 static_cast<std::uint8_t>(m_latestTraceroute.protocol),
                 m_latestTraceroute.destSnrQuarterDb,
                 m_latestTraceroute.outboundHops,
                 m_latestTraceroute.returnHops};
    fnd::BinaryWriter w{scratch};
    bool ok = PutPod(w, h);
    for (std::size_t i = 0U; ok && i < m_threadCount; ++i)
    {
        const auto& t = m_threads[i];
        WireThread wt{t.lastActivityMs,
                      t.peerNode32,
                      t.unreadCount,
                      0U,
                      0U,
                      0U,
                      static_cast<std::uint8_t>(t.protocol),
                      static_cast<std::uint8_t>(t.parked ? 1U : 0U)};
        PackStr(t.title, wt.titleLen, wt.title);
        PackStr(t.lastPreview, wt.previewLen, wt.preview);
        PackStr(t.draftUtf8, wt.draftLen, wt.draft);
        ok = PutPod(w, wt);
    }
    if (!ok)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    return fnd::CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion,
                                         scratch.subspan(0U, hdrBytes + *dirLen), destination);
}

fnd::Status MeshChatController::RestoreCheckpoint(std::span<const std::uint8_t> env) noexcept
{
    const auto pay =
        fnd::CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchemaVersion, env);
    if (!pay.has_value())
    {
        return pay.error();
    }
    fnd::BinaryReader r{*pay};
    WireHeader h{};
    if (!GetPod(r, h) || !IsProto(h.proto) || !IsProto(h.traceProto) || h.filter > 2U ||
        h.traceFlags > 3U || h.threadCount > kMaxThreads ||
        (h.threadCount > 0U ? h.selected >= h.threadCount : h.selected != 0U))
    {
        return fnd::StatusCode::CheckpointCorrupt;
    }
    std::array<MeshThreadRecord, kMaxThreads> tmp{};
    for (std::size_t i = 0U; i < h.threadCount; ++i)
    {
        WireThread wt{};
        auto& t = tmp[i];
        if (!GetPod(r, wt) || !IsProto(wt.protocol) || wt.parked > 1U ||
            !UnpackStr(wt.titleLen, wt.title, t.title) ||
            !UnpackStr(wt.previewLen, wt.preview, t.lastPreview) ||
            !UnpackStr(wt.draftLen, wt.draft, t.draftUtf8))
        {
            return fnd::StatusCode::CheckpointCorrupt;
        }
        t.peerNode32 = wt.peerNode32;
        t.protocol = static_cast<mr::MeshProtocolKind>(wt.protocol);
        t.unreadCount = wt.unreadCount;
        t.parked = (wt.parked == 1U);
        t.lastActivityMs = wt.lastActivityMs;
    }
    const auto dSlice = r.SliceBytes(h.dirBytes);
    if (!dSlice.has_value() || !r.IsAtEnd() ||
        !fnd::CheckpointEnvelope::Verify(mr::MeshNodeDirectory::kCheckpointMagic,
                                         mr::MeshNodeDirectory::kCheckpointSchemaVersion, *dSlice)
             .has_value())
    {
        return fnd::StatusCode::CheckpointCorrupt;
    }
    if (const auto st = m_nodes.RestoreCheckpoint(*dSlice); !st.is_ok())
    {
        return st;
    }
    m_localNode32 = h.localId;
    m_activeProtocol = static_cast<mr::MeshProtocolKind>(h.proto);
    m_nodeFilter = static_cast<NodeFilterMode>(h.filter);
    m_switchCount = h.switches;
    m_nextPacketId = h.nextPkt;
    m_selectedThread = h.selected;
    m_threadCount = h.threadCount;
    m_threads = tmp;
    m_latestTraceroute = TracerouteSummary{(h.traceFlags & 1U) != 0U,
                                           (h.traceFlags & 2U) != 0U,
                                           static_cast<mr::MeshProtocolKind>(h.traceProto),
                                           h.targetNode,
                                           h.roundTripMs,
                                           h.destSnr,
                                           h.outHops,
                                           h.retHops};
    RefreshParkedFlags();
    return fnd::Status::ok();
}
} // namespace gbx::apps::mesh_communicator
