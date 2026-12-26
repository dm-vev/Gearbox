/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   UsbCdcSerial.hpp
 *
 * Freestanding USB CDC-ACM virtual serial stream with line-coding state, ring-buffered
 * RX/TX endpoints, and a pluggable minimal serial shell command hook.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero FreeRTOS, zero heap.
 *   - Small bounded inline rings (256 B RX + 256 B TX) keeping `.bss` well under budget.
 *   - Zero OS or application domain concepts inside Layer 1 Hardware.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::hardware::realizations
{

/// @brief USB CDC-ACM PSTN `LINE_CODING` payload (7 bytes little-endian).
struct UsbCdcLineCoding
{
    std::uint32_t baudRate{115200U};
    std::uint8_t stopBits{0U}; ///< 0 = 1 stop bit, 1 = 1.5, 2 = 2.
    std::uint8_t parity{0U};   ///< 0 = None, 1 = Odd, 2 = Even, 3 = Mark, 4 = Space.
    std::uint8_t dataBits{8U}; ///< Valid values: 5, 6, 7, 8, or 16.
};

/// @brief Callback invoked when a complete CR/LF-terminated shell command line arrives over CDC.
using UsbCdcShellCallback = void (*)(void* context, std::string_view commandLine,
                                     std::span<char> responseOut,
                                     std::size_t& responseLen) noexcept;

/// @brief Compact USB CDC-ACM serial endpoint bridge and line-editor shell dispatcher.
class UsbCdcSerial
{
public:
    static constexpr std::size_t kRingBytes = 256U;
    static constexpr std::size_t kMaxLineBytes = 64U;

    UsbCdcSerial() noexcept = default;

    /// @brief Applies a 7-byte CDC `SET_LINE_CODING` control payload.
    [[nodiscard]] foundation::Status SetLineCoding(std::span<const std::uint8_t> payload) noexcept;

    /// @brief Encodes the current line coding into a 7-byte `GET_LINE_CODING` payload.
    void EncodeLineCoding(std::span<std::uint8_t, 7U> out) const noexcept;

    /// @brief Updates host DTR/RTS control line state (`SET_CONTROL_LINE_STATE`).
    void SetControlLineState(std::uint16_t wValue) noexcept;

    /// @brief Registers an optional command callback invoked by `PumpShellCommands()`.
    void RegisterShellCallback(UsbCdcShellCallback cb, void* context) noexcept;

    /// @brief Feeds incoming bulk-OUT bytes from the USB host into the RX ring.
    [[nodiscard]] std::size_t PushHostRxBytes(std::span<const std::uint8_t> data) noexcept;

    /// @brief Drains queued device-TX bytes destined for the USB host bulk-IN endpoint.
    [[nodiscard]] std::size_t PopHostTxBytes(std::span<std::uint8_t> out) noexcept;

    /// @brief Reads received bytes into a device-side consumer buffer.
    [[nodiscard]] foundation::Expected<std::size_t> Read(std::span<std::uint8_t> out) noexcept;

    /// @brief Writes bytes from device firmware into the outgoing TX ring.
    [[nodiscard]] foundation::Expected<std::size_t>
    Write(std::span<const std::uint8_t> data) noexcept;

    /// @brief Consumes complete CR/LF lines from RX and dispatches to built-in or hook commands.
    /// @return Number of command lines executed during this pump cycle.
    [[nodiscard]] std::size_t PumpShellCommands() noexcept;

    [[nodiscard]] bool IsDtrAsserted() const noexcept { return m_dtrAsserted; }
    [[nodiscard]] bool IsRtsAsserted() const noexcept { return m_rtsAsserted; }
    [[nodiscard]] std::uint32_t BaudRate() const noexcept { return m_lineCoding.baudRate; }
    [[nodiscard]] const UsbCdcLineCoding& LineCoding() const noexcept { return m_lineCoding; }
    [[nodiscard]] std::uint64_t RxByteCount() const noexcept { return m_rxTotalBytes; }
    [[nodiscard]] std::uint64_t TxByteCount() const noexcept { return m_txTotalBytes; }
    [[nodiscard]] std::size_t RxAvailable() const noexcept { return m_rxCount; }
    [[nodiscard]] std::size_t TxPending() const noexcept { return m_txCount; }
    void Reset() noexcept;

private:
    void ExecuteLine(std::string_view line) noexcept;
    void WriteText(std::string_view text) noexcept;

    UsbCdcLineCoding m_lineCoding{};
    bool m_dtrAsserted{false};
    bool m_rtsAsserted{false};
    std::array<std::uint8_t, kRingBytes> m_rxRing{};
    std::array<std::uint8_t, kRingBytes> m_txRing{};
    std::size_t m_rxHead{0U};
    std::size_t m_rxTail{0U};
    std::size_t m_rxCount{0U};
    std::size_t m_txHead{0U};
    std::size_t m_txTail{0U};
    std::size_t m_txCount{0U};
    std::array<char, kMaxLineBytes> m_lineBuf{};
    std::size_t m_lineLen{0U};
    std::uint64_t m_rxTotalBytes{0ULL};
    std::uint64_t m_txTotalBytes{0ULL};
    UsbCdcShellCallback m_shellCb{nullptr};
    void* m_shellCtx{nullptr};
};

} // namespace gbx::hardware::realizations
