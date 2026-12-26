/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   SyncSessionClient.hpp
 *
 * Zero-heap companion sync session client driving HELLO authentication,
 * PING/PONG liveness, outbox flushing with retry backoff, and inbound
 * TELEGRAM_DIGEST decoding over an abstract framed transport.
 */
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

/// Transport abstraction for framed gearbox-bridge links (TLS 1.3 socket or mock).
class ISyncTransport
{
public:
    virtual ~ISyncTransport() = default;

    /// Sends one encoded bridge frame across the underlying transport.
    [[nodiscard]] virtual foundation::Status
    Send(std::span<const std::uint8_t> frameBytes) noexcept = 0;

    /// Receives one encoded bridge frame into destination and returns byte count.
    [[nodiscard]] virtual foundation::Expected<std::size_t>
    Receive(std::span<std::uint8_t> destination) noexcept = 0;
};

/// Zero-heap companion sync session client driving HELLO auth, PING/PONG,
/// outbox flushing with retry backoff, and inbound TELEGRAM_DIGEST ingestion.
class SyncSessionClient
{
public:
    static constexpr std::size_t kIoBufferBytes = 512U;

    explicit SyncSessionClient(ISyncTransport& transport, BurstSyncFsm& fsm) noexcept;

    [[nodiscard]] bool IsAuthenticated() const noexcept { return m_authenticated; }
    [[nodiscard]] std::uint32_t NextSeqId() const noexcept { return m_nextSeqId; }
    [[nodiscard]] std::uint32_t LastAckedSeqId() const noexcept { return m_lastAckedSeqId; }

    /// Authenticates the session with a bearer token via HELLO/HELLO_ACK.
    [[nodiscard]] foundation::Status HandshakeHello(std::string_view bearerToken,
                                                    std::uint64_t nowMs) noexcept;
    /// Sends a timestamped PING and verifies an exact echoed PONG payload.
    [[nodiscard]] foundation::Status SendPing(std::uint64_t nowMs) noexcept;
    /// Flushes ready outbox entries allowed by the current burst lease and cap.
    [[nodiscard]] foundation::Expected<std::size_t> FlushOutbox(std::uint64_t nowMs) noexcept;
    /// Decodes an inbound framed TELEGRAM_DIGEST notification into outDigest.
    [[nodiscard]] foundation::Status
    IngestInboundFrame(std::span<const std::uint8_t> rawFrame,
                       api::companion::TelegramDigestMessage& outDigest) noexcept;
    /// Clears authentication state and resets sequence tracking counters.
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
