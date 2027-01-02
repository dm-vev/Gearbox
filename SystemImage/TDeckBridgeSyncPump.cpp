/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckBridgeSyncPump.cpp
 *
 * Live CompanionBridge TLS 1.3 burst-sync client targeting
 * `198.244.165.114:8443` with strict SPKI SHA-256 certificate pinning,
 * hardware TRNG nonces, TLS 1.3 AEAD record sealing, and little-endian `GRBX`
 * framing (`BridgeFrameCodec`). Helpers live in `TDeckBridgeSyncCodec.cpp`.
 */

#include "TDeckBridgeSyncPump.hpp"

#include "TDeckBridgeEndpoint.hpp"
#include "gbx/Environment/CompanionSyncService/TelegramMailBackends.hpp"

namespace gbx::system_image
{
namespace
{

namespace fnd = gbx::foundation;
namespace cmp = gbx::api::companion;
namespace net = gbx::api::networking;
namespace sync_svc = gbx::environment::companion_sync_service;

} // namespace

TDeckBridgeSyncPump::TDeckBridgeSyncPump(TDeckLiveServices& services) noexcept
    : m_services(services)
    , m_syncFsm(services.Outbox())
{
}

fnd::Status TDeckBridgeSyncPump::Initialize() noexcept
{
    m_pinValidator.Clear();
    net::SpkiSha256Digest pin{};
    if (!DecodeSpkiPinBase64(kDefaultSpkiPinBase64, pin))
    {
        return fnd::StatusCode::MalformedPayload;
    }
    if (const auto st = m_pinValidator.AddPin(pin, false); !st.is_ok())
    {
        return st;
    }
    m_pinValidator.SetRequireClockSync(true);
    (void)m_host.assign(kDefaultHost);
    (void)m_endpointText.assign(kDefaultHostPort);
    m_serverIp = net::Ipv4Address{198U, 244U, 165U, 114U};
    m_serverPort = kDefaultPort;
    m_initialized = true;
    return fnd::Status::ok();
}

fnd::Status TDeckBridgeSyncPump::ConfigureEndpoint(std::string_view hostPort,
                                                   std::string_view authToken) noexcept
{
    if (hostPort == m_endpointText.view() && authToken == m_authToken.view())
    {
        return fnd::Status::ok();
    }
    std::string_view hostPart = hostPort;
    std::uint16_t port = kDefaultPort;
    if (const std::size_t colon = hostPort.rfind(':'); colon != std::string_view::npos)
    {
        hostPart = hostPort.substr(0U, colon);
        if (!bridge::ParsePort(hostPort.substr(colon + 1U), port))
        {
            return fnd::StatusCode::InvalidArgument;
        }
    }
    if (hostPart.empty() || hostPort.size() > 63U || authToken.size() > 63U)
    {
        return fnd::StatusCode::InvalidArgument;
    }
    net::Ipv4Address parsed{};
    if (!ParseIpv4(hostPart, parsed))
    {
        return fnd::StatusCode::InvalidArgument;
    }
    (void)m_host.assign(hostPart);
    (void)m_endpointText.assign(hostPort);
    m_serverPort = port;
    m_serverIp = parsed;
    (void)m_authToken.assign(authToken);
    ResetTransport();
    return fnd::Status::ok();
}

void TDeckBridgeSyncPump::UpdateWifiLink(bool connected, std::int8_t rssiDbm,
                                         net::Ipv4Address localIp,
                                         net::Ipv4Address gateway) noexcept
{
    m_wifiConnected = connected;
    m_wifiRssiDbm = rssiDbm;
    if (!connected)
    {
        ResetTransport();
        m_netif = net::BareMetalNetif{};
        return;
    }
    net::NetifConfig cfg = m_netif.Config();
    cfg.localIp = localIp;
    cfg.gateway = gateway;
    m_netif.Configure(cfg);
}

void TDeckBridgeSyncPump::ResetTransport() noexcept
{
    if (m_inbox && m_pending.entry)
    {
        m_inbox->Failed(m_pending);
    }
    m_pending = {};
    m_recordBytes = m_assemblyBytes = 0;
    m_pull = m_changes = 0;
    m_skipChanges = false;
    m_retryAt = 0;
    m_tcp = {};
    if (m_psramScratch.size() >= kTcpRxRingBytes)
    {
        m_tcp.AttachRxBuffer(m_psramScratch.first(kTcpRxRingBytes));
    }
    if (m_syncFsm.State() != sync_svc::BurstSyncState::Cooldown)
    {
        m_syncFsm.Reset(0);
    }
    m_bridgeConnected = m_tcpConnecting = false;
    m_tlsRecord.Wipe();
    m_tlsHandshake.Wipe();
}

void TDeckBridgeSyncPump::Abort(std::uint64_t nowMs) noexcept
{
    if (m_pending.entry)
    {
        if (!m_syncFsm.OnItemFailed(m_pending.entry, nowMs).is_ok())
        {
            (void)m_services.Outbox().RecordFailure(m_pending.entry, nowMs);
        }
    }
    if (m_linkTx && m_tcp.State() == net::TcpState::Established)
    {
        const auto fin = m_tcp.InitiateClose(nowMs, TxSegment());
        if (fin)
        {
            (void)m_linkTx(m_linkTxCtx, TxSegment().first(*fin));
        }
    }
    ResetTransport();
    m_retryAt = nowMs + m_syncFsm.Config().cooldownMs;
}

void TDeckBridgeSyncPump::Tick(std::uint64_t nowMs, std::uint64_t, bool) noexcept
{
    m_nowMs = nowMs;
    using State = sync_svc::BurstSyncState;
    if (!m_syncFsm.Tick(nowMs).is_ok() ||
        (m_tcpConnecting &&
         (m_tcp.State() == net::TcpState::Closed || m_tcp.State() == net::TcpState::CloseWait)))
    {
        Abort(nowMs);
        return;
    }
    if (!m_initialized || !m_wifiConnected || !m_linkTx || !HasAuthToken() || nowMs < m_retryAt)
    {
        return;
    }
    if (m_syncFsm.State() == State::Cooldown)
    {
        if (m_tcpConnecting)
        {
            Abort(nowMs);
        }
        return;
    }
    if (m_syncFsm.State() == State::Idle && !m_syncFsm.RequestBurst(nowMs, true).is_ok())
    {
        return;
    }
    fnd::Status st = fnd::Status::ok();
    if (!m_tcpConnecting)
    {
        st = StartTcpConnect(nowMs);
    }
    else if (m_tcp.State() == net::TcpState::Established &&
             m_tlsHandshake.State() == net::Tls13HandshakeState::Initial &&
             !m_tlsRecord.IsInitialized())
    {
        st = StartTlsClientHello(nowMs);
    }
    else if (m_pending.op.empty() && m_bridgeConnected)
    {
        if (m_syncFsm.State() == State::Syncing)
        {
            st = SendPull(nowMs);
        }
        else if (m_syncFsm.State() == State::Flushing)
        {
            st = FlushPendingOutbox(nowMs);
        }
    }
    if (!st.is_ok())
    {
        Abort(nowMs);
    }
}

fnd::Status TDeckBridgeSyncPump::StartTcpConnect(std::uint64_t nowMs) noexcept
{
    if (m_psramScratch.size() < kMinPsramScratchBytes)
    {
        return fnd::StatusCode::BufferTooSmall;
    }
    auto segOut = TxSegment();
    const auto synLen =
        m_tcp.InitiateConnect(m_netif.Config().localIp, m_localPort++, m_serverIp, m_serverPort,
                              static_cast<std::uint32_t>(nowMs ^ 0xA5A55A5AU), nowMs, segOut);
    if (!synLen.has_value())
    {
        return synLen.error();
    }
    m_tcpConnecting = true;
    return (m_linkTx != nullptr) ? m_linkTx(m_linkTxCtx, segOut.subspan(0U, synLen.value()))
                                 : fnd::Status::ok();
}

fnd::Status TDeckBridgeSyncPump::StartTlsClientHello(std::uint64_t nowMs) noexcept
{
    std::array<std::uint8_t, net::Tls13Handshake::kRandomBytes> clientRandom{};
    std::array<std::uint8_t, net::X25519Agreement::kKeyBytes> ephPriv{};
    bridge::FillTrngBytes(nowMs ^ 0x13579BDFULL, clientRandom);
    bridge::FillTrngBytes(nowMs ^ 0x2468ACE0ULL, ephPriv);
    const auto n =
        m_tlsHandshake.BuildClientHello(m_host.view(), clientRandom, ephPriv, TxRecord());
    return n ? SendSegment(TxRecord().first(*n), nowMs) : n.error();
}

fnd::Status TDeckBridgeSyncPump::SendSegment(bridge::Bytes data, std::uint64_t nowMs) noexcept
{
    const auto len = m_tcp.BuildDataSegment(data, nowMs, TxSegment());
    if (!len)
    {
        return len.error();
    }
    return m_linkTx(m_linkTxCtx, TxSegment().first(*len));
}

fnd::Status TDeckBridgeSyncPump::Send(bridge::Length length, std::uint64_t nowMs) noexcept
{
    if (!length)
    {
        return length.error();
    }
    const auto n = m_tlsRecord.SealRecord(net::TlsContentType::ApplicationData,
                                          TxFrame().first(*length), TxRecord());
    return n ? SendSegment(TxRecord().first(*n), nowMs) : n.error();
}

fnd::Status TDeckBridgeSyncPump::SendHello(std::uint64_t nowMs) noexcept
{
    m_pending = {"hello", bridge::Type::HelloAck, m_nextSeqId++};
    return Send(bridge::BuildControl(m_pending, m_authToken.view(), TxFrame()), nowMs);
}

fnd::Status TDeckBridgeSyncPump::SendPull(std::uint64_t nowMs) noexcept
{
    using bridge::Type;
    if (!m_inbox)
    {
        return fnd::StatusCode::InvalidState;
    }
    auto& q = m_pending;
    if (m_pull == 0)
    {
        q = {"tg_pull_digests", Type::TelegramDigest, m_nextSeqId++};
        q.cursor = m_inbox->Cursor(q.data);
        return Send(sync_svc::TelegramSyncBackend::BuildPullDigestsFrame(q.sequence, q.cursor, 10,
                                                                         TxFrame()),
                    nowMs);
    }
    if (m_pull == 1)
    {
        q = {"mail_pull_digests", Type::MailDigest, m_nextSeqId++};
        q.cursor = m_inbox->Cursor(q.data);
        return Send(bridge::BuildControl(q, {}, TxFrame()), nowMs);
    }
    if (!m_skipChanges && m_changes < 16)
    {
        const auto change = m_inbox->NextChange();
        if (change.local)
        {
            q = {change.remote ? "rss_remove_feed" : "rss_add_feed", Type::OutboxAck,
                 m_nextSeqId++};
            q.localFeed = change.local;
            q.target = change.remote;
            ++m_changes;
            return Send(bridge::BuildControl(q, change.url, TxFrame()), nowMs);
        }
    }
    if (m_pull > 2 && !m_rssRefreshCount)
    {
        return m_syncFsm.OnDeltasSynced(nowMs);
    }
    q = {"rss_pull_items", Type::RssItem, m_nextSeqId++};
    q.refresh = m_rssRefreshCount > 0;
    q.localFeed = q.refresh ? m_refresh[0] : 0;
    q.target = m_inbox->RemoteFeed(q.localFeed);
    return Send(sync_svc::RssSyncBackend::BuildSyncItemsFrame(q.sequence, q.target != 0, q.target,
                                                              q.refresh, 0, 16, TxFrame()),
                nowMs);
}

fnd::Status TDeckBridgeSyncPump::FlushPendingOutbox(std::uint64_t nowMs) noexcept
{
    using Kind = sync_svc::OutboxEntryKind;
    const auto* item = m_syncFsm.NextPendingToFlush(nowMs);
    if (!item)
    {
        return m_syncFsm.CompleteFlushIfEmpty(nowMs);
    }
    const bool ai = item->kind == Kind::AiPrompt;
    m_pending = {ai                              ? "ai_complete"
                 : item->kind == Kind::MailDraft ? "mail_send"
                                                 : "tg_send",
                 ai ? bridge::Type::AiChunk : bridge::Type::OutboxAck, m_nextSeqId++, item->id};
    if (item->kind == Kind::MailDraft)
    {
        for (auto link : m_mailQueue)
        {
            if (link.entry == item->id)
            {
                m_pending.target = link.queueId;
            }
        }
    }
    if (!bridge::ReadTarget(*item, m_pending))
    {
        return fnd::StatusCode::MalformedPayload;
    }
    return Send(cmp::BridgeFrameCodec::Encode(bridge::Type::OutboxPush, m_pending.sequence,
                                              item->PayloadSpan(), TxFrame()),
                nowMs);
}

} // namespace gbx::system_image
