/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostSshTerminalPort.hpp
 *
 * POSIX PTY-backed `ITerminalSshPort` spawning real system `ssh` so the
 * Terminal app's SSH tab works interactively on Linux host builds without
 * adding external library dependencies.
 */

#pragma once

#include <cstddef>
#include <span>
#include <string_view>

#include "gbx/Applications/Terminal/TerminalLiveSession.hpp"

namespace gbx::simulator
{

/// @brief Live Linux SSH session transport backed by a non-blocking POSIX PTY.
class HostSshTerminalPort final : public apps::terminal::ITerminalSshPort
{
public:
    HostSshTerminalPort() noexcept = default;
    ~HostSshTerminalPort() override { Disconnect(); }
    HostSshTerminalPort(const HostSshTerminalPort&) = delete;
    HostSshTerminalPort& operator=(const HostSshTerminalPort&) = delete;

    [[nodiscard]] foundation::Status Connect(const apps::terminal::SshTarget& target,
                                             std::string_view vaultKeyId) noexcept override;
    [[nodiscard]] foundation::Expected<std::size_t>
    Send(std::span<const char> bytes) noexcept override;
    [[nodiscard]] foundation::Expected<std::size_t>
    PollReceive(std::span<char> outBytes) noexcept override;
    void Disconnect() noexcept override;
    [[nodiscard]] bool IsConnected() const noexcept override { return m_masterFd >= 0; }

private:
    int m_masterFd{-1};
    int m_childPid{-1};
};

} // namespace gbx::simulator
