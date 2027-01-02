/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   MeshChatController.hpp
 *
 * Dual-stack MeshCore / Meshtastic chat controller managing protocol hot-switch
 * state, parked inactive-protocol drafts, unread counters, node filtering,
 * traceroute summaries, wire framing caps, and sealed checkpoint persistence.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/MeshRadio/AckTracker.hpp"
#include "gbx/Api/MeshRadio/MeshCoreCodec.hpp"
#include "gbx/Api/MeshRadio/MeshNodeDirectory.hpp"
#include "gbx/Api/MeshRadio/MeshProtocol.hpp"
#include "gbx/Api/MeshRadio/MeshtasticCodec.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::mesh_communicator
{

/// Node roster protocol filter selection.
enum class NodeFilterMode : std::uint8_t
{
    All = 0U,
    MeshCore = 1U,
    Meshtastic = 2U,
};

/// Bounded per-peer conversation state preserved across protocol hot-switches.
struct MeshThreadRecord
{
    static constexpr std::size_t kMaxTitleBytes = 32U;
    static constexpr std::size_t kMaxPreviewBytes = 64U;
    static constexpr std::size_t kMaxDraftBytes = 232U;

    std::uint32_t peerNode32{0U};
    api::mesh_radio::MeshProtocolKind protocol{api::mesh_radio::MeshProtocolKind::MeshCore};
    foundation::StaticString<kMaxTitleBytes> title{};
    foundation::StaticString<kMaxPreviewBytes> lastPreview{};
    foundation::StaticString<kMaxDraftBytes> draftUtf8{};
    std::uint16_t unreadCount{0U};
    bool parked{false}; ///< True while `protocol` is not the active radio stack.
    std::uint64_t lastActivityMs{0ULL};
};

/// Compact summary of the most recent traceroute response.
struct TracerouteSummary
{
    bool hasReport{false};
    bool destinationReached{false};
    api::mesh_radio::MeshProtocolKind protocol{api::mesh_radio::MeshProtocolKind::MeshCore};
    std::uint32_t targetNode32{0U};
    std::uint32_t roundTripMs{0U};
    std::int8_t destSnrQuarterDb{-128};
    std::uint8_t outboundHops{0U};
    std::uint8_t returnHops{0U};
};

/// Metadata returned when a draft or message is encoded to radio wire bytes.
struct WireComposeResult
{
    std::uint32_t packetId{0U};
    std::size_t wireBytes{0U};
    api::mesh_radio::MeshProtocolKind protocol{api::mesh_radio::MeshProtocolKind::MeshCore};
};

/// Dual-stack MeshCore / Meshtastic chat controller and checkpoint manager.
class MeshChatController
{
public:
    static constexpr std::size_t kMaxThreads = 16U;
    static constexpr std::uint32_t kCheckpointMagic = 0x434D4247U; // "CMBG"
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;
    static constexpr std::size_t kMeshCoreFrameCapBytes =
        api::mesh_radio::MeshCoreFrame::kMaxPayloadBytes;
    static constexpr std::size_t kMeshtasticFrameCapBytes =
        api::mesh_radio::MeshtasticPacket::kMaxPayloadBytes;
    static constexpr std::size_t kMeshCoreTextCapBytes =
        api::mesh_radio::MeshCoreDirectEnvelope::kMaxTextBytes;
    static constexpr std::size_t kMeshtasticTextCapBytes =
        api::mesh_radio::MeshtasticCodec::kMaxPayloadBytes - 2U;

    explicit MeshChatController(std::uint32_t localNode32 = 0x10203040U) noexcept
        : m_localNode32(localNode32)
    {
    }

    /// Returns the wire frame payload byte cap for `p`.
    [[nodiscard]] static constexpr std::size_t
    MaxFramePayloadBytes(api::mesh_radio::MeshProtocolKind p) noexcept
    {
        return (p == api::mesh_radio::MeshProtocolKind::MeshCore) ? kMeshCoreFrameCapBytes
                                                                  : kMeshtasticFrameCapBytes;
    }
    /// Returns the maximum UTF-8 text length accepted for `p`.
    [[nodiscard]] static constexpr std::size_t
    MaxTextBytes(api::mesh_radio::MeshProtocolKind p) noexcept
    {
        return (p == api::mesh_radio::MeshProtocolKind::MeshCore) ? kMeshCoreTextCapBytes
                                                                  : kMeshtasticTextCapBytes;
    }

    [[nodiscard]] api::mesh_radio::MeshProtocolKind ActiveProtocol() const noexcept
    {
        return m_activeProtocol;
    }
    [[nodiscard]] api::mesh_radio::MeshProtocolKind InactiveProtocol() const noexcept
    {
        return api::mesh_radio::opposite_mesh_protocol(m_activeProtocol);
    }
    void SetLocalNodeNumber(std::uint32_t number) noexcept { m_localNode32 = number; }
    [[nodiscard]] std::uint32_t SwitchCount() const noexcept { return m_switchCount; }
    api::mesh_radio::MeshProtocolKind HotSwitchProtocol() noexcept
    {
        m_activeProtocol = api::mesh_radio::opposite_mesh_protocol(m_activeProtocol);
        ++m_switchCount;
        RefreshParkedFlags();
        return m_activeProtocol;
    }

    [[nodiscard]] foundation::Status UpsertThread(std::uint32_t peerNode32,
                                                  api::mesh_radio::MeshProtocolKind protocol,
                                                  std::string_view titleUtf8) noexcept;
    [[nodiscard]] foundation::Status SelectThread(std::size_t index) noexcept
    {
        if (index >= m_threadCount)
        {
            return foundation::StatusCode::OutOfRange;
        }
        m_selectedThread = index;
        return foundation::Status::ok();
    }
    [[nodiscard]] std::size_t SelectedThreadIndex() const noexcept { return m_selectedThread; }
    [[nodiscard]] std::size_t ThreadCount() const noexcept { return m_threadCount; }
    [[nodiscard]] const MeshThreadRecord* ThreadAt(std::size_t i) const noexcept
    {
        return (i < m_threadCount) ? &m_threads[i] : nullptr;
    }
    [[nodiscard]] const MeshThreadRecord* ActiveThread() const noexcept
    {
        return ThreadAt(m_selectedThread);
    }
    [[nodiscard]] std::size_t
    TotalUnreadCount(foundation::Optional<api::mesh_radio::MeshProtocolKind> filter =
                         foundation::kNullOpt) const noexcept
    {
        std::size_t total = 0U;
        for (std::size_t i = 0U; i < m_threadCount; ++i)
        {
            total += (!filter.has_value() || m_threads[i].protocol == filter.value())
                         ? m_threads[i].unreadCount
                         : 0U;
        }
        return total;
    }
    [[nodiscard]] auto AckState() const noexcept { return m_ackTracker; }
    void UndoTransmit(const MeshThreadRecord& old, const api::mesh_radio::AckTracker& tracker,
                      bool queued) noexcept
    {
        m_ackTracker = tracker;
        if (!queued)
            m_threads[m_selectedThread] = old;
    }
    void MarkActiveRead() noexcept
    {
        if (m_selectedThread < m_threadCount)
        {
            m_threads[m_selectedThread].unreadCount = 0U;
        }
    }

    [[nodiscard]] foundation::Status SetThreadDraft(std::size_t index,
                                                    std::string_view text) noexcept
    {
        if (index >= m_threadCount)
        {
            return foundation::StatusCode::OutOfRange;
        }
        if (const auto st = ValidateText(m_threads[index].protocol, text); !st.is_ok())
        {
            return st;
        }
        return m_threads[index].draftUtf8.assign(text)
                   ? foundation::Status::ok()
                   : foundation::Status{foundation::StatusCode::MessageTooLarge};
    }
    [[nodiscard]] foundation::Expected<WireComposeResult>
    ComposeWireMessage(std::string_view utf8Text, std::span<std::uint8_t> outWire,
                       std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Expected<std::uint32_t>
    IngestWireMessage(api::mesh_radio::MeshProtocolKind protocol,
                      std::span<const std::uint8_t> wireBytes, std::uint64_t nowMs) noexcept;

    [[nodiscard]] foundation::Expected<api::mesh_radio::DeliveryReceipt>
    AcknowledgePacket(std::uint32_t pktId, const api::mesh_radio::NodeIdentity& reporter,
                      std::int16_t rssiDbm, std::int8_t snrQdb, std::uint64_t nowMs) noexcept
    {
        return m_ackTracker.Acknowledge(api::mesh_radio::PacketId{pktId}, reporter, rssiDbm, snrQdb,
                                        nowMs);
    }
    [[nodiscard]] api::mesh_radio::AckPollAction
    PollAckRetry(std::uint64_t nowMs, api::mesh_radio::DeliveryReceipt& out) noexcept
    {
        return m_ackTracker.PollRetryOrExpire(nowMs, out);
    }
    [[nodiscard]] std::size_t PendingAckCount() const noexcept
    {
        return m_ackTracker.ActiveCount();
    }

    void SetNodeFilter(NodeFilterMode mode) noexcept { m_nodeFilter = mode; }
    [[nodiscard]] NodeFilterMode NodeFilter() const noexcept { return m_nodeFilter; }
    NodeFilterMode CycleNodeFilter() noexcept
    {
        m_nodeFilter =
            static_cast<NodeFilterMode>((static_cast<std::uint8_t>(m_nodeFilter) + 1U) % 3U);
        return m_nodeFilter;
    }
    [[nodiscard]] foundation::Expected<api::mesh_radio::KeyTrustState>
    UpsertNode(const api::mesh_radio::NodeRecord& rec) noexcept
    {
        return m_nodes.Upsert(rec);
    }
    [[nodiscard]] const api::mesh_radio::NodeRecord*
    FindNodeByNumber32(std::uint32_t num) const noexcept
    {
        return m_nodes.FindByNodeNumber32(api::mesh_radio::NodeNumber32{num});
    }
    [[nodiscard]] std::size_t
    SnapshotFilteredNodes(std::span<api::mesh_radio::NodeRecord> outNodes) const noexcept
    {
        foundation::Optional<api::mesh_radio::MeshProtocolKind> f = foundation::kNullOpt;
        if (m_nodeFilter != NodeFilterMode::All)
        {
            f.emplace(m_nodeFilter == NodeFilterMode::MeshCore
                          ? api::mesh_radio::MeshProtocolKind::MeshCore
                          : api::mesh_radio::MeshProtocolKind::Meshtastic);
        }
        return m_nodes.Snapshot(outNodes, f);
    }
    [[nodiscard]] std::size_t NodeCount() const noexcept { return m_nodes.Count(); }

    [[nodiscard]] foundation::Status RecordTracerouteSummary(const TracerouteSummary& s) noexcept
    {
        const std::uint8_t cap = api::mesh_radio::protocol_descriptor_for(s.protocol).max_hop_count;
        if (s.outboundHops > cap || s.returnHops > cap)
        {
            return foundation::StatusCode::OutOfRange;
        }
        m_latestTraceroute = s;
        m_latestTraceroute.hasReport = true;
        return foundation::Status::ok();
    }
    [[nodiscard]] const TracerouteSummary& LatestTraceroute() const noexcept
    {
        return m_latestTraceroute;
    }

    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination,
                   std::span<std::uint8_t> scratch) const noexcept;
    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept;

private:
    [[nodiscard]] std::size_t
    FindThreadIndex(std::uint32_t peer, api::mesh_radio::MeshProtocolKind proto) const noexcept
    {
        for (std::size_t i = 0U; i < m_threadCount; ++i)
        {
            if (m_threads[i].peerNode32 == peer && m_threads[i].protocol == proto)
            {
                return i;
            }
        }
        return kMaxThreads;
    }
    [[nodiscard]] foundation::Status ValidateText(api::mesh_radio::MeshProtocolKind proto,
                                                  std::string_view text) const noexcept
    {
        if (text.size() > MaxTextBytes(proto))
        {
            return api::mesh_radio::make_mesh_radio_status(
                api::mesh_radio::MeshRadioError::PayloadTooLarge);
        }
        return api::mesh_radio::MeshCoreCodec::IsValidUtf8(text)
                   ? foundation::Status::ok()
                   : foundation::Status{foundation::StatusCode::MalformedPayload};
    }
    void RefreshParkedFlags() noexcept
    {
        for (std::size_t i = 0U; i < m_threadCount; ++i)
        {
            m_threads[i].parked = (m_threads[i].protocol != m_activeProtocol);
        }
    }

    std::uint32_t m_localNode32{0x10203040U};
    api::mesh_radio::MeshProtocolKind m_activeProtocol{api::mesh_radio::MeshProtocolKind::MeshCore};
    NodeFilterMode m_nodeFilter{NodeFilterMode::All};
    std::uint32_t m_switchCount{0U};
    std::uint32_t m_nextPacketId{1U};
    std::size_t m_selectedThread{0U};
    std::size_t m_threadCount{0U};
    std::array<MeshThreadRecord, kMaxThreads> m_threads{};
    TracerouteSummary m_latestTraceroute{};
    api::mesh_radio::MeshNodeDirectory m_nodes{};
    api::mesh_radio::AckTracker m_ackTracker{};
};

} // namespace gbx::apps::mesh_communicator
