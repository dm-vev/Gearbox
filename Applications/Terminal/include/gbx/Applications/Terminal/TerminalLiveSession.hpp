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
#include <array>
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
    [[nodiscard]] virtual bool Ready() const noexcept { return IsOpen(); }
    [[nodiscard]] virtual std::uint32_t BaudRate() const noexcept { return 0; }
};

/// @brief Connects `Vt100TerminalCore` to live SSH (via Vault key ID) and UART/USB-CDC monitor.
class TerminalLiveSession
{
public:
    explicit TerminalLiveSession(Vt100TerminalCore& core, ITerminalSshPort* ssh = nullptr,
                                 ITerminalSerialPort* serial = nullptr) noexcept
        : m_core(core)
        , m_ssh(ssh)
        , m_usb(serial)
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

    Vt100TerminalCore& Screen() noexcept { return m_core; }
    bool SerialReady() const noexcept { return m_serial && m_serial->Ready(); }
    bool UsingUart() const noexcept { return m_serial && m_serial == m_uart; }
    void BindUart(ITerminalSerialPort* uart) noexcept
    {
        if (UsingUart())
        {
            CloseSerialMonitor();
            m_serial = m_usb;
        }
        m_uart = uart;
    }
    [[nodiscard]] foundation::Status SelectSerial(bool uart) noexcept
    {
        auto* next = uart ? m_uart : m_usb;
        if (!next)
            return foundation::StatusCode::NotSupported;
        if (next == m_serial && next->IsOpen())
        {
            m_core.SetActiveTab(TerminalTab::UartMonitor);
            return foundation::Status::ok();
        }
        const auto st = next->Open(m_baudRate);
        if (!st.is_ok())
            return st;
        if (next != m_serial)
            CloseSerialMonitor();
        m_serial = next;
        m_core.SetActiveTab(TerminalTab::UartMonitor);
        return foundation::Status::ok();
    }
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

        return foundation::Status::ok();
    }

    void CloseSerialMonitor() noexcept
    {
        m_queued = 0;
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
            if (!SerialReady())
                return foundation::unexpected(
                    foundation::Status{foundation::StatusCode::DeviceOffline});
            if (bytes.size() > m_tx.size() - m_queued)
                return foundation::unexpected(
                    foundation::Status{foundation::StatusCode::QueueFull});
            std::copy(bytes.begin(), bytes.end(), m_tx.begin() + m_queued);
            m_queued += bytes.size();
            const auto st = FlushSerial();
            if (!st.is_ok())
                return foundation::unexpected(st);
            return bytes.size();
        }
        return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
    }

    /// @brief Polls incoming bytes from SSH/UART into `Vt100TerminalCore` using `rxScratch`.
    [[nodiscard]] foundation::Expected<std::size_t> PollReceive(std::span<char> rxScratch) noexcept
    {
        if (m_queued)
        {
            const auto st = FlushSerial();
            if (!st.is_ok())
                return foundation::unexpected(st);
        }
        foundation::Expected<std::size_t> rx = 0U;
        if (m_core.GetActiveTab() == TerminalTab::SshSession && m_ssh != nullptr &&
            m_ssh->IsConnected())
        {
            rx = m_ssh->PollReceive(rxScratch);
        }
        else if (m_core.GetActiveTab() == TerminalTab::UartMonitor)
        {
            if (!m_serial || !m_serial->IsOpen())
                return foundation::unexpected(
                    foundation::Status{foundation::StatusCode::DeviceOffline});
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
    [[nodiscard]] std::uint32_t BaudRate() const noexcept
    {
        return (m_serial && m_serial->BaudRate()) ? m_serial->BaudRate() : m_baudRate;
    }

private:
    [[nodiscard]] foundation::Status FlushSerial() noexcept
    {
        using Code = foundation::StatusCode;
        if (!SerialReady())
        {
            m_queued = 0;
            return Code::DeviceOffline;
        }
        const auto n = m_serial->Write({m_tx.data(), m_queued});
        if (!n && n.error().code() == Code::WouldBlock)
            return Code::Ok;
        if (!n || *n > m_queued)
        {
            m_queued = 0;
            return n ? foundation::Status{Code::ProtocolError} : n.error();
        }
        if (*n)
        {
            std::move(m_tx.begin() + *n, m_tx.begin() + m_queued, m_tx.begin());
            m_queued -= *n;
        }
        return Code::Ok;
    }
    std::array<char, 64> m_tx{};
    std::size_t m_queued{};
    ITerminalSerialPort* m_uart{};
    Vt100TerminalCore& m_core;
    ITerminalSshPort* m_ssh{nullptr};
    ITerminalSerialPort* m_usb{};
    ITerminalSerialPort* m_serial{nullptr};
    std::uint32_t m_baudRate{115200U};
};

} // namespace gbx::apps::terminal
