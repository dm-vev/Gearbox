#include "gbx/Environment/MeshRadioService/MeshDaemon.hpp"

#include "gbx/Api/MeshRadio/MeshCoreCodec.hpp"
#include "gbx/Api/MeshRadio/MeshtasticCodec.hpp"
#include "gbx/Foundation/AsciiText.hpp"

namespace gbx::environment::mesh_radio_service
{
namespace mr = api::mesh_radio;
namespace fnd = foundation;

fnd::Status MeshDaemon::Init(const MeshDaemonConfig& cfg) noexcept
{
    const bool capOk = (cfg.capabilityMask & kCapMeshRadioRaw) != 0ULL &&
                       fnd::AsciiText::EqualsIgnoreCase(
                           fnd::AsciiText::TrimWhitespace(cfg.capabilityName), kRequiredCapability);
    if (!capOk)
        return (m_hasRadioRawCap = false), fnd::Status{fnd::StatusCode::CapabilityMissing};
    if (cfg.localNodeNum == 0U || cfg.localNodeNum == mr::kBroadcastNodeNumber32)
        return fnd::Status{fnd::StatusCode::InvalidArgument};
    if (!m_shortName.assign(cfg.shortName) || !m_longName.assign(cfg.longName))
        return fnd::Status{fnd::StatusCode::BufferTooSmall};
    m_localNodeNum = cfg.localNodeNum;
    m_hasRadioRawCap = true;
    m_switchSm =
        mr::ProtocolSwitchStateMachine{cfg.initialProtocol, cfg.initialRegion, cfg.initialPreset};
    m_airtimeTracker.reconfigure_region(cfg.initialRegion, true);
    m_modulation = mr::modulation_for_preset(cfg.initialPreset);
    m_centerFreqHz = mr::default_center_frequency_for_preset(cfg.initialRegion, cfg.initialPreset);
    const auto band = mr::regulatory_band_for(cfg.initialRegion);
    m_txPowerDbm = band.clamp_sx1262_tx_power_dbm(band.max_regulatory_eirp_dbm);
    return fnd::Status::ok();
}

std::uint16_t MeshDaemon::ParkInactiveFrames(mr::MeshProtocolKind nextProto)
{
    std::size_t kept = 0U;
    std::uint16_t parked = 0U;
    for (std::size_t i = 0U; i < m_txCount; ++i)
        if (m_txQueue[i].protocol != nextProto && m_parkedCount < kMaxParkedQueue)
            m_parkedQueue[m_parkedCount++] = m_txQueue[i], ++parked;
        else
            m_txQueue[kept++] = m_txQueue[i];
    m_txCount = kept;
    return parked;
}

void MeshDaemon::PromoteParkedFrames(mr::MeshProtocolKind activeProto, std::uint64_t nowMs)
{
    std::size_t kept = 0U;
    for (std::size_t i = 0U; i < m_parkedCount; ++i)
        if (m_parkedQueue[i].protocol == activeProto && m_txCount < kMaxTxQueue)
            (m_txQueue[m_txCount] = m_parkedQueue[i]).readyAtMs = nowMs, ++m_txCount;
        else
            m_parkedQueue[kept++] = m_parkedQueue[i];
    m_parkedCount = kept;
}

fnd::Expected<mr::ProtocolSwitchTimingReport>
MeshDaemon::HotSwitch(mr::MeshProtocolKind targetProto, mr::RadioRegionCode targetRegion,
                      mr::ModemPresetKind targetPreset, fnd::MonotonicTime t0) noexcept
{
    if (const auto st = CheckCapability(); !st.is_ok())
        return fnd::unexpected(st);
    const auto band = mr::regulatory_band_for(targetRegion);
    const auto mod = mr::modulation_for_preset(targetPreset);
    const auto freqHz = mr::default_center_frequency_for_preset(targetRegion, targetPreset);
    if (!band.is_configured() || !mod.validate().is_ok() ||
        !band.permits_channel(freqHz, mod.bandwidth_hz))
        return fnd::unexpected(
            mr::make_mesh_radio_status(band.is_configured() ? mr::MeshRadioError::FrequencyOutOfBand
                                                            : mr::MeshRadioError::RegionUnset));
    if (const auto st = m_switchSm.begin_switch(targetProto, targetRegion, targetPreset, t0);
        !st.is_ok())
        return fnd::unexpected(st);
    const auto t1 = t0 + fnd::Duration::from_microseconds(150);
    const auto t2 = t1 + fnd::Duration::from_microseconds(250);
    const auto t3 = t2 + fnd::Duration::from_microseconds(400);
    const auto s1 = m_switchSm.advance_to_persisting_context(t1, ParkInactiveFrames(targetProto));
    const auto s2 = s1.is_ok() ? m_switchSm.advance_to_reconfiguring_modem(t2) : s1;
    if (!s2.is_ok())
        return m_switchSm.fail_switch(s2, t2), m_switchSm.settle_to_idle(), fnd::unexpected(s2);
    const auto prevMod = m_modulation;
    const auto prevFreq = m_centerFreqHz;
    const auto prevPower = m_txPowerDbm;
    const auto prevRegion = m_airtimeTracker.band().region;
    const auto prevProto = ActiveProtocol();
    m_modulation = mod;
    m_centerFreqHz = freqHz;
    m_txPowerDbm = band.clamp_sx1262_tx_power_dbm(band.max_regulatory_eirp_dbm);
    if (targetRegion != prevRegion)
        m_airtimeTracker.reconfigure_region(targetRegion, true);
    if (m_pipe != nullptr && !m_pipe->UpdateEndpointRf(m_pipeEndpointId, CurrentRfParams()).is_ok())
    {
        m_modulation = prevMod;
        m_centerFreqHz = prevFreq;
        m_txPowerDbm = prevPower;
        if (targetRegion != prevRegion)
            m_airtimeTracker.reconfigure_region(prevRegion, true);
        PromoteParkedFrames(prevProto, t2.milliseconds());
        m_switchSm.fail_switch(fnd::Status{fnd::StatusCode::HardwareFault}, t2);
        m_switchSm.settle_to_idle();
        return fnd::unexpected(fnd::Status{fnd::StatusCode::HardwareFault});
    }
    const auto s3 = m_switchSm.advance_to_restoring_session(t3);
    if (!s3.is_ok())
        return m_switchSm.fail_switch(s3, t3), m_switchSm.settle_to_idle(), fnd::unexpected(s3);
    PromoteParkedFrames(targetProto, t3.milliseconds());
    auto report = m_switchSm.complete_switch(t3 + fnd::Duration::from_microseconds(200));
    m_switchSm.settle_to_idle();
    m_switchCount += report.has_value() ? 1U : 0U;
    return report;
}

fnd::Expected<mr::PacketId> MeshDaemon::QueueDirectTextForProtocol(mr::MeshProtocolKind proto,
                                                                   std::uint32_t recipient,
                                                                   std::string_view text,
                                                                   bool wantAck, std::uint8_t hops,
                                                                   std::uint64_t nowMs) noexcept
{
    if (const auto st = CheckCapability(); !st.is_ok())
        return fnd::unexpected(st);
    const std::size_t maxText = (proto == mr::MeshProtocolKind::MeshCore)
                                    ? mr::MeshCoreDirectEnvelope::kMaxTextBytes
                                    : (mr::MeshtasticCodec::kMaxPayloadBytes - 2U);
    if (recipient == 0U || text.empty() || !mr::MeshCoreCodec::IsValidUtf8(text) ||
        text.size() > maxText)
        return fnd::unexpected(text.size() > maxText
                                   ? mr::make_mesh_radio_status(mr::MeshRadioError::PayloadTooLarge)
                                   : fnd::Status{fnd::StatusCode::InvalidArgument});
    const auto air = mr::calculate_packet_airtime_milliseconds(m_modulation, text.size() + 20U);
    MeshQueuedTx item{proto, m_nextPacketId++, recipient, hops, wantAck, false, 0U, air, nowMs, {}};
    if (!item.utf8Text.assign(text))
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    const bool active = (proto == ActiveProtocol());
    auto& count = active ? m_txCount : m_parkedCount;
    const std::size_t capacity = active ? kMaxTxQueue : kMaxParkedQueue;
    if (count >= capacity)
        return fnd::unexpected(fnd::Status{fnd::StatusCode::QueueFull});
    (active ? m_txQueue[count++] : m_parkedQueue[count++]) = item;
    if (wantAck)
        if (const auto st =
                m_ackTracker.Track(mr::PacketId{item.packetId}, proto,
                                   mr::NodeIdentity::from_node_number32(recipient), nowMs);
            !st.is_ok())
            return fnd::unexpected(st);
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
        return enc.error();
    outLen = *enc;
    return fnd::Status::ok();
}

fnd::Status MeshDaemon::TransmitFrame(const MeshQueuedTx& tx, std::uint64_t nowMs) noexcept
{
    const fnd::MonotonicTime monoNow{nowMs * 1000000ULL};
    if (!tx.isAck && !m_airtimeTracker.can_transmit(tx.estimatedAirtimeMs, monoNow))
        return mr::make_mesh_radio_status(mr::MeshRadioError::DutyCycleExhausted);
    std::array<std::uint8_t, mr::MeshCoreCodec::kMaxFrameBytes> wire{};
    std::size_t wireLen = 0U;
    if (const auto st = EncodeTxBytes(tx, wire, wireLen); !st.is_ok())
        return st;
    if (const auto st =
            m_airtimeTracker.record_transmission(tx.estimatedAirtimeMs, monoNow, tx.isAck);
        !st.is_ok())
        return st;
    if (m_pipe != nullptr)
        if (const auto st = m_pipe->Transmit(m_pipeEndpointId, CurrentRfParams(),
                                             std::span<const std::uint8_t>{wire.data(), wireLen});
            !st.is_ok())
            return st;
    ++m_txFramesSent;
    return fnd::Status::ok();
}

fnd::Status MeshDaemon::ProcessNextTx(std::uint64_t nowMs) noexcept
{
    fnd::Status deferredStatus = fnd::Status::ok();
    for (std::size_t i = 0U; i < m_txCount; ++i)
    {
        MeshQueuedTx& tx = m_txQueue[i];
        if (tx.protocol != ActiveProtocol() || nowMs < tx.readyAtMs)
            continue;
        if (m_pipe != nullptr && m_pipe->IsChannelBusy(m_pipeEndpointId))
        {
            tx.cadBackoffs = (tx.cadBackoffs < kMaxCadBackoffs)
                                 ? static_cast<std::uint8_t>(tx.cadBackoffs + 1U)
                                 : tx.cadBackoffs;
            tx.readyAtMs = nowMs + (25ULL << tx.cadBackoffs);
            ++m_cadBackoffCount;
            continue;
        }
        if (const auto st = TransmitFrame(tx, nowMs); !st.is_ok())
        {
            if (deferredStatus.is_ok())
                deferredStatus = st;
            continue;
        }
        for (std::size_t j = i + 1U; j < m_txCount; ++j)
            m_txQueue[j - 1U] = m_txQueue[j];
        --m_txCount;
        return fnd::Status::ok();
    }
    return deferredStatus;
}

void MeshDaemon::AcceptIncomingText(mr::MeshProtocolKind proto, std::uint32_t sender,
                                    std::uint32_t pktId, std::string_view text, bool wantAck,
                                    const PipeRxFrame& frame, std::uint8_t hops,
                                    std::uint64_t nowMs) noexcept
{
    auto& dedup = (proto == mr::MeshProtocolKind::MeshCore) ? m_meshCoreDedup : m_meshtasticDedup;
    if (!dedup.Observe(sender, pktId, nowMs))
        return void(++m_duplicatesDropped);
    mr::NodeRecord rec{};
    rec.identity = mr::NodeIdentity::from_node_number32(sender);
    rec.protocol = proto;
    rec.hops_away = hops;
    rec.last_heard_utc = api::system::UtcTimestamp{static_cast<std::int64_t>(nowMs / 1000ULL)};
    rec.last_rssi_dbm = frame.rssiDbm;
    rec.last_snr_quarter_db = frame.snrQuarterDb;
    MeshReceivedText msg{proto, pktId,   sender, frame.rssiDbm, frame.snrQuarterDb,
                         hops,  wantAck, {}};
    if (!msg.utf8Text.assign(text))
        return;
    static_cast<void>(m_nodeDirectory.Upsert(rec));
    PushRing(m_inbox, m_inboxHead, m_inboxCount, msg);
    ++m_rxFramesAccepted;
    if (wantAck && m_txCount < kMaxTxQueue)
        m_txQueue[m_txCount++] =
            MeshQueuedTx{proto, pktId, sender, 3U, false, true, 0U, 20U, nowMs, {}};
}

void MeshDaemon::HandleMeshCoreRx(const PipeRxFrame& frame, std::uint64_t nowMs) noexcept
{
    std::uint8_t hops = 0U;
    const auto env = mr::MeshCoreCodec::DecodeDirectWire(frame.DataSpan(), hops);
    if (!env.has_value())
        return void(++m_rxCrcErrors);
    if (env->recipientNode32 != m_localNodeNum)
        return;
    if (!env->IsAck())
        return AcceptIncomingText(mr::MeshProtocolKind::MeshCore, env->senderNode32, env->packetId,
                                  env->TextView(), env->WantAck(), frame, hops, nowMs);
    if (const auto rcpt = m_ackTracker.Acknowledge(
            mr::PacketId{env->packetId}, mr::NodeIdentity::from_node_number32(env->senderNode32),
            frame.rssiDbm, frame.snrQuarterDb, nowMs);
        rcpt.has_value())
        PushRing(m_receipts, m_receiptHead, m_receiptCount, *rcpt);
}

void MeshDaemon::HandleMeshtasticRx(const PipeRxFrame& frame, std::uint64_t nowMs) noexcept
{
    mr::MeshtasticPacket pkt{};
    std::uint8_t port = 0U;
    std::uint8_t hops = 0U;
    const auto body = mr::MeshtasticCodec::DecodePortWire(frame.DataSpan(), pkt, port, hops);
    if (!body.has_value())
        return void(++m_rxCrcErrors);
    if (pkt.toNode != m_localNodeNum && pkt.toNode != mr::kBroadcastNodeNumber32)
        return;
    if (port == mr::MeshtasticCodec::kPortRoutingAck)
    {
        if (const auto rcpt = m_ackTracker.Acknowledge(
                mr::PacketId{pkt.packetId}, mr::NodeIdentity::from_node_number32(pkt.fromNode),
                frame.rssiDbm, frame.snrQuarterDb, nowMs);
            rcpt.has_value())
            PushRing(m_receipts, m_receiptHead, m_receiptCount, *rcpt);
    }
    else if (port == mr::MeshtasticCodec::kPortTextMessage)
        AcceptIncomingText(mr::MeshProtocolKind::Meshtastic, pkt.fromNode, pkt.packetId,
                           {reinterpret_cast<const char*>(body->data()), body->size()},
                           pkt.flags.wantAck && pkt.toNode == m_localNodeNum, frame, hops, nowMs);
}

void MeshDaemon::ProcessRxQueue(std::uint64_t nowMs) noexcept
{
    for (PipeRxFrame frame{}; m_pipe != nullptr;)
    {
        const auto has = m_pipe->Receive(m_pipeEndpointId, frame);
        if (!has.has_value() || !*has)
            break;
        if (frame.crcError)
        {
            ++m_rxCrcErrors;
            continue;
        }
        (ActiveProtocol() == mr::MeshProtocolKind::MeshCore) ? HandleMeshCoreRx(frame, nowMs)
                                                             : HandleMeshtasticRx(frame, nowMs);
    }
}

fnd::Status MeshDaemon::Pump(std::uint64_t nowMs) noexcept
{
    if (const auto st = CheckCapability(); !st.is_ok())
        return st;
    mr::DeliveryReceipt rcpt{};
    for (std::size_t k = 0U; k < mr::AckTracker::kCapacity; ++k)
    {
        const auto act = m_ackTracker.PollRetryOrExpire(nowMs, rcpt);
        if (act == mr::AckPollAction::None)
            break;
        if (act == mr::AckPollAction::Exhausted)
            PushRing(m_receipts, m_receiptHead, m_receiptCount, rcpt);
    }
    const auto txSt = ProcessNextTx(nowMs);
    ProcessRxQueue(nowMs);
    return txSt;
}

} // namespace gbx::environment::mesh_radio_service
