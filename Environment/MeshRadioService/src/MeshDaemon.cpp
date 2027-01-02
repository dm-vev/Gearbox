/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   MeshDaemon.cpp
 *
 * Implementation of MeshDaemon initialization, atomic protocol hot-switching
 * with rollback, outbound TX queueing, CAD backoff, and duty-cycle pacing.
 */
#include "gbx/Environment/MeshRadioService/MeshDaemon.hpp"

#include "gbx/Api/MeshRadio/MeshCoreCodec.hpp"
#include "gbx/Api/MeshRadio/MeshtasticCodec.hpp"
#include "gbx/Foundation/AsciiText.hpp"

namespace gbx::environment::mesh_radio_service
{
namespace mr = api::mesh_radio;
namespace fnd = foundation;

fnd::Status MeshDaemon::Init(const MeshDaemonConfig& config) noexcept
{
    const bool capOk =
        (config.capabilityMask & kCapMeshRadioRaw) != 0ULL &&
        fnd::AsciiText::EqualsIgnoreCase(fnd::AsciiText::TrimWhitespace(config.capabilityName),
                                         kRequiredCapability);
    if (!capOk)
    {
        m_hasRadioRawCap = false;
        return fnd::Status{fnd::StatusCode::CapabilityMissing};
    }
    if (config.localNodeNum == 0U || config.localNodeNum == mr::kBroadcastNodeNumber32)
    {
        return fnd::Status{fnd::StatusCode::InvalidArgument};
    }
    if (!m_shortName.assign(config.shortName) || !m_longName.assign(config.longName))
    {
        return fnd::Status{fnd::StatusCode::BufferTooSmall};
    }
    m_localNodeNum = config.localNodeNum;
    m_hasRadioRawCap = true;
    m_switchSm = mr::ProtocolSwitchStateMachine{config.initialProtocol, config.initialRegion,
                                                config.initialPreset};
    m_airtimeTracker.reconfigure_region(config.initialRegion, true);
    m_modulation = mr::modulation_for_preset(config.initialPreset);
    m_centerFreqHz =
        mr::default_center_frequency_for_preset(config.initialRegion, config.initialPreset);
    const auto band = mr::regulatory_band_for(config.initialRegion);
    m_txPowerDbm = band.clamp_sx1262_tx_power_dbm(band.max_regulatory_eirp_dbm);
    return fnd::Status::ok();
}

fnd::Status MeshDaemon::AttachPipe(VirtualLoraPipe& pipe) noexcept
{
    if (const auto st = CheckCapability(); !st.is_ok())
    {
        return st;
    }
    const auto ep = pipe.RegisterEndpoint(CurrentRfParams());
    if (!ep.has_value())
    {
        return ep.error();
    }
    m_pipe = &pipe;
    m_pipeEndpointId = *ep;
    return fnd::Status::ok();
}

std::uint16_t MeshDaemon::ParkInactiveFrames(mr::MeshProtocolKind nextProto)
{
    std::size_t kept = 0U;
    std::uint16_t parked = 0U;
    for (std::size_t i = 0U; i < m_txCount; ++i)
    {
        if (m_txQueue[i].protocol != nextProto && m_parkedCount < kMaxParkedQueue)
        {
            m_parkedQueue[m_parkedCount++] = m_txQueue[i];
            ++parked;
        }
        else
        {
            m_txQueue[kept++] = m_txQueue[i];
        }
    }
    m_txCount = kept;
    return parked;
}

void MeshDaemon::PromoteParkedFrames(mr::MeshProtocolKind activeProto, std::uint64_t nowMs)
{
    std::size_t kept = 0U;
    for (std::size_t i = 0U; i < m_parkedCount; ++i)
    {
        if (m_parkedQueue[i].protocol == activeProto && m_txCount < kMaxTxQueue)
        {
            m_txQueue[m_txCount] = m_parkedQueue[i];
            m_txQueue[m_txCount].readyAtMs = nowMs;
            ++m_txCount;
        }
        else
        {
            m_parkedQueue[kept++] = m_parkedQueue[i];
        }
    }
    m_parkedCount = kept;
}

fnd::Expected<mr::ProtocolSwitchTimingReport>
MeshDaemon::HotSwitch(mr::MeshProtocolKind targetProtocol, mr::RadioRegionCode targetRegion,
                      mr::ModemPresetKind targetPreset, fnd::MonotonicTime startTime) noexcept
{
    if (const auto st = CheckCapability(); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    const auto band = mr::regulatory_band_for(targetRegion);
    const auto mod = mr::modulation_for_preset(targetPreset);
    const auto freqHz = mr::default_center_frequency_for_preset(targetRegion, targetPreset);
    if (!band.is_configured() || !mod.validate().is_ok() ||
        !band.permits_channel(freqHz, mod.bandwidth_hz))
    {
        return fnd::unexpected(
            mr::make_mesh_radio_status(band.is_configured() ? mr::MeshRadioError::FrequencyOutOfBand
                                                            : mr::MeshRadioError::RegionUnset));
    }
    if (const auto st =
            m_switchSm.begin_switch(targetProtocol, targetRegion, targetPreset, startTime);
        !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    const auto t1 = startTime + fnd::Duration::from_microseconds(150);
    const auto t2 = t1 + fnd::Duration::from_microseconds(250);
    const auto t3 = t2 + fnd::Duration::from_microseconds(400);
    const auto s1 =
        m_switchSm.advance_to_persisting_context(t1, ParkInactiveFrames(targetProtocol));
    const auto s2 = s1.is_ok() ? m_switchSm.advance_to_reconfiguring_modem(t2) : s1;
    if (!s2.is_ok())
    {
        m_switchSm.fail_switch(s2, t2);
        m_switchSm.settle_to_idle();
        return fnd::unexpected(s2);
    }
    const auto prevMod = m_modulation;
    const auto prevFreq = m_centerFreqHz;
    const auto prevPower = m_txPowerDbm;
    const auto prevRegion = m_airtimeTracker.band().region;
    const auto prevProto = ActiveProtocol();
    m_modulation = mod;
    m_centerFreqHz = freqHz;
    m_txPowerDbm = band.clamp_sx1262_tx_power_dbm(band.max_regulatory_eirp_dbm);
    if (targetRegion != prevRegion)
    {
        m_airtimeTracker.reconfigure_region(targetRegion, true);
    }
    // Roll back RF and airtime state atomically if pipe reconfiguration fails.
    if (m_pipe != nullptr && !m_pipe->UpdateEndpointRf(m_pipeEndpointId, CurrentRfParams()).is_ok())
    {
        m_modulation = prevMod;
        m_centerFreqHz = prevFreq;
        m_txPowerDbm = prevPower;
        if (targetRegion != prevRegion)
        {
            m_airtimeTracker.reconfigure_region(prevRegion, true);
        }
        PromoteParkedFrames(prevProto, t2.milliseconds());
        m_switchSm.fail_switch(fnd::Status{fnd::StatusCode::HardwareFault}, t2);
        m_switchSm.settle_to_idle();
        return fnd::unexpected(fnd::Status{fnd::StatusCode::HardwareFault});
    }
    const auto s3 = m_switchSm.advance_to_restoring_session(t3);
    if (!s3.is_ok())
    {
        m_switchSm.fail_switch(s3, t3);
        m_switchSm.settle_to_idle();
        return fnd::unexpected(s3);
    }
    PromoteParkedFrames(targetProtocol, t3.milliseconds());
    auto report = m_switchSm.complete_switch(t3 + fnd::Duration::from_microseconds(200));
    m_switchSm.settle_to_idle();
    m_switchCount += report.has_value() ? 1U : 0U;
    return report;
}

fnd::Expected<mr::PacketId> MeshDaemon::QueueDirectTextForProtocol(
    mr::MeshProtocolKind protocol, std::uint32_t recipientNode32, std::string_view utf8Text,
    bool wantAck, std::uint8_t hopLimit, std::uint64_t nowMs, std::uint32_t replayId) noexcept
{
    if (const auto st = CheckCapability(); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    const std::size_t maxText = (protocol == mr::MeshProtocolKind::MeshCore)
                                    ? mr::MeshCoreDirectEnvelope::kMaxTextBytes
                                    : (mr::MeshtasticCodec::kMaxPayloadBytes - 2U);
    if (recipientNode32 == 0U || utf8Text.empty() || !mr::MeshCoreCodec::IsValidUtf8(utf8Text) ||
        utf8Text.size() > maxText)
    {
        return fnd::unexpected(utf8Text.size() > maxText
                                   ? mr::make_mesh_radio_status(mr::MeshRadioError::PayloadTooLarge)
                                   : fnd::Status{fnd::StatusCode::InvalidArgument});
    }
    if (recipientNode32 == mr::kBroadcastNodeNumber32)
        wantAck = false;
    if (protocol == mr::MeshProtocolKind::Meshtastic &&
        hopLimit > mr::MeshtasticCodec::kMaxHopField)
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidArgument});
    // A slow radio may still own the previous attempt when the receipt timer expires.
    if (replayId)
    {
        for (std::size_t i = 0; i < m_txCount; ++i)
            if (!m_txQueue[i].isAck && m_txQueue[i].packetId == replayId)
                return fnd::unexpected(fnd::Status{fnd::StatusCode::Busy});
    }
    const auto id = replayId ? replayId : m_nextPacketId++;
    MeshQueuedTx item{protocol, id, recipientNode32, hopLimit, wantAck};
    item.notifySent = replayId && !wantAck;
    item.readyAtMs = nowMs;
    if (!item.utf8Text.assign(utf8Text))
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    const bool active = (protocol == ActiveProtocol());
    auto& count = active ? m_txCount : m_parkedCount;
    const std::size_t capacity = active ? kMaxTxQueue : kMaxParkedQueue;
    if (count >= capacity)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::QueueFull});
    }
    if (wantAck)
    {
        if (const auto st =
                m_ackTracker.Track(mr::PacketId{item.packetId}, protocol,
                                   mr::NodeIdentity::from_node_number32(recipientNode32), nowMs);
            !st.is_ok())
        {
            return fnd::unexpected(st);
        }
    }
    (active ? m_txQueue[count++] : m_parkedQueue[count++]) = item;
    return mr::PacketId{item.packetId};
}

fnd::Status MeshDaemon::EncodeTxBytes(const MeshQueuedTx& tx, std::span<std::uint8_t> dst,
                                      std::size_t& outLen) const noexcept
{
    const auto bytes = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(tx.utf8Text.view().data()), tx.utf8Text.size()};
    const auto enc =
        (tx.protocol == mr::MeshProtocolKind::MeshCore)
            ? mr::MeshCoreCodec::EncodeDirectWire(m_localNodeNum, tx.recipientNode32, tx.packetId,
                                                  tx.utf8Text.view(), tx.wantAck, tx.isAck, dst)
            : mr::MeshtasticCodec::EncodePortWire(m_localNodeNum, tx.recipientNode32, tx.packetId,
                                                  tx.hopLimit, tx.wantAck,
                                                  tx.isAck ? mr::MeshtasticCodec::kPortRoutingAck
                                                           : mr::MeshtasticCodec::kPortTextMessage,
                                                  bytes, !tx.isAck, dst);
    if (!enc.has_value())
    {
        return enc.error();
    }
    outLen = *enc;
    return fnd::Status::ok();
}

fnd::Status MeshDaemon::TransmitFrame(const MeshQueuedTx& tx, std::uint64_t nowMs,
                                      MeshTxSink sink) noexcept
{
    const fnd::MonotonicTime monoNow{nowMs * 1000000ULL};
    std::array<std::uint8_t, mr::MeshCoreCodec::kMaxFrameBytes> wire{};
    std::size_t wireLen = 0U;
    if (const auto st = EncodeTxBytes(tx, wire, wireLen); !st.is_ok())
    {
        return st;
    }
    const auto air = mr::calculate_packet_airtime_milliseconds(m_modulation, wireLen);
    if (!air || !m_airtimeTracker.can_transmit(air, monoNow))
        return mr::make_mesh_radio_status(mr::MeshRadioError::DutyCycleExhausted);
    const std::span<const std::uint8_t> payload{wire.data(), wireLen};
    if (sink.send)
    {
        if (const auto st = sink.send(sink.context, payload, air, nowMs); !st.is_ok())
            return st;
    }
    else if (m_pipe)
    {
        if (const auto st = m_pipe->Transmit(m_pipeEndpointId, CurrentRfParams(), payload);
            !st.is_ok())
            return st;
    }
    else
        return fnd::StatusCode::DeviceOffline;
    // Admission and commit use the same timestamp under the caller's radio lock.
    if (auto st = m_airtimeTracker.record_transmission(air, monoNow); !st.is_ok())
        return st;
    if (tx.notifySent)
    {
        mr::DeliveryReceipt sent{};
        sent.packet_id = mr::PacketId{tx.packetId};
        sent.protocol = tx.protocol;
        sent.stage = mr::DeliveryStage::TransmittedOverAir;
        PushRing(m_receipts, m_receiptHead, m_receiptCount, sent);
    }
    ++m_txFramesSent;
    return fnd::Status::ok();
}

fnd::Status MeshDaemon::ProcessNextTx(std::uint64_t nowMs, MeshTxSink sink) noexcept
{
    fnd::Status deferredStatus = fnd::Status::ok();
    for (std::size_t i = 0U; i < m_txCount; ++i)
    {
        MeshQueuedTx& tx = m_txQueue[i];
        if (tx.protocol != ActiveProtocol() || nowMs < tx.readyAtMs)
        {
            continue;
        }
        // Exponential CAD backoff capped at kMaxCadBackoffs shifts.
        if (m_pipe != nullptr && m_pipe->IsChannelBusy(m_pipeEndpointId))
        {
            tx.cadBackoffs = (tx.cadBackoffs < kMaxCadBackoffs)
                                 ? static_cast<std::uint8_t>(tx.cadBackoffs + 1U)
                                 : tx.cadBackoffs;
            tx.readyAtMs = nowMs + (25ULL << tx.cadBackoffs);
            ++m_cadBackoffCount;
            continue;
        }
        if (const auto st = TransmitFrame(tx, nowMs, sink); !st.is_ok())
        {
            if (sink.send)
                return st;
            if (deferredStatus.is_ok())
            {
                deferredStatus = st;
            }
            continue;
        }
        for (std::size_t j = i + 1U; j < m_txCount; ++j)
        {
            m_txQueue[j - 1U] = m_txQueue[j];
        }
        --m_txCount;
        return fnd::Status::ok();
    }
    return deferredStatus;
}

} // namespace gbx::environment::mesh_radio_service
