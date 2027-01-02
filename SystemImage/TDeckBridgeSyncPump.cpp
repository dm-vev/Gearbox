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
    m_pinValidator.SetRequireClockSync(false);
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
    if (hostPart.empty() || hostPort.size() > 63U || authToken.size() > 79U)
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
    m_control.clear();
    (void)m_authToken.assign(authToken);
    ResetTransport();
    return fnd::Status::ok();
}

void TDeckBridgeSyncPump::Tick(std::uint64_t nowMs, std::uint64_t, bool) noexcept
{
    m_nowMs = nowMs;
    ServiceDisk(nowMs);
    using State = sync_svc::BurstSyncState;
    // A sleeping device can skip the entire cooldown. Retire the old session before
    // Tick can move the completed burst back to Idle.
    if (m_tcpConnecting && m_syncFsm.State() == State::Cooldown)
    {
        CloseTransport(nowMs);
    }
    if (!m_syncFsm.Tick(nowMs).is_ok() ||
        (m_tcpConnecting &&
         (m_tcp.State() == net::TcpState::Closed || m_tcp.State() == net::TcpState::CloseWait)))
    {
        CloseTransport(nowMs);
        return;
    }
    if (!m_initialized || !m_wifiConnected || !m_linkTx || !HasAuthToken() || nowMs < m_retryAt ||
        m_syncFsm.State() == State::Cooldown)
    {
        return;
    }
    if (m_tcpConnecting && !RetrySegment(nowMs))
    {
        CloseTransport(nowMs);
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
        if (!m_control.empty())
            st = SendControl(nowMs);
        else if (m_syncFsm.State() == State::Syncing)
        {
            st = SendPull(nowMs);
        }
        else if (m_syncFsm.State() == State::Flushing)
        {
            if (m_dirty || m_confirming || !m_loaded)
                return;
            st = FlushPendingOutbox(nowMs);
        }
    }
    if (!st.is_ok())
    {
        CloseTransport(nowMs);
    }
}

fnd::Status TDeckBridgeSyncPump::StartTcpConnect(std::uint64_t nowMs) noexcept
{
    if (m_psramScratch.size() < kMinPsramScratchBytes)
    {
        return fnd::StatusCode::BufferTooSmall;
    }
    if (m_nextSeqId > UINT32_MAX - 128U)
        m_nextSeqId = 1;
    std::array<std::uint8_t, 6U> rnd{};
    bridge::FillTrngBytes(nowMs ^ 0x5A3C96C3ULL, rnd);
    m_localPort = static_cast<std::uint16_t>(
        49152U + (((static_cast<std::uint16_t>(rnd[0]) << 8U) | rnd[1]) & 0x3FFFU));
    const std::uint32_t isn =
        (static_cast<std::uint32_t>(rnd[2]) << 24U) | (static_cast<std::uint32_t>(rnd[3]) << 16U) |
        (static_cast<std::uint32_t>(rnd[4]) << 8U) | static_cast<std::uint32_t>(rnd[5]);
    auto segOut = TxSegment();
    const auto synLen = m_tcp.InitiateConnect(m_netif.Config().localIp, m_localPort, m_serverIp,
                                              m_serverPort, isn, nowMs, segOut);
    if (!synLen.has_value())
    {
        return synLen.error();
    }
    m_tcpConnecting = true;
    return Transmit(segOut.first(*synLen), nowMs);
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
    return Transmit(TxSegment().first(*len), nowMs);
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
        q.after = m_inbox->Position(q.data);
        q.cursor = m_inbox->Cursor(q.data);
        return Send(sync_svc::TelegramSyncBackend::BuildPullDigestsFrame(q.sequence, q.cursor, 10,
                                                                         TxFrame(), q.after),
                    nowMs);
    }
    // Honor a manual refresh between requests, leaving the current burst deadline intact.
    if (m_mailRefresh)
        m_pull = 1;
    if (m_pull == 1)
    {
        m_mailRefresh = false;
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
    if (q.localFeed && !q.target)
    {
        m_inbox->Report("Unknown RSS feed");
        return FinishRequest({}, nowMs);
    }
    q.after = q.target ? UINT64_MAX : m_inbox->Position(q.data);
    return Send(sync_svc::RssSyncBackend::BuildSyncItemsFrame(q.sequence, q.target != 0, q.target,
                                                              q.refresh, 0, 16, TxFrame(), q.after),
                nowMs);
}

} // namespace gbx::system_image
