/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: Terminal
 * File:   TerminalLiveSession.hpp
 *
 * Live SSH session hook (referencing SecurityVault key IDs without exposing
 * private keys) and UART/USB-CDC serial monitor bridge feeding ANSI/UTF-8 data
 * straight into `Vt100TerminalCore`, plus scrollback & tab navigation helpers.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Zero plaintext SSH keys retained in Terminal memory; passes opaque key ID.
 *   - Zero static mutable `.bss`/`.data`.
 *
 * Concurrency:
 *   - Single-threaded terminal UI polling loop.
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/Terminal/Vt100TerminalCore.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::terminal
{

/// @brief Portable SSH transport hook backed by networking + Keymaster/Vault key ID.
class ITerminalSshPort
{
public:
    virtual ~ITerminalSshPort() noexcept = default;

    [[nodiscard]] virtual foundation::Status Connect(const SshTarget& target,
                                                     std::string_view vaultKeyId) noexcept = 0;
    [[nodiscard]] virtual foundation::Expected<std::size_t>
    Send(std::span<const char> bytes) noexcept = 0;
    [[nodiscard]] virtual foundation::Expected<std::size_t>
    PollReceive(std::span<char> outBytes) noexcept = 0;
    virtual void Disconnect() noexcept = 0;
    [[nodiscard]] virtual bool IsConnected() const noexcept = 0;
};

/// @brief Portable live UART / USB-CDC serial monitor port.
class ITerminalSerialPort
{
public:
    virtual ~ITerminalSerialPort() noexcept = default;

    [[nodiscard]] virtual foundation::Status Open(std::uint32_t baudRate) noexcept = 0;
    [[nodiscard]] virtual foundation::Expected<std::size_t>
    Write(std::span<const char> bytes) noexcept = 0;
    [[nodiscard]] virtual foundation::Expected<std::size_t>
    Read(std::span<char> outBytes) noexcept = 0;
    virtual void Close() noexcept = 0;
    [[nodiscard]] virtual bool IsOpen() const noexcept = 0;
};

/// @brief Connects `Vt100TerminalCore` to live SSH (via Vault key ID) and UART/USB-CDC monitor.
class TerminalLiveSession
{
public:
    explicit TerminalLiveSession(Vt100TerminalCore& core, ITerminalSshPort* ssh = nullptr,
                                 ITerminalSerialPort* serial = nullptr) noexcept
        : m_core(core)
        , m_ssh(ssh)
        , m_serial(serial)
    {
    }

    /// @brief Opens an SSH session referencing a Vault key ID and switches to the SSH tab.
    [[nodiscard]] foundation::Status ConnectSsh(std::string_view rawTarget,
                                                std::string_view vaultKeyId) noexcept
    {
        if (m_ssh == nullptr)
        {
            return foundation::Status{foundation::StatusCode::NotSupported};
        }
        if (vaultKeyId.empty())
        {
            return foundation::Status{foundation::StatusCode::InvalidArgument};
        }
        const auto target = Vt100TerminalCore::ParseSshTarget(rawTarget);
        if (!target.has_value())
        {
            return target.error();
        }
        if (const auto st = m_ssh->Connect(target.value(), vaultKeyId); !st.is_ok())
        {
            return st;
        }
        m_core.SetActiveTab(TerminalTab::SshSession);
        m_core.WriteUtf8("\x1b[32mSSH connected\x1b[0m\n");
        return foundation::Status::ok();
    }

    void DisconnectSsh() noexcept
    {
        if (m_ssh != nullptr && m_ssh->IsConnected())
        {
            m_ssh->Disconnect();
            m_core.WriteUtf8("\x1b[33mSSH closed\x1b[0m\n");
        }
    }

    /// @brief Opens live UART/USB-CDC serial monitor and switches to the UART tab.
    [[nodiscard]] foundation::Status OpenSerialMonitor(std::uint32_t baudRate = 115200U) noexcept
    {
        if (m_serial == nullptr)
        {
            return foundation::Status{foundation::StatusCode::NotSupported};
        }
        if (const auto st = m_serial->Open(baudRate); !st.is_ok())
        {
            return st;
        }
        m_baudRate = baudRate;
        m_core.SetActiveTab(TerminalTab::UartMonitor);
        m_core.WriteUtf8("\x1b[36mSerial online\x1b[0m\n");
        return foundation::Status::ok();
    }

    void CloseSerialMonitor() noexcept
    {
        if (m_serial != nullptr && m_serial->IsOpen())
        {
            m_serial->Close();
        }
    }

    /// @brief Sends typed input to the currently active transport (SSH or UART/CDC).
    [[nodiscard]] foundation::Expected<std::size_t> SendInput(std::string_view text) noexcept
    {
        const std::span<const char> bytes{text.data(), text.size()};
        if (m_core.GetActiveTab() == TerminalTab::SshSession)
        {
            return (m_ssh != nullptr && m_ssh->IsConnected())
                       ? m_ssh->Send(bytes)
                       : foundation::unexpected(
                             foundation::Status{foundation::StatusCode::InvalidState});
        }
        if (m_core.GetActiveTab() == TerminalTab::UartMonitor)
        {
            return (m_serial != nullptr && m_serial->IsOpen())
                       ? m_serial->Write(bytes)
                       : foundation::unexpected(
                             foundation::Status{foundation::StatusCode::InvalidState});
        }
        return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
    }

    /// @brief Polls incoming bytes from SSH/UART into `Vt100TerminalCore` using `rxScratch`.
    [[nodiscard]] foundation::Expected<std::size_t> PollReceive(std::span<char> rxScratch) noexcept
    {
        foundation::Expected<std::size_t> rx = 0U;
        if (m_core.GetActiveTab() == TerminalTab::SshSession && m_ssh != nullptr &&
            m_ssh->IsConnected())
        {
            rx = m_ssh->PollReceive(rxScratch);
        }
        else if (m_core.GetActiveTab() == TerminalTab::UartMonitor && m_serial != nullptr &&
                 m_serial->IsOpen())
        {
            rx = m_serial->Read(rxScratch);
        }
        else
        {
            return 0U;
        }
        if (rx.has_value() && rx.value() > 0U)
        {
            const std::size_t rxLen = std::min(rx.value(), rxScratch.size());
            m_core.WriteUtf8({rxScratch.data(), rxLen});
            return rxLen;
        }
        return rx;
    }

    /// @brief Cycles forward/backward across Local Shell, SSH, and UART Monitor tabs.
    void CycleTab(std::int32_t delta) noexcept
    {
        const int cur = static_cast<int>(m_core.GetActiveTab());
        const int next = ((cur + delta) % 3 + 3) % 3;
        m_core.SetActiveTab(static_cast<TerminalTab>(next));
    }

    void ScrollPageUp(std::int32_t pageLines = 8) noexcept { m_core.ScrollBy(pageLines); }
    void ScrollPageDown(std::int32_t pageLines = 8) noexcept { m_core.ScrollBy(-pageLines); }
    void ScrollToBottom() noexcept
    {
        m_core.ScrollBy(-static_cast<std::int32_t>(Vt100TerminalCore::kRows));
    }

    void SetSshPort(ITerminalSshPort* ssh) noexcept { m_ssh = ssh; }

    [[nodiscard]] std::uint32_t BaudRate() const noexcept { return m_baudRate; }

private:
    Vt100TerminalCore& m_core;
    ITerminalSshPort* m_ssh{nullptr};
    ITerminalSerialPort* m_serial{nullptr};
    std::uint32_t m_baudRate{115200U};
};

} // namespace gbx::apps::terminal
