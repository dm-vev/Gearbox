/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   UsbCdcSerial.cpp
 *
 * USB CDC-ACM virtual serial ring buffer and line-oriented shell command dispatcher.
 */

#include "gbx/Hardware/Realizations/UsbCdcSerial.hpp"

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::hardware::realizations
{

foundation::Status UsbCdcSerial::SetLineCoding(std::span<const std::uint8_t> payload) noexcept
{
    if (payload.size() != 7U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const std::uint32_t baud = foundation::read_little_endian_u32(payload.data());
    const std::uint8_t stop = payload[4];
    const std::uint8_t parity = payload[5];
    const std::uint8_t bits = payload[6];
    if (baud == 0U || stop > 2U || parity > 4U || (bits < 5U || bits > 8U))
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_lineCoding = UsbCdcLineCoding{baud, stop, parity, bits};
    return foundation::Status::ok();
}

void UsbCdcSerial::EncodeLineCoding(std::span<std::uint8_t, 7U> out) const noexcept
{
    foundation::write_little_endian_u32(out.data(), m_lineCoding.baudRate);
    out[4] = m_lineCoding.stopBits;
    out[5] = m_lineCoding.parity;
    out[6] = m_lineCoding.dataBits;
}

void UsbCdcSerial::SetControlLineState(std::uint16_t wValue) noexcept
{
    m_dtrAsserted = (wValue & 0x01U) != 0U;
    m_rtsAsserted = (wValue & 0x02U) != 0U;
}

void UsbCdcSerial::RegisterShellCallback(UsbCdcShellCallback cb, void* context) noexcept
{
    m_shellCb = cb;
    m_shellCtx = context;
}

std::size_t UsbCdcSerial::PushHostRxBytes(std::span<const std::uint8_t> data) noexcept
{
    std::size_t pushed = 0U;
    for (const std::uint8_t b : data)
    {
        if (m_rxCount == kRingBytes)
        {
            break;
        }
        m_rxRing[m_rxHead] = b;
        m_rxHead = (m_rxHead + 1U) % kRingBytes;
        m_rxCount += 1U;
        m_rxTotalBytes += 1ULL;
        pushed += 1U;
    }
    return pushed;
}

std::size_t UsbCdcSerial::PopHostTxBytes(std::span<std::uint8_t> out) noexcept
{
    std::size_t popped = 0U;
    while (popped < out.size() && m_txCount > 0U)
    {
        out[popped++] = m_txRing[m_txTail];
        m_txTail = (m_txTail + 1U) % kRingBytes;
        m_txCount -= 1U;
    }
    return popped;
}

foundation::Expected<std::size_t> UsbCdcSerial::Read(std::span<std::uint8_t> out) noexcept
{
    std::size_t readCount = 0U;
    while (readCount < out.size() && m_rxCount > 0U)
    {
        out[readCount++] = m_rxRing[m_rxTail];
        m_rxTail = (m_rxTail + 1U) % kRingBytes;
        m_rxCount -= 1U;
    }
    return readCount;
}

foundation::Expected<std::size_t> UsbCdcSerial::Write(std::span<const std::uint8_t> data) noexcept
{
    std::size_t written = 0U;
    for (const std::uint8_t b : data)
    {
        if (m_txCount == kRingBytes)
        {
            break;
        }
        m_txRing[m_txHead] = b;
        m_txHead = (m_txHead + 1U) % kRingBytes;
        m_txCount += 1U;
        m_txTotalBytes += 1ULL;
        written += 1U;
    }
    return written;
}

void UsbCdcSerial::WriteText(std::string_view text) noexcept
{
    const auto bytes = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
    (void)Write(bytes);
}

void UsbCdcSerial::ExecuteLine(std::string_view line) noexcept
{
    if (line.empty())
    {
        return;
    }
    if (m_shellCb != nullptr)
    {
        std::array<char, 128U> resp{};
        std::size_t respLen = 0U;
        m_shellCb(m_shellCtx, line, resp, respLen);
        if (respLen > 0U)
        {
            const std::size_t clamped = respLen < resp.size() ? respLen : resp.size();
            WriteText(std::string_view{resp.data(), clamped});
            return;
        }
    }
    if (line == "help")
    {
        WriteText("cmds: help mode fastboot\r\n");
    }
    else if (line == "ping")
    {
        WriteText("pong\r\n");
    }
    else
    {
        WriteText("err: unknown\r\n");
    }
}

std::size_t UsbCdcSerial::PumpShellCommands() noexcept
{
    std::size_t executed = 0U;
    while (m_rxCount > 0U)
    {
        const auto ch = static_cast<char>(m_rxRing[m_rxTail]);
        m_rxTail = (m_rxTail + 1U) % kRingBytes;
        m_rxCount -= 1U;
        if (ch == '\r' || ch == '\n')
        {
            if (m_lineLen > 0U)
            {
                ExecuteLine(std::string_view{m_lineBuf.data(), m_lineLen});
                m_lineLen = 0U;
                executed += 1U;
            }
        }
        else if (m_lineLen < kMaxLineBytes)
        {
            m_lineBuf[m_lineLen++] = ch;
        }
    }
    return executed;
}

void UsbCdcSerial::Reset() noexcept
{
    m_rxHead = 0U;
    m_rxTail = 0U;
    m_rxCount = 0U;
    m_txHead = 0U;
    m_txTail = 0U;
    m_txCount = 0U;
    m_lineLen = 0U;
    m_dtrAsserted = false;
    m_rtsAsserted = false;
}

} // namespace gbx::hardware::realizations
