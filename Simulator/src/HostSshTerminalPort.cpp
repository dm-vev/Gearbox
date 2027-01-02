/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostSshTerminalPort.cpp
 *
 * Non-blocking POSIX PTY wrapper launching `/usr/bin/env ssh` for Terminal's
 * SSH tab on Linux Host builds.
 */

#include "gbx/Simulator/HostSshTerminalPort.hpp"

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace gbx::simulator
{

foundation::Status HostSshTerminalPort::Connect(const apps::terminal::SshTarget& target,
                                                std::string_view /*vaultKeyId*/) noexcept
{
    Disconnect();
    if (target.host.empty())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const int masterFd = ::posix_openpt(O_RDWR | O_NOCTTY);
    if (masterFd < 0 || ::grantpt(masterFd) != 0 || ::unlockpt(masterFd) != 0)
    {
        if (masterFd >= 0)
        {
            (void)::close(masterFd);
        }
        return foundation::StatusCode::InputOutputError;
    }
    const char* slaveName = ::ptsname(masterFd);
    if (slaveName == nullptr)
    {
        (void)::close(masterFd);
        return foundation::StatusCode::InputOutputError;
    }
    std::array<char, 160U> dest{};
    if (!target.user.empty())
    {
        (void)std::snprintf(dest.data(), dest.size(), "%s@%s", target.user.c_str(),
                            target.host.c_str());
    }
    else
    {
        (void)std::snprintf(dest.data(), dest.size(), "%s", target.host.c_str());
    }
    std::array<char, 16U> portStr{};
    (void)std::snprintf(portStr.data(), portStr.size(), "%u",
                        static_cast<unsigned>(target.port != 0U ? target.port : 22U));
    const pid_t pid = ::fork();
    if (pid < 0)
    {
        (void)::close(masterFd);
        return foundation::StatusCode::InternalError;
    }
    if (pid == 0)
    {
        (void)::setsid();
        const int slaveFd = ::open(slaveName, O_RDWR);
        if (slaveFd >= 0)
        {
            (void)::ioctl(slaveFd, TIOCSCTTY, 0);
            (void)::dup2(slaveFd, STDIN_FILENO);
            (void)::dup2(slaveFd, STDOUT_FILENO);
            (void)::dup2(slaveFd, STDERR_FILENO);
            if (slaveFd > STDERR_FILENO)
            {
                (void)::close(slaveFd);
            }
        }
        (void)::close(masterFd);
        char* const argv[] = {
            const_cast<char*>("ssh"),
            const_cast<char*>("-tt"),
            const_cast<char*>("-o"),
            const_cast<char*>("BatchMode=yes"),
            const_cast<char*>("-o"),
            const_cast<char*>("StrictHostKeyChecking=accept-new"),
            const_cast<char*>("-p"),
            portStr.data(),
            dest.data(),
            nullptr,
        };
        (void)::execvp("ssh", argv);
        ::_exit(127);
    }
    const int fl = ::fcntl(masterFd, F_GETFL, 0);
    if (fl >= 0)
    {
        (void)::fcntl(masterFd, F_SETFL, fl | O_NONBLOCK);
    }
    m_masterFd = masterFd;
    m_childPid = static_cast<int>(pid);
    return foundation::Status::ok();
}

foundation::Expected<std::size_t> HostSshTerminalPort::Send(std::span<const char> bytes) noexcept
{
    if (m_masterFd < 0)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    const ssize_t n = ::write(m_masterFd, bytes.data(), bytes.size());
    if (n >= 0)
    {
        return static_cast<std::size_t>(n);
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK)
    {
        return std::size_t{0U};
    }
    return foundation::unexpected(foundation::Status{foundation::StatusCode::InputOutputError});
}

foundation::Expected<std::size_t>
HostSshTerminalPort::PollReceive(std::span<char> outBytes) noexcept
{
    if (m_masterFd < 0 || outBytes.empty())
    {
        return std::size_t{0U};
    }
    const ssize_t n = ::read(m_masterFd, outBytes.data(), outBytes.size());
    if (n > 0)
    {
        return static_cast<std::size_t>(n);
    }
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
    {
        return std::size_t{0U};
    }
    Disconnect();
    return std::size_t{0U};
}

void HostSshTerminalPort::Disconnect() noexcept
{
    if (m_masterFd >= 0)
    {
        (void)::close(m_masterFd);
        m_masterFd = -1;
    }
    if (m_childPid > 0)
    {
        (void)::kill(static_cast<pid_t>(m_childPid), SIGTERM);
        int status = 0;
        (void)::waitpid(static_cast<pid_t>(m_childPid), &status, WNOHANG);
        m_childPid = -1;
    }
}

} // namespace gbx::simulator
