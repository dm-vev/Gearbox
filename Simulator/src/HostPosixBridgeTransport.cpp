/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostPosixBridgeTransport.cpp
 *
 * Non-blocking POSIX TCP lifecycle and outbound segment decoding for
 * `HostPosixBridgeTransport`. Socket I/O polling lives in `HostPosixBridgeIo.cpp`.
 */

#include "gbx/Simulator/HostPosixBridgeTransport.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

namespace gbx::simulator
{
namespace
{

namespace net = gbx::api::networking;

bool ExtractHostString(std::string_view endpoint, std::array<char, 64U>& outHost) noexcept
{
    const std::size_t colon = endpoint.rfind(':');
    const std::string_view host =
        (colon != std::string_view::npos) ? endpoint.substr(0U, colon) : endpoint;
    if (host.empty() || host.size() >= outHost.size())
    {
        return false;
    }
    std::memcpy(outHost.data(), host.data(), host.size());
    outHost[host.size()] = '\0';
    return true;
}

int OpenNonBlockingTcp(const char* hostStr, std::uint16_t port, bool& outConnectedNow) noexcept
{
    outConnectedNow = false;
    struct sockaddr_in sin
    {
    };
    sin.sin_family = AF_INET;
    sin.sin_port = htons(port);
    bool resolved = (::inet_pton(AF_INET, hostStr, &sin.sin_addr) == 1);
    if (!resolved)
    {
        struct addrinfo hints
        {
        };
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        struct addrinfo* res = nullptr;
        if (::getaddrinfo(hostStr, nullptr, &hints, &res) == 0 && res != nullptr)
        {
            sin.sin_addr = reinterpret_cast<const struct sockaddr_in*>(res->ai_addr)->sin_addr;
            resolved = true;
            ::freeaddrinfo(res);
        }
    }
    if (!resolved)
    {
        return -1;
    }
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
    {
        return -1;
    }
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0)
    {
        (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
    const int rc = ::connect(fd, reinterpret_cast<const struct sockaddr*>(&sin), sizeof(sin));
    if (rc == 0)
    {
        outConnectedNow = true;
        return fd;
    }
    if (errno == EINPROGRESS)
    {
        return fd;
    }
    (void)::close(fd);
    return -1;
}

} // namespace

HostPosixBridgeTransport::~HostPosixBridgeTransport() noexcept
{
    Detach();
}

void HostPosixBridgeTransport::Attach(system_image::TDeckBridgeSyncPump& pump) noexcept
{
    Detach();
    m_pump = &pump;
    m_pump->AttachLinkTxCallback(&HostPosixBridgeTransport::OnBridgeLinkTx, this);
}

void HostPosixBridgeTransport::Detach() noexcept
{
    CloseSocket();
    if (m_pump != nullptr)
    {
        m_pump->AttachLinkTxCallback(nullptr, nullptr);
        m_pump = nullptr;
    }
}

void HostPosixBridgeTransport::CloseSocket() noexcept
{
    if (m_sockFd >= 0)
    {
        (void)::close(m_sockFd);
        m_sockFd = -1;
    }
    m_connectPending = false;
    m_connected = false;
    m_txLen = 0U;
    m_rxLen = 0U;
}

void HostPosixBridgeTransport::Poll(std::uint64_t nowMs, std::uint64_t utcEpochSeconds,
                                    bool clockSynced) noexcept
{
    m_lastNowMs = nowMs;
    if (m_pump == nullptr || m_sockFd < 0)
    {
        return;
    }
    if (m_connectPending)
    {
        CompletePendingConnect(nowMs);
        return;
    }
    if (m_connected)
    {
        FlushPendingTx();
        PollInboundData(nowMs, utcEpochSeconds, clockSynced);
    }
}

foundation::Status
HostPosixBridgeTransport::OnBridgeLinkTx(void* ctx, std::span<const std::uint8_t> tcpBytes) noexcept
{
    auto* self = static_cast<HostPosixBridgeTransport*>(ctx);
    return (self != nullptr) ? self->HandleOutboundSegment(tcpBytes)
                             : foundation::Status{foundation::StatusCode::InvalidState};
}

foundation::Status
HostPosixBridgeTransport::HandleOutboundSegment(std::span<const std::uint8_t> tcpBytes) noexcept
{
    if (m_pump == nullptr)
    {
        return foundation::StatusCode::InvalidState;
    }
    m_localIp = m_pump->Netif().Config().localIp;
    m_remoteIp = m_pump->ServerIp();
    const auto seg = net::BareMetalTcpConnection::DecodeSegment(m_localIp, m_remoteIp, tcpBytes);
    if (!seg.has_value())
    {
        return seg.error();
    }
    if ((seg->flags & net::TcpFlags::kSyn) != 0U)
    {
        return BeginConnect(seg->srcPort, seg->dstPort, seg->seqNum)
                   ? foundation::Status::ok()
                   : foundation::Status{foundation::StatusCode::DeviceOffline};
    }
    if ((seg->flags & (net::TcpFlags::kFin | net::TcpFlags::kRst)) != 0U)
    {
        CloseSocket();
        return foundation::Status::ok();
    }
    if (!seg->payload.empty() && m_sockFd >= 0 && m_connected)
    {
        if ((m_txLen + seg->payload.size()) > m_txBuf.size())
        {
            return foundation::StatusCode::BufferTooSmall;
        }
        std::memcpy(m_txBuf.data() + m_txLen, seg->payload.data(), seg->payload.size());
        m_txLen += seg->payload.size();
        m_clientSeq += static_cast<std::uint32_t>(seg->payload.size());
        FlushPendingTx();
        FeedSyntheticSegment(net::TcpFlags::kAck, m_serverSeq, m_clientSeq, m_lastNowMs);
    }
    return foundation::Status::ok();
}

bool HostPosixBridgeTransport::BeginConnect(std::uint16_t clientPort, std::uint16_t serverPort,
                                            std::uint32_t synSeq) noexcept
{
    CloseSocket();
    ++m_connectAttempts;
    std::array<char, 64U> hostStr{};
    if (!ExtractHostString(m_pump->EndpointText(), hostStr))
    {
        return false;
    }
    bool connectedNow = false;
    const int fd = OpenNonBlockingTcp(hostStr.data(), serverPort, connectedNow);
    if (fd < 0)
    {
        return false;
    }
    m_sockFd = fd;
    m_clientPort = clientPort;
    m_serverPort = serverPort;
    m_clientSeq = synSeq + 1U;
    m_serverSeq = 0x51A00001U;
    m_connectStartMs = m_lastNowMs;
    m_connectPending = !connectedNow;
    m_connected = connectedNow;
    if (connectedNow)
    {
        ++m_connectSuccesses;
        FeedSyntheticSegment(net::TcpFlags::kSyn | net::TcpFlags::kAck, m_serverSeq++, m_clientSeq,
                             m_lastNowMs);
    }
    return true;
}

} // namespace gbx::simulator
