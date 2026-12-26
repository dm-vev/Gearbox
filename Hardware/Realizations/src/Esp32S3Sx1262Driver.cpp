/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Sx1262Driver.cpp
 *
 * SX1262 SPI command serialization, BUSY-pin handshake, and transceiver FSM
 * transitions over `ISx1262Bus`. Fixed stack buffers; zero dynamic allocation.
 */

#include "gbx/Hardware/Realizations/Esp32S3Sx1262Driver.hpp"

#include <array>
#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::hardware::realizations
{
namespace
{

using foundation::read_big_endian_u16;
using foundation::write_big_endian_u16;
using foundation::write_big_endian_u32;

constexpr std::uint8_t kNopByte = 0x00U;

} // namespace

Esp32S3Sx1262Driver::Esp32S3Sx1262Driver(ISx1262Bus& bus, std::uint32_t busyTimeoutPolls) noexcept
    : m_bus(bus)
    , m_busyTimeoutPolls(busyTimeoutPolls == 0U ? kDefaultBusyTimeoutPolls : busyTimeoutPolls)
{
}

foundation::Status Esp32S3Sx1262Driver::WaitWhileBusy() noexcept
{
    for (std::uint32_t poll = 0U; poll < m_busyTimeoutPolls; ++poll)
    {
        if (!m_bus.ReadBusy())
        {
            return foundation::StatusCode::Ok;
        }
        m_bus.DelayUs(kBusyPollDelayUs);
    }
    m_state = Sx1262RadioState::Fault;
    return foundation::StatusCode::TimedOut;
}

foundation::Status Esp32S3Sx1262Driver::ExecuteCommand(std::span<const std::uint8_t> txData,
                                                       std::span<std::uint8_t> rxData) noexcept
{
    if (txData.size() != rxData.size())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (const auto busy = WaitWhileBusy(); !busy.is_ok())
    {
        return busy;
    }
    const auto xfer = m_bus.Transfer(txData, rxData);
    if (!xfer.is_ok())
    {
        m_state = Sx1262RadioState::Fault;
    }
    return xfer;
}

foundation::Status Esp32S3Sx1262Driver::WriteCommand(std::span<const std::uint8_t> txData) noexcept
{
    std::array<std::uint8_t, 16> scratchRx{};
    if (txData.size() > scratchRx.size())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    return ExecuteCommand(txData, std::span<std::uint8_t>{scratchRx.data(), txData.size()});
}

foundation::Status Esp32S3Sx1262Driver::WriteModeCommand(Sx1262Opcode opcode,
                                                         std::uint32_t timeoutSteps,
                                                         Sx1262RadioState nextState) noexcept
{
    if (timeoutSteps > kMaxTimeoutSteps)
    {
        return foundation::StatusCode::OutOfRange;
    }
    const std::array<std::uint8_t, 4> cmd{static_cast<std::uint8_t>(opcode),
                                          static_cast<std::uint8_t>((timeoutSteps >> 16U) & 0xFFU),
                                          static_cast<std::uint8_t>((timeoutSteps >> 8U) & 0xFFU),
                                          static_cast<std::uint8_t>(timeoutSteps & 0xFFU)};
    const auto status = WriteCommand(cmd);
    if (status.is_ok())
    {
        m_state = nextState;
    }
    return status;
}

foundation::Status Esp32S3Sx1262Driver::HardwareReset() noexcept
{
    m_bus.SetReset(true);
    m_bus.DelayUs(200U);
    m_bus.SetReset(false);
    m_bus.DelayUs(1'000U);
    const auto busy = WaitWhileBusy();
    if (busy.is_ok())
    {
        m_state = Sx1262RadioState::StandbyRc;
    }
    return busy;
}

foundation::Status Esp32S3Sx1262Driver::SetSleep(std::uint8_t sleepConfig) noexcept
{
    const std::array<std::uint8_t, 2> cmd{static_cast<std::uint8_t>(Sx1262Opcode::SetSleep),
                                          sleepConfig};
    const auto status = WriteCommand(cmd);
    if (status.is_ok())
    {
        m_state = Sx1262RadioState::Sleep;
    }
    return status;
}

foundation::Status Esp32S3Sx1262Driver::SetStandby(Sx1262StandbyMode mode) noexcept
{
    const std::array<std::uint8_t, 2> cmd{static_cast<std::uint8_t>(Sx1262Opcode::SetStandby),
                                          static_cast<std::uint8_t>(mode)};
    const auto status = WriteCommand(cmd);
    if (status.is_ok())
    {
        m_state = (mode == Sx1262StandbyMode::Xosc) ? Sx1262RadioState::StandbyXosc
                                                    : Sx1262RadioState::StandbyRc;
    }
    return status;
}

foundation::Status Esp32S3Sx1262Driver::SetPacketType(Sx1262PacketType packetType) noexcept
{
    const std::array<std::uint8_t, 2> cmd{static_cast<std::uint8_t>(Sx1262Opcode::SetPacketType),
                                          static_cast<std::uint8_t>(packetType)};
    return WriteCommand(cmd);
}

foundation::Status Esp32S3Sx1262Driver::SetRfFrequency(std::uint32_t frequencyHz) noexcept
{
    if (frequencyHz < kMinFrequencyHz || frequencyHz > kMaxFrequencyHz)
    {
        return foundation::StatusCode::OutOfRange;
    }
    std::array<std::uint8_t, 5> cmd{};
    cmd[0] = static_cast<std::uint8_t>(Sx1262Opcode::SetRfFrequency);
    write_big_endian_u32(cmd.data() + 1U, ComputeRfFrequencyRegister(frequencyHz));
    return WriteCommand(cmd);
}

foundation::Status Esp32S3Sx1262Driver::SetPaConfig(const Sx1262PaConfig& config) noexcept
{
    const std::array<std::uint8_t, 5> cmd{static_cast<std::uint8_t>(Sx1262Opcode::SetPaConfig),
                                          config.paDutyCycle, config.hpMax, config.deviceSel,
                                          config.paLut};
    return WriteCommand(cmd);
}

foundation::Status Esp32S3Sx1262Driver::SetTxParams(std::int8_t powerDbm,
                                                    Sx1262RampTime rampTime) noexcept
{
    if (powerDbm < kMinTxPowerDbm || powerDbm > kMaxTxPowerDbm)
    {
        return foundation::StatusCode::OutOfRange;
    }
    const std::array<std::uint8_t, 3> cmd{static_cast<std::uint8_t>(Sx1262Opcode::SetTxParams),
                                          static_cast<std::uint8_t>(powerDbm),
                                          static_cast<std::uint8_t>(rampTime)};
    return WriteCommand(cmd);
}

foundation::Status Esp32S3Sx1262Driver::SetBufferBaseAddress(std::uint8_t txBaseAddress,
                                                             std::uint8_t rxBaseAddress) noexcept
{
    const std::array<std::uint8_t, 3> cmd{
        static_cast<std::uint8_t>(Sx1262Opcode::SetBufferBaseAddress), txBaseAddress,
        rxBaseAddress};
    return WriteCommand(cmd);
}

foundation::Status
Esp32S3Sx1262Driver::SetModulationParams(const Sx1262ModulationConfig& config) noexcept
{
    const std::uint8_t cr = static_cast<std::uint8_t>(config.codingRate);
    if (config.spreadingFactor < 5U || config.spreadingFactor > 12U || cr < 1U || cr > 4U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const std::array<std::uint8_t, 5> cmd{
        static_cast<std::uint8_t>(Sx1262Opcode::SetModulationParams), config.spreadingFactor,
        static_cast<std::uint8_t>(config.bandwidth), cr,
        static_cast<std::uint8_t>(config.lowDataRateOptimize ? 1U : 0U)};
    return WriteCommand(cmd);
}

foundation::Status Esp32S3Sx1262Driver::SetPacketParams(const Sx1262PacketConfig& config) noexcept
{
    std::array<std::uint8_t, 7> cmd{};
    cmd[0] = static_cast<std::uint8_t>(Sx1262Opcode::SetPacketParams);
    write_big_endian_u16(cmd.data() + 1U, config.preambleLength);
    cmd[3] = config.implicitHeader ? 1U : 0U;
    cmd[4] = config.payloadLength;
    cmd[5] = config.crcEnabled ? 1U : 0U;
    cmd[6] = config.invertIq ? 1U : 0U;
    return WriteCommand(cmd);
}

foundation::Status Esp32S3Sx1262Driver::SetDioIrqParams(std::uint16_t irqMask,
                                                        std::uint16_t dio1Mask,
                                                        std::uint16_t dio2Mask,
                                                        std::uint16_t dio3Mask) noexcept
{
    std::array<std::uint8_t, 9> cmd{};
    cmd[0] = static_cast<std::uint8_t>(Sx1262Opcode::SetDioIrqParams);
    write_big_endian_u16(cmd.data() + 1U, irqMask);
    write_big_endian_u16(cmd.data() + 3U, dio1Mask);
    write_big_endian_u16(cmd.data() + 5U, dio2Mask);
    write_big_endian_u16(cmd.data() + 7U, dio3Mask);
    return WriteCommand(cmd);
}

foundation::Expected<std::uint16_t> Esp32S3Sx1262Driver::GetIrqStatus() noexcept
{
    const std::array<std::uint8_t, 4> tx{static_cast<std::uint8_t>(Sx1262Opcode::GetIrqStatus),
                                         kNopByte, kNopByte, kNopByte};
    std::array<std::uint8_t, 4> rx{};
    if (const auto status = ExecuteCommand(tx, rx); !status.is_ok())
    {
        return status;
    }
    return read_big_endian_u16(rx.data() + 2U);
}

foundation::Status Esp32S3Sx1262Driver::ClearIrqStatus(std::uint16_t irqMask) noexcept
{
    std::array<std::uint8_t, 3> cmd{};
    cmd[0] = static_cast<std::uint8_t>(Sx1262Opcode::ClearIrqStatus);
    write_big_endian_u16(cmd.data() + 1U, irqMask);
    return WriteCommand(cmd);
}

foundation::Status Esp32S3Sx1262Driver::WriteBuffer(std::uint8_t offset,
                                                    std::span<const std::uint8_t> payload) noexcept
{
    if (payload.size() > kMaxPayloadBytes)
    {
        return foundation::StatusCode::MessageTooLarge;
    }
    std::array<std::uint8_t, kMaxPayloadBytes + 2U> tx{};
    std::array<std::uint8_t, kMaxPayloadBytes + 2U> rx{};
    tx[0] = static_cast<std::uint8_t>(Sx1262Opcode::WriteBuffer);
    tx[1] = offset;
    if (!payload.empty())
    {
        std::memcpy(tx.data() + 2U, payload.data(), payload.size());
    }
    const std::size_t frameLen = payload.size() + 2U;
    return ExecuteCommand(std::span<const std::uint8_t>{tx.data(), frameLen},
                          std::span<std::uint8_t>{rx.data(), frameLen});
}

foundation::Status Esp32S3Sx1262Driver::ReadBuffer(std::uint8_t offset,
                                                   std::span<std::uint8_t> outPayload) noexcept
{
    if (outPayload.size() > kMaxPayloadBytes)
    {
        return foundation::StatusCode::MessageTooLarge;
    }
    std::array<std::uint8_t, kMaxPayloadBytes + 3U> tx{};
    std::array<std::uint8_t, kMaxPayloadBytes + 3U> rx{};
    tx[0] = static_cast<std::uint8_t>(Sx1262Opcode::ReadBuffer);
    tx[1] = offset;
    tx[2] = kNopByte;
    const std::size_t frameLen = outPayload.size() + 3U;
    if (const auto status = ExecuteCommand(std::span<const std::uint8_t>{tx.data(), frameLen},
                                           std::span<std::uint8_t>{rx.data(), frameLen});
        !status.is_ok())
    {
        return status;
    }
    if (!outPayload.empty())
    {
        std::memcpy(outPayload.data(), rx.data() + 3U, outPayload.size());
    }
    return foundation::StatusCode::Ok;
}

foundation::Expected<Sx1262RxBufferStatus> Esp32S3Sx1262Driver::GetRxBufferStatus() noexcept
{
    const std::array<std::uint8_t, 4> tx{static_cast<std::uint8_t>(Sx1262Opcode::GetRxBufferStatus),
                                         kNopByte, kNopByte, kNopByte};
    std::array<std::uint8_t, 4> rx{};
    if (const auto status = ExecuteCommand(tx, rx); !status.is_ok())
    {
        return status;
    }
    return Sx1262RxBufferStatus{rx[2], rx[3]};
}

foundation::Expected<Sx1262PacketStatus> Esp32S3Sx1262Driver::GetPacketStatus() noexcept
{
    const std::array<std::uint8_t, 5> tx{static_cast<std::uint8_t>(Sx1262Opcode::GetPacketStatus),
                                         kNopByte, kNopByte, kNopByte, kNopByte};
    std::array<std::uint8_t, 5> rx{};
    if (const auto status = ExecuteCommand(tx, rx); !status.is_ok())
    {
        return status;
    }
    return Sx1262PacketStatus{DecodeRssiDbm(rx[2]), DecodeSnrQuarterDb(rx[3]),
                              DecodeRssiDbm(rx[4])};
}

foundation::Status Esp32S3Sx1262Driver::SetTx(std::uint32_t timeoutSteps) noexcept
{
    return WriteModeCommand(Sx1262Opcode::SetTx, timeoutSteps, Sx1262RadioState::Tx);
}

foundation::Status Esp32S3Sx1262Driver::SetRx(std::uint32_t timeoutSteps) noexcept
{
    return WriteModeCommand(Sx1262Opcode::SetRx, timeoutSteps, Sx1262RadioState::Rx);
}

} // namespace gbx::hardware::realizations
