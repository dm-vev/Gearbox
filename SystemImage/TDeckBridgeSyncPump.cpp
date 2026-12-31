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

#include "gbx/Api/Security/CryptoBackendHook.hpp"
#include "gbx/Environment/CompanionSyncService/TelegramMailBackends.hpp"

namespace gbx::system_image
{
namespace
{

namespace fnd = gbx::foundation;
namespace cmp = gbx::api::companion;
namespace net = gbx::api::networking;
namespace sec = gbx::api::security;
namespace sync_svc = gbx::environment::companion_sync_service;

[[nodiscard]] bool ParsePort(std::string_view text, std::uint16_t& outPort) noexcept
{
    std::uint32_t value = 0U;
    for (const char c : text)
    {
        if (c < '0' || c > '9')
        {
            return false;
        }
        value = (value * 10U) + static_cast<std::uint32_t>(c - '0');
    }
    if (text.empty() || text.size() > 5U || value == 0U || value > 65535U)
    {
        return false;
    }
    outPort = static_cast<std::uint16_t>(value);
    return true;
}

void FillTrngBytes(std::uint64_t hostSeed, std::span<std::uint8_t> dst) noexcept
{
    const auto* backend = sec::ActiveCryptoBackend();
    std::size_t off = 0U;
    while (off < dst.size() && backend != nullptr && backend->trngWordFn != nullptr)
    {
        std::uint32_t word = 0U;
        if (!backend->trngWordFn(backend->context, &word))
        {
            break;
        }
        for (std::size_t b = 0U; b < 4U && off < dst.size(); ++b)
        {
            dst[off++] = static_cast<std::uint8_t>((word >> (b * 8U)) & 0xFFU);
        }
    }
    std::uint64_t state = hostSeed ^ 0x9E3779B97F4A7C15ULL;
    while (off < dst.size())
    {
        state ^= state << 13U;
        state ^= state >> 7U;
        state ^= state << 17U;
        dst[off++] = static_cast<std::uint8_t>(state & 0xFFU);
    }
}

} // namespace

TDeckBridgeSyncPump::TDeckBridgeSyncPump(TDeckLiveServices& services) noexcept
    : m_services(services)
    , m_syncFsm(services.Outbox())
{
}

fnd::Status TDeckBridgeSyncPump::BindPsramScratch(std::span<std::uint8_t> psramScratch) noexcept
{
    if (psramScratch.size() < kMinPsramScratchBytes)
    {
        return fnd::StatusCode::BufferTooSmall;
    }
    m_psramScratch = psramScratch;
    m_tcp.AttachRxBuffer(m_psramScratch.subspan(0U, kTcpRxRingBytes));
    return fnd::Status::ok();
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
    std::string_view hostPart = hostPort;
    std::uint16_t port = kDefaultPort;
    if (const std::size_t colon = hostPort.rfind(':'); colon != std::string_view::npos)
    {
        hostPart = hostPort.substr(0U, colon);
        if (!ParsePort(hostPort.substr(colon + 1U), port))
        {
            return fnd::StatusCode::InvalidArgument;
        }
    }
    if (hostPart.empty() || !m_host.assign(hostPart) || !m_endpointText.assign(hostPort))
    {
        return fnd::StatusCode::InvalidArgument;
    }
    m_serverPort = port;
    net::Ipv4Address parsed{};
    if (ParseIpv4(hostPart, parsed))
    {
        m_serverIp = parsed;
    }
    if (!authToken.empty() && !m_authToken.assign(authToken))
    {
        return fnd::StatusCode::BufferTooSmall;
    }
    if (authToken.empty())
    {
        m_authToken.clear();
    }
    m_syncPullRequested = false;
    ResetSessionState();
    return fnd::Status::ok();
}

fnd::Status TDeckBridgeSyncPump::ConfigureSpkiPin(std::string_view base64Pin) noexcept
{
    net::SpkiSha256Digest pin{};
    if (!DecodeSpkiPinBase64(base64Pin, pin))
    {
        return fnd::StatusCode::MalformedPayload;
    }
    m_pinValidator.Clear();
    const auto st = m_pinValidator.AddPin(pin, false);
    m_pinValidator.SetRequireClockSync(false);
    return st;
}

void TDeckBridgeSyncPump::UpdateWifiLink(bool connected, std::int8_t rssiDbm,
                                         net::Ipv4Address localIp,
                                         net::Ipv4Address gateway) noexcept
{
    m_wifiConnected = connected;
    m_wifiRssiDbm = rssiDbm;
    if (!connected)
    {
        ResetSessionState();
        return;
    }
    net::NetifConfig cfg = m_netif.Config();
    cfg.localIp = localIp;
    cfg.gateway = gateway;
    m_netif.Configure(cfg);
    if (!m_authToken.empty() && !m_bridgeConnected)
    {
        m_syncPullRequested = true;
    }
}

void TDeckBridgeSyncPump::Tick(std::uint64_t nowMs, std::uint64_t /*utcEpochSeconds*/,
                               bool /*clockSynced*/) noexcept
{
    m_lastNowMs = nowMs;
    (void)m_syncFsm.Tick(nowMs);
    if (!m_initialized || !m_wifiConnected)
    {
        return;
    }
    if (!m_bridgeConnected && m_tcpConnecting &&
        m_syncFsm.State() != sync_svc::BurstSyncState::Connecting)
    {
        ResetSessionState();
    }
    if (m_bridgeConnected && !m_helloAcked &&
        m_syncFsm.State() != sync_svc::BurstSyncState::Syncing &&
        m_syncFsm.State() != sync_svc::BurstSyncState::Flushing)
        ResetSessionState(), m_syncPullRequested = true;
    if (m_bridgeConnected && (m_tcp.State() == net::TcpState::Closed ||
                              m_tcp.State() == net::TcpState::CloseWait))
    {
        ResetSessionState();
        m_syncFsm.Reset(nowMs);
        m_syncPullRequested = true;
    }
    if (m_syncFsm.State() == sync_svc::BurstSyncState::Idle &&
        (!m_services.Outbox().IsEmpty() || m_syncPullRequested))
    {
        (void)m_syncFsm.RequestBurst(nowMs, true);
    }
    if (m_syncFsm.State() == sync_svc::BurstSyncState::Connecting && !m_tcpConnecting &&
        m_tcp.State() == net::TcpState::Closed)
    {
        (void)StartTcpConnect(nowMs);
    }
    if (m_tcp.State() == net::TcpState::SynSent && m_tcp.NeedsRetransmit(nowMs) &&
        m_linkTx != nullptr && m_psramScratch.size() >= kMinPsramScratchBytes)
    {
        auto synOut = m_psramScratch.subspan(kTcpRxRingBytes, 256U);
        if (const auto rLen = m_tcp.RetransmitSyn(nowMs, synOut); rLen.has_value())
            (void)m_linkTx(m_linkTxCtx, synOut.subspan(0U, rLen.value()));
    }
    if (m_tcp.State() == net::TcpState::Established &&
        m_tlsHandshake.State() == net::Tls13HandshakeState::Initial)
    {
        (void)StartTlsClientHello(nowMs);
    }
    if (m_syncFsm.State() == sync_svc::BurstSyncState::Flushing && m_bridgeConnected &&
        m_helloAcked && m_inFlightEntryId == 0ULL)
    {
        FlushPendingOutbox(nowMs);
    }
}

fnd::Status TDeckBridgeSyncPump::QueueTelegramReply(std::int64_t dialogId, std::int64_t messageId,
                                                    std::string_view textUtf8,
                                                    std::uint64_t nowMs) noexcept
{
    return EnqueueTaggedPayload(sync_svc::OutboxEntryKind::TelegramReply,
                                static_cast<std::uint32_t>(dialogId & 0xFFFFFFFFLL),
                                static_cast<std::uint32_t>(messageId & 0xFFFFFFFFLL), textUtf8,
                                nowMs);
}

fnd::Status TDeckBridgeSyncPump::QueueMailDraft(std::uint32_t /*queueId*/,
                                                std::string_view recipient,
                                                std::string_view subject, std::string_view body,
                                                std::uint64_t nowMs) noexcept
{
    const auto q = sync_svc::MailSyncBackend::QueueOfflineDraft(m_services.Outbox(), 0U, recipient,
                                                                subject, body, nowMs);
    return q.has_value() ? fnd::Status::ok() : q.error();
}

fnd::Status TDeckBridgeSyncPump::QueueAiPrompt(std::uint32_t promptId, std::uint8_t modelPreset,
                                               std::string_view promptText,
                                               std::uint64_t nowMs) noexcept
{
    return EnqueueTaggedPayload(sync_svc::OutboxEntryKind::AiPrompt, promptId, modelPreset,
                                promptText, nowMs);
}

fnd::Status TDeckBridgeSyncPump::RequestRssRefresh(std::uint32_t feedId) noexcept
{
    m_lastRssFeedId = feedId;
    ++m_rssRefreshCount;
    if (m_bridgeConnected && m_helloAcked)
    {
        constexpr std::string_view kPull = "{\"since_article_id\":0,\"limit\":16}";
        return SendBridgeFrame(
            cmp::BridgeMessageType::RssItem,
            std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(kPull.data()),
                                          kPull.size()},
            m_lastNowMs);
    }
    m_syncPullRequested = true;
    return fnd::Status::ok();
}

apps::desktop_shell::LiveBridgeStatus TDeckBridgeSyncPump::StatusSnapshot() const noexcept
{
    apps::desktop_shell::LiveBridgeStatus st{};
    st.wifiConnected = m_wifiConnected;
    st.bridgeConnected = m_bridgeConnected;
    st.wifiRssiDbm = m_wifiRssiDbm;
    st.pendingOutbox = static_cast<std::uint16_t>(m_services.Outbox().Count());
    (void)st.endpoint.assign(m_endpointText.view());
    return st;
}

fnd::Status TDeckBridgeSyncPump::StartTcpConnect(std::uint64_t nowMs) noexcept
{
    if (m_psramScratch.size() < kMinPsramScratchBytes)
    {
        return fnd::StatusCode::BufferTooSmall;
    }
    std::array<std::uint8_t, 6U> rnd{};
    FillTrngBytes(nowMs ^ 0x5A3C96C3ULL, rnd);
    m_localPort = static_cast<std::uint16_t>(
        49152U + (((static_cast<std::uint16_t>(rnd[0]) << 8U) | rnd[1]) & 0x3FFFU));
    const std::uint32_t isn =
        (static_cast<std::uint32_t>(rnd[2]) << 24U) | (static_cast<std::uint32_t>(rnd[3]) << 16U) |
        (static_cast<std::uint32_t>(rnd[4]) << 8U) | static_cast<std::uint32_t>(rnd[5]);
    auto segOut = m_psramScratch.subspan(kTcpRxRingBytes, 256U);
    const auto synLen = m_tcp.InitiateConnect(m_netif.Config().localIp, m_localPort, m_serverIp,
                                              m_serverPort, isn, nowMs, segOut);
    if (!synLen.has_value())
    {
        return synLen.error();
    }
    const auto st = (m_linkTx != nullptr)
                        ? m_linkTx(m_linkTxCtx, segOut.subspan(0U, synLen.value()))
                        : fnd::Status::ok();
    if (st.is_ok())
    {
        m_tcpConnecting = true;
    }
    return st;
}

fnd::Status TDeckBridgeSyncPump::StartTlsClientHello(std::uint64_t nowMs) noexcept
{
    std::array<std::uint8_t, net::Tls13Handshake::kRandomBytes> clientRandom{};
    std::array<std::uint8_t, net::X25519Agreement::kKeyBytes> ephPriv{};
    FillTrngBytes(nowMs ^ 0x13579BDFULL, clientRandom);
    FillTrngBytes(nowMs ^ 0x2468ACE0ULL, ephPriv);
    auto hsOut = m_psramScratch.subspan(kTcpRxRingBytes + 256U, 512U);
    auto tcpOut = m_psramScratch.subspan(kTcpRxRingBytes + 768U, 1024U);
    const auto helloLen =
        m_tlsHandshake.BuildClientHello(m_host.view(), clientRandom, ephPriv, hsOut);
    const auto segLen =
        helloLen.has_value()
            ? m_tcp.BuildDataSegment(hsOut.subspan(0U, helloLen.value()), nowMs, tcpOut)
            : fnd::Expected<std::size_t>(fnd::unexpected(helloLen.error()));
    if (!segLen.has_value())
    {
        return segLen.error();
    }
    return (m_linkTx != nullptr) ? m_linkTx(m_linkTxCtx, tcpOut.subspan(0U, segLen.value()))
                                 : fnd::Status::ok();
}

} // namespace gbx::system_image
