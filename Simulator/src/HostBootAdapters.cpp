/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostBootAdapters.cpp
 *
 * Host platform adapters backing `HostBootModeRunner`: composite 16 MiB flash,
 * security snapshot provider, non-blocking localhost TCP Fastboot transport,
 * and system action sink.
 */

#include "gbx/Simulator/HostBootModeRunner.hpp"

#include <arpa/inet.h>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace gbx::simulator
{
namespace
{

namespace bl = gbx::bootloader;

constexpr bl::u32 kBootMetaEnd = 0x020000U;
constexpr bl::u32 kLfsOffset = 0x520000U;
constexpr bl::u32 kLfsSize = 0x200000U;

void SetNonBlocking(int fd) noexcept
{
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0)
    {
        (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
}

} // namespace

foundation::Status HostCompositeBootFlash::Read(bl::u32 off, bl::u8* dst, bl::usize len) noexcept
{
    if (dst == nullptr || off > TotalBytes() || len > (TotalBytes() - off))
    {
        return foundation::StatusCode::OutOfRange;
    }
    if (off < kBootMetaEnd && (off + len) <= kBootMetaEnd)
    {
        return m_bootFlash.Read(off, dst, len);
    }
    if (off >= kLfsOffset && (off + len) <= (kLfsOffset + kLfsSize))
    {
        return m_norFlash.ReadBytes(off - kLfsOffset, std::span<std::uint8_t>{dst, len});
    }
    std::memset(dst, 0xFF, len);
    return foundation::Status::ok();
}

foundation::Status HostCompositeBootFlash::EraseSector(bl::u32 off) noexcept
{
    if (off < kBootMetaEnd)
    {
        return m_bootFlash.EraseSector(off);
    }
    if (off >= kLfsOffset && (off + SectorBytes()) <= (kLfsOffset + kLfsSize))
    {
        return m_norFlash.EraseSector((off - kLfsOffset) / SectorBytes());
    }
    return (off < TotalBytes()) ? foundation::Status::ok()
                                : foundation::Status{foundation::StatusCode::OutOfRange};
}

foundation::Status HostCompositeBootFlash::Write(bl::u32 off, const bl::u8* src,
                                                 bl::usize len) noexcept
{
    if (src == nullptr || off > TotalBytes() || len > (TotalBytes() - off))
    {
        return foundation::StatusCode::OutOfRange;
    }
    if (off < kBootMetaEnd && (off + len) <= kBootMetaEnd)
    {
        return m_bootFlash.Write(off, src, len);
    }
    if (off >= kLfsOffset && (off + len) <= (kLfsOffset + kLfsSize))
    {
        return m_norFlash.ProgramBytes(off - kLfsOffset, std::span<const std::uint8_t>{src, len});
    }
    return foundation::Status::ok();
}

bl::HardwareSecuritySnapshot HostBootSecurityHardware::ReadSnapshot() const noexcept
{
    bl::HardwareSecuritySnapshot snap{};
    snap.owner_ed25519_key_set = m_ownerKeyPresent;
    return snap;
}

HostFastbootTcpTransport::~HostFastbootTcpTransport()
{
    StopListen();
}

void HostFastbootTcpTransport::StartListen(std::uint16_t port) noexcept
{
    StopListen();
    if (port == 0U)
    {
        return;
    }
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
    {
        return;
    }
    int opt = 1;
    (void)::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    SetNonBlocking(fd);
    struct sockaddr_in sin
    {
    };
    sin.sin_family = AF_INET;
    sin.sin_port = htons(port);
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(fd, reinterpret_cast<const struct sockaddr*>(&sin), sizeof(sin)) != 0 ||
        ::listen(fd, 1) != 0)
    {
        (void)::close(fd);
        return;
    }
    m_listenFd = fd;
}

void HostFastbootTcpTransport::StopListen() noexcept
{
    if (m_clientFd >= 0)
    {
        (void)::close(m_clientFd);
        m_clientFd = -1;
    }
    if (m_listenFd >= 0)
    {
        (void)::close(m_listenFd);
        m_listenFd = -1;
    }
    m_rxLen = 0U;
    m_txLen = 0U;
}

void HostFastbootTcpTransport::PollNetwork() noexcept
{
    if (m_listenFd >= 0 && m_clientFd < 0)
    {
        const int cfd = ::accept(m_listenFd, nullptr, nullptr);
        if (cfd >= 0)
        {
            SetNonBlocking(cfd);
            m_clientFd = cfd;
        }
    }
    if (m_clientFd < 0)
    {
        return;
    }
    if (m_rxLen < m_rxBuf.size())
    {
        const ssize_t n =
            ::recv(m_clientFd, m_rxBuf.data() + m_rxLen, m_rxBuf.size() - m_rxLen, MSG_DONTWAIT);
        if (n > 0)
        {
            m_rxLen += static_cast<std::size_t>(n);
        }
        else if (n == 0)
        {
            (void)::close(m_clientFd);
            m_clientFd = -1;
            return;
        }
    }
    if (m_txLen > 0U)
    {
        const ssize_t s = ::send(m_clientFd, m_txBuf.data(), m_txLen, MSG_NOSIGNAL);
        if (s > 0)
        {
            const auto n = static_cast<std::size_t>(s);
            m_txLen -= n;
            if (m_txLen > 0U)
            {
                std::memmove(m_txBuf.data(), m_txBuf.data() + n, m_txLen);
            }
        }
    }
}

void HostFastbootTcpTransport::QueueInjectedRx(std::string_view cmd) noexcept
{
    const std::size_t avail = m_rxBuf.size() - m_rxLen;
    const std::size_t n = (cmd.size() < avail) ? cmd.size() : avail;
    if (n > 0U)
    {
        std::memcpy(m_rxBuf.data() + m_rxLen, cmd.data(), n);
        m_rxLen += n;
    }
}

std::size_t HostFastbootTcpTransport::TakeTx(std::span<char> out) noexcept
{
    const std::size_t n = (m_txLen < out.size()) ? m_txLen : out.size();
    if (n > 0U)
    {
        std::memcpy(out.data(), m_txBuf.data(), n);
        m_txLen -= n;
        if (m_txLen > 0U)
        {
            std::memmove(m_txBuf.data(), m_txBuf.data() + n, m_txLen);
        }
    }
    return n;
}

bl::usize HostFastbootTcpTransport::AvailableBytes() noexcept
{
    return m_rxLen;
}

bl::usize HostFastbootTcpTransport::Read(bl::u8* dst, bl::usize maxLen) noexcept
{
    const std::size_t n = (m_rxLen < maxLen) ? m_rxLen : maxLen;
    if (n > 0U && dst != nullptr)
    {
        std::memcpy(dst, m_rxBuf.data(), n);
        m_rxLen -= n;
        if (m_rxLen > 0U)
        {
            std::memmove(m_rxBuf.data(), m_rxBuf.data() + n, m_rxLen);
        }
    }
    return n;
}

bl::usize HostFastbootTcpTransport::Write(const bl::u8* src, bl::usize len) noexcept
{
    const std::size_t avail = m_txBuf.size() - m_txLen;
    const std::size_t n = (len < avail) ? len : avail;
    if (n > 0U && src != nullptr)
    {
        std::memcpy(m_txBuf.data() + m_txLen, src, n);
        m_txLen += n;
    }
    return n;
}

bool HostFastbootTcpTransport::IsConnected() noexcept
{
    return m_clientFd >= 0 || m_listenFd >= 0 || m_rxLen > 0U;
}

void HostBootSystemActions::LogLine(std::string_view line) noexcept
{
    (void)std::fprintf(stderr, "gbx_sim[boot]: %.*s\n", static_cast<int>(line.size()), line.data());
}

} // namespace gbx::simulator
