/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostPosixBridgeIo.cpp
 *
 * Non-blocking socket TX/RX polling, TLS 1.3 record framing dispatch, and
 * synthetic TCP segment feedback for `HostPosixBridgeTransport`.
 */

#include "gbx/Simulator/HostPosixBridgeTransport.hpp"

#include <array>
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace gbx::simulator
{
namespace
{

namespace net = gbx::api::networking;

bool HasCompleteTlsServerFlight(std::span<const std::uint8_t> buf) noexcept
{
    std::size_t off = 0U;
    bool seenHandshake = false;
    bool seenAppData = false;
    while (off < buf.size())
    {
        if ((buf.size() - off) < 5U)
        {
            return false;
        }
        const std::uint8_t type = buf[off];
        const std::size_t payload = (static_cast<std::size_t>(buf[off + 3U]) << 8U) | buf[off + 4U];
        if (payload > (buf.size() - off - 5U))
        {
            return false;
        }
        if (type == 0x16U)
        {
            seenHandshake = true;
        }
        else if (type == 0x17U)
        {
            seenAppData = true;
        }
        off += 5U + payload;
    }
    return (off == buf.size()) && seenHandshake && seenAppData;
}

} // namespace

void HostPosixBridgeTransport::FlushPendingTx() noexcept
{
    while (m_sockFd >= 0 && m_txLen > 0U)
    {
        const ssize_t sent = ::send(m_sockFd, m_txBuf.data(), m_txLen, MSG_NOSIGNAL);
        if (sent > 0)
        {
            const auto n = static_cast<std::size_t>(sent);
            m_bytesTx += n;
            m_txLen -= n;
            if (m_txLen > 0U)
            {
                std::memmove(m_txBuf.data(), m_txBuf.data() + n, m_txLen);
            }
        }
        else if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
        {
            break;
        }
        else
        {
            CloseSocket();
            break;
        }
    }
}

void HostPosixBridgeTransport::CompletePendingConnect(std::uint64_t nowMs) noexcept
{
    if (nowMs >= m_connectStartMs && (nowMs - m_connectStartMs) > kConnectTimeoutMs)
    {
        CloseSocket();
        return;
    }
    struct pollfd pfd
    {
        m_sockFd, POLLOUT | POLLERR | POLLHUP, 0
    };
    if (::poll(&pfd, 1, 0) <= 0)
    {
        return;
    }
    int soErr = 0;
    socklen_t len = sizeof(soErr);
    if (::getsockopt(m_sockFd, SOL_SOCKET, SO_ERROR, &soErr, &len) != 0 || soErr != 0)
    {
        CloseSocket();
        return;
    }
    m_connectPending = false;
    m_connected = true;
    ++m_connectSuccesses;
    FeedSyntheticSegment(net::TcpFlags::kSyn | net::TcpFlags::kAck, m_serverSeq++, m_clientSeq,
                         nowMs);
}

void HostPosixBridgeTransport::PollInboundData(std::uint64_t nowMs, std::uint64_t utcEpochSeconds,
                                               bool clockSynced) noexcept
{
    while (m_sockFd >= 0 && m_rxLen < m_rxBuf.size())
    {
        const ssize_t n =
            ::recv(m_sockFd, m_rxBuf.data() + m_rxLen, m_rxBuf.size() - m_rxLen, MSG_DONTWAIT);
        if (n > 0)
        {
            m_rxLen += static_cast<std::size_t>(n);
            m_bytesRx += static_cast<std::size_t>(n);
        }
        else if (n == 0)
        {
            CloseSocket();
            return;
        }
        else if (errno == EAGAIN || errno == EWOULDBLOCK)
        {
            break;
        }
        else
        {
            CloseSocket();
            return;
        }
    }
    if (m_rxLen > 0U)
    {
        DispatchTlsRecords(nowMs, utcEpochSeconds, clockSynced);
    }
}

void HostPosixBridgeTransport::FeedSyntheticSegment(std::uint8_t flags, std::uint32_t seq,
                                                    std::uint32_t ack, std::uint64_t nowMs) noexcept
{
    net::TcpSegment seg{m_serverPort, m_clientPort, seq, ack, flags, 4096U, {}};
    std::array<std::uint8_t, net::TcpSegment::kMinHeaderBytes> raw{};
    const auto enc = net::BareMetalTcpConnection::EncodeSegment(m_remoteIp, m_localIp, seg, raw);
    if (!enc.has_value())
    {
        return;
    }
    std::array<std::uint8_t, net::TcpSegment::kMinHeaderBytes + 32U> reply{};
    (void)m_pump->Tcp().HandleSegment(m_remoteIp, m_localIp,
                                      std::span<const std::uint8_t>{raw.data(), enc.value()}, nowMs,
                                      reply);
}

void HostPosixBridgeTransport::DispatchTlsRecords(std::uint64_t nowMs,
                                                  std::uint64_t utcEpochSeconds,
                                                  bool clockSynced) noexcept
{
    if (!m_pump->IsBridgeConnected())
    {
        const std::span<const std::uint8_t> flight{m_rxBuf.data(), m_rxLen};
        if (HasCompleteTlsServerFlight(flight))
        {
            m_rxLen = 0U;
            (void)m_pump->ProcessTlsServerFlight(flight, {}, {}, utcEpochSeconds, clockSynced,
                                                 nowMs);
        }
        return;
    }
    while (m_rxLen >= 5U)
    {
        const std::size_t recLen = 5U + (static_cast<std::size_t>(m_rxBuf[3U]) << 8U) + m_rxBuf[4U];
        if (recLen > m_rxLen)
        {
            break;
        }
        (void)m_pump->ProcessInboundTcpPayload(
            std::span<const std::uint8_t>{m_rxBuf.data(), recLen}, nowMs);
        m_rxLen -= recLen;
        if (m_rxLen > 0U)
        {
            std::memmove(m_rxBuf.data(), m_rxBuf.data() + recLen, m_rxLen);
        }
    }
}

} // namespace gbx::simulator
