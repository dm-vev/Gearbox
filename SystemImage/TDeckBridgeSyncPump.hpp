/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckBridgeSyncPump.hpp
 *
 * Live public CompanionBridge TLS 1.3 sync pump targeting
 * `198.244.165.114:8443` with strict SPKI SHA-256 certificate pinning
 * (`bumA5xc88ldT1YzRsq77G6ILU42HMmck4cZs6/KBfKo=`).
 *
 * Wires `BareMetalNetif`, `BareMetalTcpConnection`, `TlsPinValidator`,
 * `Tls13Handshake`, `BurstSyncFsm`, and `OfflineOutboxStore` for Telegram,
 * Mail, RSS, and AI sync backends without hardcoding any user auth tokens.
 *
 * Invariants:
 *   - Zero dynamic allocation; TCP RX ring & TLS framing live in PSRAM scratch.
 *   - User bearer tokens are configured strictly at runtime via `ConfigureEndpoint()`.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "TDeckLiveServices.hpp"
#include "gbx/Api/Companion/BridgeFrameCodec.hpp"
#include "gbx/Api/Networking/BareMetalNetif.hpp"
#include "gbx/Api/Networking/BareMetalTcpEngine.hpp"
#include "gbx/Api/Networking/Tls13Handshake.hpp"
#include "gbx/Api/Networking/TlsPinValidator.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellLiveContext.hpp"
#include "gbx/Environment/CompanionSyncService/BurstSyncFsm.hpp"
#include "gbx/Environment/CompanionSyncService/OfflineOutboxStore.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::system_image
{

/// @brief Live CompanionBridge transport pump over pinned TLS 1.3 + bare-metal TCP.
class TDeckBridgeSyncPump
{
public:
    static constexpr std::string_view kDefaultHost{"198.244.165.114"};
    static constexpr std::uint16_t kDefaultPort{8443U};
    static constexpr std::string_view kDefaultHostPort{"198.244.165.114:8443"};
    static constexpr std::string_view kDefaultSpkiPinBase64{
        "bumA5xc88ldT1YzRsq77G6ILU42HMmck4cZs6/KBfKo="};
    static constexpr std::size_t kMinPsramScratchBytes = 16U * 1024U;
    static constexpr std::size_t kTcpRxRingBytes = 8U * 1024U;

    explicit TDeckBridgeSyncPump(TDeckLiveServices& services) noexcept;
    ~TDeckBridgeSyncPump() noexcept = default;
    TDeckBridgeSyncPump(const TDeckBridgeSyncPump&) = delete;
    TDeckBridgeSyncPump& operator=(const TDeckBridgeSyncPump&) = delete;

    /// @brief Binds a dedicated 16 KiB+ PSRAM scratch span for TCP RX ring and GRBX/TLS framing.
    /// @note Must be disjoint from the top 32 KiB Wi-Fi OSI pool/objects slice in `wifiNetScratch`.
    [[nodiscard]] foundation::Status
    BindPsramScratch(std::span<std::uint8_t> psramScratch) noexcept;

    /// @brief Initializes pinned SPKI SHA-256 validator and default `198.244.165.114:8443` target.
    [[nodiscard]] foundation::Status Initialize() noexcept;

    /// @brief Reconfigures endpoint host/port and runtime auth token (never hardcoded).
    [[nodiscard]] foundation::Status ConfigureEndpoint(std::string_view hostPort,
                                                       std::string_view authToken) noexcept;

    /// @brief Replaces the pinned Base64 SPKI SHA-256 certificate pin at runtime.
    [[nodiscard]] foundation::Status ConfigureSpkiPin(std::string_view base64Pin) noexcept;

    /// @brief Updates Wi-Fi link telemetry and local IPv4 configuration.
    void UpdateWifiLink(bool connected, std::int8_t rssiDbm, api::networking::Ipv4Address localIp,
                        api::networking::Ipv4Address gateway) noexcept;

    /// @brief Advances burst sync FSM, TCP connection state, and TLS 1.3 handshake/flushing.
    void Tick(std::uint64_t nowMs, std::uint64_t utcEpochSeconds, bool clockSynced) noexcept;

    /// @brief Completes TLS 1.3 server flight validation (SPKI pin) and enables encrypted records.
    [[nodiscard]] foundation::Status
    ProcessTlsServerFlight(std::span<const std::uint8_t> serverHelloMsg,
                           std::span<const std::uint8_t> serverFinishedMsg,
                           const api::networking::Tls13PeerCertInfo& peerCert,
                           std::uint64_t utcEpochSeconds, bool clockSynced,
                           std::uint64_t nowMs) noexcept;

    /// @brief Decrypts an inbound TLS 1.3 record and processes `GRBX` `OUTBOX_ACK`/`PONG`.
    [[nodiscard]] foundation::Status
    ProcessInboundTcpPayload(std::span<const std::uint8_t> tcpPayload,
                             std::uint64_t nowMs) noexcept;

    /// @brief Queues a Telegram reply into the persistent CompanionBridge outbox.
    [[nodiscard]] foundation::Status QueueTelegramReply(std::int64_t dialogId,
                                                        std::int64_t messageId,
                                                        std::string_view textUtf8,
                                                        std::uint64_t nowMs) noexcept;

    /// @brief Queues a Mail draft into the persistent CompanionBridge outbox.
    [[nodiscard]] foundation::Status QueueMailDraft(std::uint32_t queueId,
                                                    std::string_view recipient,
                                                    std::string_view subject, std::string_view body,
                                                    std::uint64_t nowMs) noexcept;

    /// @brief Queues or dispatches an AI prompt via CompanionBridge.
    [[nodiscard]] foundation::Status QueueAiPrompt(std::uint32_t promptId, std::uint8_t modelPreset,
                                                   std::string_view promptText,
                                                   std::uint64_t nowMs) noexcept;

    /// @brief Marks an RSS feed refresh request pending and pulls immediately if connected.
    [[nodiscard]] foundation::Status RequestRssRefresh(std::uint32_t feedId) noexcept;

    /// @brief Sends a single encrypted `GRBX` frame over the active TLS 1.3 session.
    [[nodiscard]] foundation::Status SendBridgeFrame(api::companion::BridgeMessageType msgType,
                                                     std::span<const std::uint8_t> payload,
                                                     std::uint64_t nowMs) noexcept;

    /// @brief Sends a JSON control command (`OutboxPush`) immediately when authenticated.
    [[nodiscard]] foundation::Status SendControlJson(std::string_view json,
                                                     std::uint64_t nowMs) noexcept;

    /// @brief Requests an immediate burst sync / digest pull.
    void RequestSyncNow() noexcept;

    /// @brief Requests initial Telegram, Mail, and RSS digests after `HelloAck`.
    void RequestInitialSyncPull(std::uint64_t nowMs) noexcept;

    /// @brief Records a raw frame transport callback (e.g. Wi-Fi station TX/RX shim).
    using LinkTxFn = foundation::Status (*)(void* ctx,
                                            std::span<const std::uint8_t> ethOrIpBytes) noexcept;
    void AttachLinkTxCallback(LinkTxFn fn, void* ctx) noexcept
    {
        m_linkTx = fn;
        m_linkTxCtx = ctx;
    }

    /// @brief Records an inbound decoded `GRBX` data-frame callback (TG/Mail/RSS/AI).
    using InboundFrameFn = void (*)(void* ctx, api::companion::BridgeMessageType msgType,
                                    std::span<const std::uint8_t> payload,
                                    std::uint64_t nowMs) noexcept;
    void AttachInboundCallback(InboundFrameFn fn, void* ctx) noexcept
    {
        m_inboundFn = fn;
        m_inboundCtx = ctx;
    }

    /// @brief Returns live bridge connectivity snapshot for `DesktopShellLiveContext`.
    [[nodiscard]] apps::desktop_shell::LiveBridgeStatus StatusSnapshot() const noexcept;

    /// @brief Parses an IPv4 dotted-quad string (`"198.244.165.114"`).
    [[nodiscard]] static bool ParseIpv4(std::string_view text,
                                        api::networking::Ipv4Address& outIp) noexcept;

    /// @brief Decodes the pinned Base64 SPKI SHA-256 string into a 32-byte digest.
    [[nodiscard]] static bool
    DecodeSpkiPinBase64(std::string_view b64,
                        api::networking::SpkiSha256Digest& outDigest) noexcept;

    [[nodiscard]] bool IsWifiConnected() const noexcept { return m_wifiConnected; }
    [[nodiscard]] bool IsBridgeConnected() const noexcept { return m_bridgeConnected; }
    [[nodiscard]] bool IsHelloAcked() const noexcept { return m_helloAcked; }
    [[nodiscard]] bool HasAuthToken() const noexcept { return !m_authToken.empty(); }
    [[nodiscard]] std::string_view EndpointText() const noexcept { return m_endpointText.view(); }
    [[nodiscard]] api::networking::Ipv4Address ServerIp() const noexcept { return m_serverIp; }
    [[nodiscard]] std::uint16_t ServerPort() const noexcept { return m_serverPort; }
    [[nodiscard]] std::uint16_t PendingRssFeedRequests() const noexcept
    {
        return m_rssRefreshCount;
    }
    [[nodiscard]] const api::networking::TlsPinValidator& PinValidator() const noexcept
    {
        return m_pinValidator;
    }
    [[nodiscard]] environment::companion_sync_service::BurstSyncFsm& SyncFsm() noexcept
    {
        return m_syncFsm;
    }
    [[nodiscard]] api::networking::BareMetalNetif& Netif() noexcept { return m_netif; }
    [[nodiscard]] api::networking::BareMetalTcpConnection& Tcp() noexcept { return m_tcp; }

private:
    [[nodiscard]] foundation::Status
    EnqueueTaggedPayload(environment::companion_sync_service::OutboxEntryKind kind,
                         std::uint32_t tagA, std::uint32_t tagB, std::string_view text,
                         std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status StartTcpConnect(std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status StartTlsClientHello(std::uint64_t nowMs) noexcept;
    void ResetSessionState() noexcept
    {
        m_bridgeConnected = m_helloSent = m_helloAcked = m_tcpConnecting = false;
        m_inFlightEntryId = 0ULL;
        m_tcp.Reset();
        m_tlsRecord.Wipe();
        m_tlsHandshake.Wipe();
    }
    void FlushPendingOutbox(std::uint64_t nowMs) noexcept;
    void DispatchDecodedFrame(const api::companion::BridgeFrame& frame,
                              std::uint64_t nowMs) noexcept;

    TDeckLiveServices& m_services;
    api::networking::BareMetalNetif m_netif{};
    api::networking::BareMetalTcpConnection m_tcp{};
    api::networking::TlsPinValidator m_pinValidator{};
    api::networking::Tls13Handshake m_tlsHandshake{};
    api::networking::TlsRecordSession m_tlsRecord{};
    environment::companion_sync_service::BurstSyncFsm m_syncFsm;

    std::span<std::uint8_t> m_psramScratch{};
    foundation::StaticString<63U> m_host{kDefaultHost};
    foundation::StaticString<63U> m_endpointText{kDefaultHostPort};
    foundation::StaticString<79U> m_authToken{};
    api::networking::Ipv4Address m_serverIp{198U, 244U, 165U, 114U};
    std::uint16_t m_serverPort{kDefaultPort};
    std::uint16_t m_localPort{49152U};
    std::int8_t m_wifiRssiDbm{0};
    std::uint16_t m_rssRefreshCount{0U};
    std::uint32_t m_lastRssFeedId{0U};
    std::uint32_t m_nextSeqId{1U};
    std::uint64_t m_inFlightEntryId{0ULL};
    std::uint64_t m_lastNowMs{0ULL};
    bool m_wifiConnected{false};
    bool m_bridgeConnected{false};
    bool m_helloSent{false};
    bool m_helloAcked{false};
    bool m_syncPullRequested{false};
    bool m_initialized{false};
    bool m_tcpConnecting{false};
    LinkTxFn m_linkTx{nullptr};
    void* m_linkTxCtx{nullptr};
    InboundFrameFn m_inboundFn{nullptr};
    void* m_inboundCtx{nullptr};
};

} // namespace gbx::system_image
