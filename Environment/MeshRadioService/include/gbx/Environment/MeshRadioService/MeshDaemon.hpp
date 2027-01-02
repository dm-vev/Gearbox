/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   MeshDaemon.hpp
 *
 * Isolated dual-stack meshd daemon enforcing cap:mesh.radio_raw, <200 ms
 * hot-switches, airtime duty-cycle pacing, CAD backoff, and MeshCore/Meshtastic
 * framing over fixed zero-heap queues.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/MeshRadio/AckTracker.hpp"
#include "gbx/Api/MeshRadio/DeliveryReceipt.hpp"
#include "gbx/Api/MeshRadio/DuplicateFilter.hpp"
#include "gbx/Api/MeshRadio/MeshNodeDirectory.hpp"
#include "gbx/Api/MeshRadio/MeshProtocol.hpp"
#include "gbx/Api/MeshRadio/ModemPreset.hpp"
#include "gbx/Api/MeshRadio/PacketEnvelope.hpp"
#include "gbx/Api/MeshRadio/ProtocolSwitchState.hpp"
#include "gbx/Api/MeshRadio/RadioRegion.hpp"
#include "gbx/Environment/MeshRadioService/MeshStackPersister.hpp"
#include "gbx/Environment/MeshRadioService/VirtualLoraPipe.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::environment::mesh_radio_service
{

/// Startup configuration and capability credentials for MeshDaemon.
struct MeshDaemonConfig
{
    std::uint32_t localNodeNum{0x10000001U};
    std::string_view shortName{"NODE"};
    std::string_view longName{"Gearbox6 Node"};
    std::uint64_t capabilityMask{0ULL};
    std::string_view capabilityName{};
    api::mesh_radio::MeshProtocolKind initialProtocol{api::mesh_radio::MeshProtocolKind::MeshCore};
    api::mesh_radio::RadioRegionCode initialRegion{api::mesh_radio::RadioRegionCode::Eu868};
    api::mesh_radio::ModemPresetKind initialPreset{
        api::mesh_radio::ModemPresetKind::MeshCoreStandard};
};

/// Decoded inbound UTF-8 text message queued in the daemon inbox ring.
struct MeshReceivedText
{
    api::mesh_radio::MeshProtocolKind protocol{api::mesh_radio::MeshProtocolKind::MeshCore};
    std::uint32_t packetId{0U};
    std::uint32_t senderNode32{0U};
    bool broadcast{};
    std::int16_t rssiDbm{-140};
    std::int8_t snrQuarterDb{0};
    std::uint8_t hops{0U};
    bool wantAck{false};
    foundation::StaticString<api::mesh_radio::kMaxPacketPayloadBytes> utf8Text{};
};

/// Outbound text or ACK frame waiting for CAD clearance and airtime budget.
struct MeshQueuedTx
{
    api::mesh_radio::MeshProtocolKind protocol{api::mesh_radio::MeshProtocolKind::MeshCore};
    std::uint32_t packetId{0U};
    std::uint32_t recipientNode32{0U};
    std::uint8_t hopLimit{3U};
    bool wantAck{false};
    bool isAck{false};
    std::uint8_t cadBackoffs{0U};
    bool notifySent{};
    std::uint64_t readyAtMs{0ULL};
    foundation::StaticString<api::mesh_radio::kMaxPacketPayloadBytes> utf8Text{};
};

/// Point-in-time diagnostic telemetry snapshot exported by MeshDaemon.
struct MeshDaemonStats
{
    api::mesh_radio::MeshProtocolKind activeProtocol{api::mesh_radio::MeshProtocolKind::MeshCore};
    std::uint32_t switchCount{0U};
    std::uint32_t lastSwitchDurationMs{0U};
    std::uint32_t rollingTxAirtimeMs{0U};
    std::uint32_t remainingTxBudgetMs{0U};
    std::uint16_t queuedTxCount{0U};
    std::uint16_t parkedTxCount{0U};
    std::uint16_t directoryNodeCount{0U};
    std::uint64_t txFramesSent{0ULL};
    std::uint64_t rxFramesAccepted{0ULL};
    std::uint64_t rxCrcErrors{0ULL};
    std::uint64_t duplicatesDropped{0ULL};
    std::uint64_t cadBackoffCount{0ULL};
};

// A synchronous physical submission. WouldBlock leaves the queue and budget untouched.
struct MeshTxSink
{
    void* context{};
    foundation::Status (*send)(void*, std::span<const std::uint8_t>, std::uint32_t,
                               std::uint64_t) noexcept {};
};

/// Isolated dual-stack meshd daemon enforcing cap:mesh.radio_raw, <200 ms hot-switches,
/// airtime duty-cycle pacing, CAD backoff, and 2-node MeshCore/Meshtastic pumping.
class MeshDaemon
{
public:
    static constexpr std::uint64_t kCapMeshRadioRaw = (1ULL << 0U);
    static constexpr std::string_view kRequiredCapability = "cap:mesh.radio_raw";
    static constexpr std::size_t kMaxTxQueue = 16U;
    static constexpr std::size_t kMaxParkedQueue = 16U;
    static constexpr std::size_t kMaxInbox = 16U;
    static constexpr std::size_t kMaxReceipts = 16U;
    static constexpr std::uint8_t kMaxCadBackoffs = 6U;

    MeshDaemon() noexcept = default;

    [[nodiscard]] foundation::Status Init(const MeshDaemonConfig& config) noexcept;
    [[nodiscard]] foundation::Status AttachPipe(VirtualLoraPipe& pipe) noexcept;

    [[nodiscard]] foundation::Expected<api::mesh_radio::ProtocolSwitchTimingReport>
    HotSwitch(api::mesh_radio::MeshProtocolKind targetProtocol,
              api::mesh_radio::RadioRegionCode targetRegion,
              api::mesh_radio::ModemPresetKind targetPreset,
              foundation::MonotonicTime startTime) noexcept;

    [[nodiscard]] foundation::Expected<api::mesh_radio::PacketId>
    QueueDirectText(std::uint32_t recipientNode32, std::string_view utf8Text, bool wantAck,
                    std::uint8_t hopLimit, std::uint64_t nowMs) noexcept
    {
        return QueueDirectTextForProtocol(ActiveProtocol(), recipientNode32, utf8Text, wantAck,
                                          hopLimit, nowMs);
    }

    [[nodiscard]] foundation::Expected<api::mesh_radio::PacketId>
    QueueDirectTextForProtocol(api::mesh_radio::MeshProtocolKind protocol,
                               std::uint32_t recipientNode32, std::string_view utf8Text,
                               bool wantAck, std::uint8_t hopLimit, std::uint64_t nowMs,
                               std::uint32_t replayId = 0) noexcept;

    [[nodiscard]] foundation::Status Pump(std::uint64_t nowMs, MeshTxSink sink = {}) noexcept;

    [[nodiscard]] bool PopReceivedMessage(MeshReceivedText& outMessage) noexcept
    {
        return PopRing(m_inbox, m_inboxHead, m_inboxCount, outMessage);
    }

    [[nodiscard]] bool PopReceipt(api::mesh_radio::DeliveryReceipt& outReceipt) noexcept
    {
        return PopRing(m_receipts, m_receiptHead, m_receiptCount, outReceipt);
    }

    [[nodiscard]] foundation::Expected<std::size_t>
    SaveStackState(std::span<std::uint8_t> dst, std::span<std::uint8_t> scratch) const noexcept
    {
        MeshStackSnapshot snap{ActiveProtocol(),
                               ActiveRegion(),
                               ActivePreset(),
                               m_centerFreqHz,
                               m_txPowerDbm,
                               m_nextPacketId,
                               m_switchCount,
                               0U,
                               {},
                               0U,
                               {}};
        return MeshStackPersister::SaveWithBlobs(
            snap, m_localNodeNum, m_meshCoreDedup.TtlMs(), m_meshCoreDedup.DuplicatesDropped(),
            m_meshtasticDedup.TtlMs(), m_meshtasticDedup.DuplicatesDropped(), dst, scratch);
    }
    [[nodiscard]] foundation::Status LoadStackState(std::span<const std::uint8_t> envelope) noexcept
    {
        MeshStackSnapshot snap{};
        if (const auto st = MeshStackPersister::LoadState(envelope, snap); !st.is_ok())
        {
            return st;
        }
        m_switchSm = api::mesh_radio::ProtocolSwitchStateMachine{
            snap.activeProtocol, snap.activeRegion, snap.activePreset};
        m_airtimeTracker.reconfigure_region(snap.activeRegion, true);
        m_modulation = api::mesh_radio::modulation_for_preset(snap.activePreset);
        m_centerFreqHz = snap.centerFreqHz;
        m_txPowerDbm = snap.txPowerDbm;
        m_nextPacketId = snap.nextPacketId;
        m_switchCount = snap.switchCount;
        return (m_pipe != nullptr) ? m_pipe->UpdateEndpointRf(m_pipeEndpointId, CurrentRfParams())
                                   : foundation::Status::ok();
    }

    [[nodiscard]] api::mesh_radio::MeshProtocolKind ActiveProtocol() const noexcept
    {
        return m_switchSm.active_protocol();
    }
    [[nodiscard]] api::mesh_radio::RadioRegionCode ActiveRegion() const noexcept
    {
        return m_switchSm.active_region();
    }
    [[nodiscard]] api::mesh_radio::ModemPresetKind ActivePreset() const noexcept
    {
        return m_switchSm.active_preset();
    }
    [[nodiscard]] std::uint32_t LocalNodeNumber() const noexcept { return m_localNodeNum; }
    void SetTxPowerDbm(std::int8_t power) noexcept
    {
        m_txPowerDbm =
            api::mesh_radio::regulatory_band_for(ActiveRegion()).clamp_sx1262_tx_power_dbm(power);
    }
    [[nodiscard]] std::uint32_t CenterFrequencyHz() const noexcept { return m_centerFreqHz; }
    [[nodiscard]] LoraRfParams CurrentRfParams() const noexcept
    {
        return LoraRfParams{m_centerFreqHz, m_modulation.bandwidth_hz,
                            m_modulation.spreading_factor, m_modulation.sync_word};
    }
    [[nodiscard]] MeshDaemonStats Telemetry(std::uint64_t nowMs) noexcept
    {
        const foundation::MonotonicTime monoNow{nowMs * 1000000ULL};
        return MeshDaemonStats{ActiveProtocol(),
                               m_switchCount,
                               m_switchSm.last_report().switch_duration_ms,
                               m_airtimeTracker.rolling_hour_tx_ms(monoNow),
                               m_airtimeTracker.remaining_tx_budget_ms(monoNow),
                               static_cast<std::uint16_t>(m_txCount),
                               static_cast<std::uint16_t>(m_parkedCount),
                               static_cast<std::uint16_t>(m_nodeDirectory.Count()),
                               m_txFramesSent,
                               m_rxFramesAccepted,
                               m_rxCrcErrors,
                               m_duplicatesDropped,
                               m_cadBackoffCount};
    }
    [[nodiscard]] const api::mesh_radio::MeshNodeDirectory& NodeDirectory() const noexcept
    {
        return m_nodeDirectory;
    }
    [[nodiscard]] api::mesh_radio::MeshNodeDirectory& MutableNodeDirectory() noexcept
    {
        return m_nodeDirectory;
    }
    [[nodiscard]] const api::mesh_radio::DuplicateFilter&
    DedupFilter(api::mesh_radio::MeshProtocolKind protocol) const noexcept
    {
        return (protocol == api::mesh_radio::MeshProtocolKind::MeshCore) ? m_meshCoreDedup
                                                                         : m_meshtasticDedup;
    }
    [[nodiscard]] const api::mesh_radio::AckTracker& AckState() const noexcept
    {
        return m_ackTracker;
    }

private:
    template <typename T, std::size_t N>
    static void PushRing(std::array<T, N>& ring, std::size_t& head, std::size_t& count,
                         const T& item) noexcept
    {
        if (count >= N)
        {
            head = (head + 1U) % N;
            --count;
        }
        ring[(head + count) % N] = item;
        ++count;
    }

    template <typename T, std::size_t N>
    [[nodiscard]] static bool PopRing(std::array<T, N>& ring, std::size_t& head, std::size_t& count,
                                      T& outItem) noexcept
    {
        if (count == 0U)
        {
            return false;
        }
        outItem = ring[head];
        head = (head + 1U) % N;
        --count;
        return true;
    }

    [[nodiscard]] foundation::Status CheckCapability() const noexcept
    {
        return m_hasRadioRawCap ? foundation::Status::ok()
                                : foundation::Status{foundation::StatusCode::CapabilityMissing};
    }

    [[nodiscard]] std::uint16_t ParkInactiveFrames(api::mesh_radio::MeshProtocolKind nextProto);
    void PromoteParkedFrames(api::mesh_radio::MeshProtocolKind activeProto, std::uint64_t nowMs);
    [[nodiscard]] foundation::Status ProcessNextTx(std::uint64_t nowMs, MeshTxSink sink) noexcept;
    [[nodiscard]] foundation::Status TransmitFrame(const MeshQueuedTx& tx, std::uint64_t nowMs,
                                                   MeshTxSink sink) noexcept;
    [[nodiscard]] foundation::Status EncodeTxBytes(const MeshQueuedTx& tx,
                                                   std::span<std::uint8_t> dst,
                                                   std::size_t& outLen) const noexcept;
    void ProcessRxQueue(std::uint64_t nowMs) noexcept;
    void AcceptIncomingText(api::mesh_radio::MeshProtocolKind proto, std::uint32_t sender,
                            std::uint32_t pktId, std::string_view text, bool wantAck,
                            bool broadcast, const PipeRxFrame& frame, std::uint8_t hops,
                            std::uint64_t nowMs) noexcept;
    void HandleMeshCoreRx(const PipeRxFrame& frame, std::uint64_t nowMs) noexcept;
    void HandleMeshtasticRx(const PipeRxFrame& frame, std::uint64_t nowMs) noexcept;

    bool m_hasRadioRawCap{false};
    std::uint32_t m_localNodeNum{0U};
    foundation::StaticString<4U> m_shortName{};
    foundation::StaticString<48U> m_longName{};
    api::mesh_radio::ProtocolSwitchStateMachine m_switchSm{};
    api::mesh_radio::AirtimeBudgetTracker m_airtimeTracker{};
    api::mesh_radio::LoRaModulationParams m_modulation{};
    std::uint32_t m_centerFreqHz{869525000U};
    std::int8_t m_txPowerDbm{14};
    api::mesh_radio::DuplicateFilter m_meshCoreDedup{};
    api::mesh_radio::DuplicateFilter m_meshtasticDedup{};
    api::mesh_radio::MeshNodeDirectory m_nodeDirectory{};
    api::mesh_radio::AckTracker m_ackTracker{};
    VirtualLoraPipe* m_pipe{nullptr};
    std::uint8_t m_pipeEndpointId{0U};
    std::uint32_t m_nextPacketId{1U};
    std::uint32_t m_switchCount{0U};
    std::array<MeshQueuedTx, kMaxTxQueue> m_txQueue{};
    std::size_t m_txCount{0U};
    std::array<MeshQueuedTx, kMaxParkedQueue> m_parkedQueue{};
    std::size_t m_parkedCount{0U};
    std::array<MeshReceivedText, kMaxInbox> m_inbox{};
    std::size_t m_inboxHead{0U};
    std::size_t m_inboxCount{0U};
    std::array<api::mesh_radio::DeliveryReceipt, kMaxReceipts> m_receipts{};
    std::size_t m_receiptHead{0U};
    std::size_t m_receiptCount{0U};
    std::uint64_t m_txFramesSent{0ULL};
    std::uint64_t m_rxFramesAccepted{0ULL};
    std::uint64_t m_rxCrcErrors{0ULL};
    std::uint64_t m_duplicatesDropped{0ULL};
    std::uint64_t m_cadBackoffCount{0ULL};
};

} // namespace gbx::environment::mesh_radio_service
