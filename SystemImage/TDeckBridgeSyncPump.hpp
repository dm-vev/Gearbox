#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "TDeckBridgeControl.hpp"
#include "TDeckLiveServices.hpp"
#include "gbx/Api/Companion/BridgeFrameCodec.hpp"
#include "gbx/Api/Networking/BareMetalNetif.hpp"
#include "gbx/Api/Networking/BareMetalTcpEngine.hpp"
#include "gbx/Api/Networking/Tls13Handshake.hpp"
#include "gbx/Api/Networking/TlsPinValidator.hpp"
#include "gbx/Applications/AiAssistant/AiSessionModel.hpp"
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
    static constexpr std::size_t kMinPsramScratchBytes = 64U * 1024U;
    static constexpr std::size_t kTcpRxRingBytes = 8U * 1024U;

    explicit TDeckBridgeSyncPump(TDeckLiveServices& services) noexcept;
    ~TDeckBridgeSyncPump() noexcept = default;
    TDeckBridgeSyncPump(const TDeckBridgeSyncPump&) = delete;
    TDeckBridgeSyncPump& operator=(const TDeckBridgeSyncPump&) = delete;

    /// @brief Binds a dedicated 64 KiB PSRAM scratch span for TCP RX ring and GRBX/TLS framing.
    /// @note Must be disjoint from the top 32 KiB Wi-Fi OSI pool/objects slice in `wifiNetScratch`.
    [[nodiscard]] foundation::Status BindPsramScratch(std::span<std::uint8_t> psramScratch) noexcept
    {
        if (psramScratch.size() < kMinPsramScratchBytes)
        {
            return foundation::StatusCode::BufferTooSmall;
        }
        m_psramScratch = psramScratch;
        m_tcp.AttachRxBuffer(m_psramScratch.subspan(0U, kTcpRxRingBytes));
        return foundation::Status::ok();
    }

    /// @brief Initializes pinned SPKI SHA-256 validator and default `198.244.165.114:8443` target.
    [[nodiscard]] foundation::Status Initialize() noexcept;

    /// @brief Reconfigures endpoint host/port and runtime auth token (never hardcoded).
    [[nodiscard]] foundation::Status ConfigureEndpoint(std::string_view hostPort,
                                                       std::string_view authToken) noexcept;

    /// @brief Updates Wi-Fi link telemetry and local IPv4 configuration.
    void UpdateWifiLink(bool connected, std::int8_t rssiDbm, api::networking::Ipv4Address localIp,
                        api::networking::Ipv4Address gateway) noexcept;

    /// @brief Advances burst sync FSM, TCP connection state, and TLS 1.3 handshake/flushing.
    void Tick(std::uint64_t nowMs, std::uint64_t utcEpochSeconds, bool clockSynced) noexcept;

    void AttachInbox(bridge::Inbox* inbox) noexcept
    {
        m_inbox = inbox;
        if (!inbox)
        {
            m_disk = nullptr;
            m_loaded = false;
        }
    }
    void DrainTcp(std::uint64_t nowMs, std::uint64_t epoch, bool synced) noexcept;
    [[nodiscard]] foundation::Status ProcessInboundTcpPayload(bridge::Bytes bytes,
                                                              std::uint64_t nowMs,
                                                              std::uint64_t epoch = 0,
                                                              bool synced = false) noexcept;

    void BindOutbox(bridge::svc::ISyncFileStore& disk, bridge::Buffer buffer) noexcept;
    [[nodiscard]] foundation::Status
    QueueTelegramReply(std::int64_t dialogId, std::int64_t messageId, std::string_view textUtf8,
                       std::uint64_t nowMs, std::uint64_t reply = 0) noexcept;
    [[nodiscard]] bool CancelMail(std::uint32_t id) noexcept;
    [[nodiscard]] foundation::Status ConfigureSpkiPin(std::string_view base64Pin) noexcept;
    [[nodiscard]] foundation::Status SendControlJson(std::string_view json,
                                                     std::uint64_t nowMs) noexcept;
    void RequestSyncNow() noexcept;
    [[nodiscard]] bool IsHelloAcked() const noexcept { return m_bridgeConnected; }
    void BindAuth(apps::desktop_shell::LiveTelegramAuthStatus* auth) noexcept { m_auth = auth; }
    void RequestSync() noexcept { m_mailRefresh = true; }

    [[nodiscard]] foundation::Status QueueMailDraft(std::uint32_t queueId,
                                                    std::string_view recipient,
                                                    std::string_view subject, std::string_view body,
                                                    std::uint64_t nowMs) noexcept;

    [[nodiscard]] foundation::Status QueueAiPrompt(std::uint32_t promptId, std::uint8_t modelPreset,
                                                   std::string_view promptText,
                                                   std::uint64_t nowMs) noexcept;

    [[nodiscard]] foundation::Status RequestRssRefresh(std::uint32_t feedId) noexcept
    {
        for (unsigned i = 0; i < m_rssRefreshCount; ++i)
        {
            if (m_refresh[i] == feedId)
            {
                return foundation::Status::ok();
            }
        }
        if (m_rssRefreshCount == m_refresh.size())
        {
            return foundation::StatusCode::QueueFull;
        }
        if (!m_loaded)
            return foundation::StatusCode::DeviceOffline;
        m_refresh[m_rssRefreshCount++] = feedId;
        const auto st = SaveRefresh();
        if (!st.is_ok())
            --m_rssRefreshCount;
        return st;
    }

    apps::desktop_shell::LiveBridgeStatus StatusSnapshot() const noexcept
    {
        apps::desktop_shell::LiveBridgeStatus st{};
        st.wifiConnected = m_wifiConnected;
        st.bridgeConnected = m_bridgeConnected;
        st.wifiRssiDbm = m_wifiRssiDbm;
        st.pendingOutbox = static_cast<std::uint16_t>(m_services.Outbox().Count());
        (void)st.endpoint.assign(m_endpointText.view());
        return st;
    }

    /// @brief Records a raw frame transport callback (e.g. Wi-Fi station TX/RX shim).
    using LinkTxFn = foundation::Status (*)(void* ctx,
                                            std::span<const std::uint8_t> ethOrIpBytes) noexcept;
    void AttachLinkTxCallback(LinkTxFn fn, void* ctx) noexcept
    {
        m_linkTx = fn;
        m_linkTxCtx = ctx;
    }

    /// @brief Parses an IPv4 dotted-quad string (`"198.244.165.114"`).
    [[nodiscard]] static bool ParseIpv4(std::string_view text,
                                        api::networking::Ipv4Address& outIp) noexcept;

    /// @brief Decodes the pinned Base64 SPKI SHA-256 string into a 32-byte digest.
    [[nodiscard]] static bool
    DecodeSpkiPinBase64(std::string_view b64,
                        api::networking::SpkiSha256Digest& outDigest) noexcept;

    [[nodiscard]] std::uint64_t NowMs() const noexcept { return m_nowMs; }
    [[nodiscard]] bool IsWifiConnected() const noexcept { return m_wifiConnected; }
    [[nodiscard]] bool IsBridgeConnected() const noexcept { return m_bridgeConnected; }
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
#if !defined(__XTENSA__)
    friend struct BridgePumpTestPeer;
#endif
    using Tls = api::networking::TlsRecordSession;
    static constexpr std::size_t kRecord = kTcpRxRingBytes;
    static constexpr std::size_t kPlain =
        kRecord + Tls::kHeaderBytes + Tls::kMaxPlaintextBytes + 256U;
    static constexpr std::size_t kAssembly = kPlain + Tls::kMaxPlaintextBytes + 1U;
    // The handshake accumulator is reused for GRBX only after verifying server Finished.
    static constexpr std::size_t kTx = kAssembly + 16384U;
    static_assert(api::companion::BridgeFrameCodec::kMaxFrameBytes <= kTx - kAssembly);
    static_assert(kTx + 3072U <= kMinPsramScratchBytes);
    bridge::Buffer TxFrame() noexcept { return m_psramScratch.subspan(kTx, 512); }
    bridge::Buffer TxRecord() noexcept { return m_psramScratch.subspan(kTx + 512, 1024); }
    bridge::Buffer TxSegment() noexcept { return m_psramScratch.subspan(kTx + 1536, 1024); }
    bool Outstanding(std::size_t slot) noexcept;
    void ResetTransport() noexcept;
    void CloseTransport(std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status SendSegment(bridge::Bytes data, std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status Send(bridge::Length length, std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status SendHello(std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status SendPull(std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status OpenRecord(bridge::Bytes record, std::uint64_t nowMs,
                                                std::uint64_t epoch, bool synced) noexcept;
    [[nodiscard]] foundation::Status FeedFrames(bridge::Bytes bytes, std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status Dispatch(const api::companion::BridgeFrame& frame,
                                              std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status FinishRequest(const bridge::Ack& ack,
                                                   std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status StartTcpConnect(std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status StartTlsClientHello(std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status FlushPendingOutbox(std::uint64_t nowMs) noexcept;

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
    std::array<std::uint32_t, 9> m_refresh{};
    std::size_t m_recordBytes{}, m_assemblyBytes{};
    bridge::Request m_pending{};
    apps::desktop_shell::LiveTelegramAuthStatus* m_auth{};
    foundation::StaticString<255> m_control{};
    [[nodiscard]] foundation::Status SendControl(std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status AcceptControl(bridge::Bytes payload) noexcept;
    bridge::Inbox* m_inbox{};
    bridge::svc::ISyncFileStore* m_disk{};
    bridge::Buffer m_diskBuffer{};
    std::uint64_t m_diskRetry{};
    bool m_loaded{}, m_dirty{}, m_refreshDirty{};
    std::uint64_t m_confirming{};
    [[nodiscard]] foundation::Status SaveRefresh() noexcept;
    void RestoreRefresh() noexcept;
    [[nodiscard]] foundation::Status SaveOutbox() noexcept;
    void ServiceDisk(std::uint64_t now) noexcept;
    [[nodiscard]] foundation::Status
    CommitEntry(foundation::Expected<std::uint64_t> result) noexcept;
    void ItemFailed(std::uint64_t nowMs, bool rejected = false) noexcept;
    [[nodiscard]] foundation::Status FeedHello(bridge::Bytes record) noexcept;
    [[nodiscard]] foundation::Status Transmit(bridge::Bytes segment, std::uint64_t nowMs) noexcept;
    [[nodiscard]] bool RetrySegment(std::uint64_t nowMs) noexcept;
    static constexpr std::size_t kFlight = kTx + 3072;
    static_assert(kFlight + 3 * 1024 <= kMinPsramScratchBytes);
    std::array<std::uint16_t, 3> m_lengths{};
    std::uint64_t m_repeatAt{};
    unsigned m_repeats{};
    bool m_prioritizeFlush{};
    bool m_mailRefresh{};
    std::uint64_t m_nowMs{};
    std::uint64_t m_retryAt{};
    unsigned m_pull{};
    unsigned m_changes{};
    bool m_skipChanges{};
    std::uint32_t m_nextSeqId{1U};
    bool m_wifiConnected{false};
    bool m_bridgeConnected{false};
    bool m_initialized{false};
    bool m_tcpConnecting{false};
    LinkTxFn m_linkTx{nullptr};
    void* m_linkTxCtx{nullptr};
};

} // namespace gbx::system_image
