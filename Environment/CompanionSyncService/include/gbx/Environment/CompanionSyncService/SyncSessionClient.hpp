#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Companion/BridgeFrameCodec.hpp"
#include "gbx/Api/Companion/BridgeMessageCodec.hpp"
#include "gbx/Environment/CompanionSyncService/BurstSyncFsm.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::companion_sync_service
{

// Transport abstraction for framed gearbox-bridge links (TLS 1.3 socket or mock).
class ISyncTransport
{
public:
    virtual ~ISyncTransport() = default;

    [[nodiscard]] virtual foundation::Status
    Send(std::span<const std::uint8_t> frameBytes) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    Receive(std::span<std::uint8_t> destination) noexcept = 0;
};

// Zero-heap companion sync session client driving HELLO auth, PING/PONG,
// outbox flushing with retry backoff, and inbound TELEGRAM_DIGEST ingestion.
class SyncSessionClient
{
public:
    static constexpr std::size_t kIoBufferBytes = 512U;

    explicit SyncSessionClient(ISyncTransport& transport, BurstSyncFsm& fsm) noexcept;

    [[nodiscard]] bool IsAuthenticated() const noexcept { return m_authenticated; }
    [[nodiscard]] std::uint32_t NextSeqId() const noexcept { return m_nextSeqId; }
    [[nodiscard]] std::uint32_t LastAckedSeqId() const noexcept { return m_lastAckedSeqId; }

    [[nodiscard]] foundation::Status HandshakeHello(std::string_view bearerToken,
                                                    std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status SendPing(std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Expected<std::size_t> FlushOutbox(std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status
    IngestInboundFrame(std::span<const std::uint8_t> rawFrame,
                       api::companion::TelegramDigestMessage& outDigest) noexcept;
    void Reset() noexcept;

private:
    [[nodiscard]] std::uint32_t AllocateSeqId() noexcept;
    [[nodiscard]] foundation::Expected<api::companion::BridgeFrame>
    TransactFrame(api::companion::BridgeMessageType msgType, std::uint32_t seqId,
                  std::span<const std::uint8_t> payload) noexcept;
    [[nodiscard]] static bool IsAckOk(std::span<const std::uint8_t> ackPayload) noexcept;

    ISyncTransport& m_transport;
    BurstSyncFsm& m_fsm;
    std::uint32_t m_nextSeqId{1U};
    std::uint32_t m_lastAckedSeqId{0U};
    bool m_authenticated{false};
    std::array<std::uint8_t, kIoBufferBytes> m_txBuffer{};
    std::array<std::uint8_t, kIoBufferBytes> m_rxBuffer{};
    std::array<std::uint8_t, kIoBufferBytes> m_cborBuffer{};
};

} // namespace gbx::environment::companion_sync_service
