/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostPosixBridgeTransport.hpp
 *
 * Non-blocking Linux POSIX TCP socket adapter bridging `TDeckBridgeSyncPump`'s
 * bare-metal TCP/TLS 1.3 segment callback directly to a real CompanionBridge
 * server (`198.244.165.114:8443` or custom `--bridge host:port`).
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "TDeckBridgeSyncPump.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::simulator
{

/// @brief Bridges `TDeckBridgeSyncPump` TCP segments over a live POSIX TCP socket.
class HostPosixBridgeTransport
{
public:
    static constexpr std::size_t kTxQueueBytes = 2048U;
    static constexpr std::size_t kRxBufBytes = 8192U;
    static constexpr std::uint64_t kConnectTimeoutMs = 5000ULL;

    HostPosixBridgeTransport() noexcept = default;
    ~HostPosixBridgeTransport() noexcept;
    HostPosixBridgeTransport(const HostPosixBridgeTransport&) = delete;
    HostPosixBridgeTransport& operator=(const HostPosixBridgeTransport&) = delete;

    void Attach(system_image::TDeckBridgeSyncPump& pump) noexcept;
    void Detach() noexcept;
    void CloseSocket() noexcept;
    void Poll(std::uint64_t nowMs, std::uint64_t utcEpochSeconds, bool clockSynced) noexcept;

    [[nodiscard]] bool IsAttached() const noexcept { return m_pump != nullptr; }
    [[nodiscard]] bool IsSocketOpen() const noexcept { return m_sockFd >= 0; }
    [[nodiscard]] bool IsTcpConnected() const noexcept { return m_connected; }
    [[nodiscard]] std::uint32_t ConnectAttempts() const noexcept { return m_connectAttempts; }
    [[nodiscard]] std::uint32_t ConnectSuccesses() const noexcept { return m_connectSuccesses; }
    [[nodiscard]] std::uint64_t BytesTx() const noexcept { return m_bytesTx; }
    [[nodiscard]] std::uint64_t BytesRx() const noexcept { return m_bytesRx; }

private:
    [[nodiscard]] static foundation::Status
    OnBridgeLinkTx(void* ctx, std::span<const std::uint8_t> tcpBytes) noexcept;
    [[nodiscard]] foundation::Status
    HandleOutboundSegment(std::span<const std::uint8_t> tcpBytes) noexcept;
    bool BeginConnect(std::uint16_t clientPort, std::uint16_t serverPort,
                      std::uint32_t synSeq) noexcept;
    void FlushPendingTx() noexcept;
    void CompletePendingConnect(std::uint64_t nowMs) noexcept;
    void PollInboundData(std::uint64_t nowMs, std::uint64_t utcEpochSeconds,
                         bool clockSynced) noexcept;
    void FeedSyntheticSegment(std::uint8_t flags, std::uint32_t seq, std::uint32_t ack,
                              std::uint64_t nowMs) noexcept;
    void DispatchTlsRecords(std::uint64_t nowMs, std::uint64_t utcEpochSeconds,
                            bool clockSynced) noexcept;

    system_image::TDeckBridgeSyncPump* m_pump{nullptr};
    int m_sockFd{-1};
    bool m_connectPending{false};
    bool m_connected{false};
    std::uint64_t m_connectStartMs{0ULL};
    std::uint64_t m_lastNowMs{0ULL};
    std::uint16_t m_clientPort{0U};
    std::uint16_t m_serverPort{0U};
    std::uint32_t m_clientSeq{0U};
    std::uint32_t m_serverSeq{0x51A00001U};
    api::networking::Ipv4Address m_localIp{127U, 0U, 0U, 1U};
    api::networking::Ipv4Address m_remoteIp{127U, 0U, 0U, 1U};

    std::array<std::uint8_t, kTxQueueBytes> m_txBuf{};
    std::size_t m_txLen{0U};
    std::array<std::uint8_t, kRxBufBytes> m_rxBuf{};
    std::size_t m_rxLen{0U};

    std::uint32_t m_connectAttempts{0U};
    std::uint32_t m_connectSuccesses{0U};
    std::uint64_t m_bytesTx{0ULL};
    std::uint64_t m_bytesRx{0ULL};
};

} // namespace gbx::simulator
