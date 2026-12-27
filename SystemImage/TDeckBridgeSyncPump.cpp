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
    m_bridgeConnected = false;
    m_tcpConnecting = false;
    m_inFlightEntryId = 0ULL;
    m_tlsRecord.Wipe();
    m_tlsHandshake.Wipe();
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
        m_bridgeConnected = false;
        m_tcpConnecting = false;
        m_inFlightEntryId = 0ULL;
        m_tlsRecord.Wipe();
        m_tlsHandshake.Wipe();
        return;
    }
    net::NetifConfig cfg = m_netif.Config();
    cfg.localIp = localIp;
    cfg.gateway = gateway;
    m_netif.Configure(cfg);
}

void TDeckBridgeSyncPump::Tick(std::uint64_t nowMs, std::uint64_t /*utcEpochSeconds*/,
                               bool /*clockSynced*/) noexcept
{
    (void)m_syncFsm.Tick(nowMs);
    if (!m_initialized || !m_wifiConnected)
    {
        return;
    }
    if (m_syncFsm.State() == sync_svc::BurstSyncState::Idle && !m_services.Outbox().IsEmpty())
    {
        (void)m_syncFsm.RequestBurst(nowMs, true);
    }
    if (m_syncFsm.State() == sync_svc::BurstSyncState::Connecting && !m_tcpConnecting &&
        m_tcp.State() == net::TcpState::Closed)
    {
        (void)StartTcpConnect(nowMs);
    }
    if (m_tcp.State() == net::TcpState::Established &&
        m_tlsHandshake.State() == net::Tls13HandshakeState::Initial)
    {
        (void)StartTlsClientHello(nowMs);
    }
    if (m_syncFsm.State() == sync_svc::BurstSyncState::Flushing && m_bridgeConnected &&
        m_inFlightEntryId == 0ULL)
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
    auto segOut = m_psramScratch.subspan(kTcpRxRingBytes, 256U);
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

void TDeckBridgeSyncPump::FlushPendingOutbox(std::uint64_t nowMs) noexcept
{
    if (!m_tlsRecord.IsInitialized() || m_psramScratch.size() < kMinPsramScratchBytes)
    {
        return;
    }
    const auto* item = m_syncFsm.NextPendingToFlush(nowMs);
    if (item == nullptr)
    {
        (void)m_syncFsm.CompleteFlushIfEmpty(nowMs);
        return;
    }
    auto grbxOut = m_psramScratch.subspan(kTcpRxRingBytes + 256U, 512U);
    auto tlsOut = m_psramScratch.subspan(kTcpRxRingBytes + 1792U, 1024U);
    auto tcpOut = m_psramScratch.subspan(kTcpRxRingBytes + 768U, 1024U);
    const auto frameLen = cmp::BridgeFrameCodec::Encode(
        cmp::BridgeMessageType::OutboxPush, m_nextSeqId++, item->PayloadSpan(), grbxOut);
    if (!frameLen.has_value() || m_linkTx == nullptr)
    {
        (void)m_syncFsm.OnItemFailed(item->id, nowMs);
        return;
    }
    const auto sealedLen = m_tlsRecord.SealRecord(net::TlsContentType::ApplicationData,
                                                  grbxOut.subspan(0U, frameLen.value()), tlsOut);
    const auto segLen =
        sealedLen.has_value()
            ? m_tcp.BuildDataSegment(tlsOut.subspan(0U, sealedLen.value()), nowMs, tcpOut)
            : fnd::Expected<std::size_t>(fnd::unexpected(sealedLen.error()));
    if (segLen.has_value() && m_linkTx(m_linkTxCtx, tcpOut.subspan(0U, segLen.value())).is_ok())
    {
        // Hold item queued until server replies with encrypted GRBX OUTBOX_ACK.
        m_inFlightEntryId = item->id;
    }
    else
    {
        (void)m_syncFsm.OnItemFailed(item->id, nowMs);
    }
}

} // namespace gbx::system_image
