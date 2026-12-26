/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Sx1262Calibration.cpp
 *
 * SX1262 BUSY-guarded register, DIO2 RF switch, DIO3 TCXO, full-block
 * calibration, and frequency-band image calibration commands (DS §9/§13.3.6).
 */

#include "gbx/Hardware/Realizations/Esp32S3Sx1262Transceiver.hpp"

#include <array>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::hardware::realizations
{
namespace fnd = foundation;

fnd::Status Esp32S3Sx1262Transceiver::WaitWhileBusy() noexcept
{
    for (std::uint32_t poll = 0U; poll < m_busyTimeoutPolls; ++poll)
    {
        if (!m_bus.ReadBusy())
        {
            return fnd::StatusCode::Ok;
        }
        m_bus.DelayUs(Esp32S3Sx1262Driver::kBusyPollDelayUs);
    }
    return fnd::StatusCode::TimedOut;
}

fnd::Status Esp32S3Sx1262Transceiver::SendRawCommand(std::span<const std::uint8_t> cmd) noexcept
{
    if (cmd.empty() || cmd.size() > 8U)
    {
        return fnd::StatusCode::InvalidArgument;
    }
    if (const auto st = WaitWhileBusy(); !st.is_ok())
    {
        return st;
    }
    std::array<std::uint8_t, 8U> rx{};
    return m_bus.Transfer(cmd, std::span<std::uint8_t>{rx.data(), cmd.size()});
}

fnd::Status Esp32S3Sx1262Transceiver::WriteSyncWord(std::uint16_t syncWord) noexcept
{
    std::array<std::uint8_t, 5U> tx{static_cast<std::uint8_t>(Sx1262Opcode::WriteRegister)};
    fnd::write_big_endian_u16(tx.data() + 1U, kRegLoRaSyncWordMsb);
    fnd::write_big_endian_u16(tx.data() + 3U, syncWord);
    return SendRawCommand(tx);
}

fnd::Status Esp32S3Sx1262Transceiver::CalibrateImageForBand(std::uint32_t frequencyHz) noexcept
{
    std::uint8_t f1 = 0xE1U;
    std::uint8_t f2 = 0xE9U;
    if (frequencyHz <= 455'000'000U)
    {
        f1 = 0x6BU;
        f2 = 0x6FU;
    }
    else if (frequencyHz <= 640'000'000U)
    {
        f1 = 0x75U;
        f2 = 0x81U;
    }
    else if (frequencyHz <= 825'000'000U)
    {
        f1 = 0xC1U;
        f2 = 0xC5U;
    }
    else if (frequencyHz <= 886'000'000U)
    {
        f1 = 0xD7U;
        f2 = 0xDBU;
    }
    const std::array<std::uint8_t, 3U> tx{kOpcodeCalibrateImage, f1, f2};
    return SendRawCommand(tx);
}

fnd::Status
Esp32S3Sx1262Transceiver::ConfigureBoardControls(const Sx1262RfProfile& profile) noexcept
{
    if (profile.useDio2RfSwitch)
    {
        const std::array<std::uint8_t, 2U> tx{kOpcodeSetDio2RfSwitchCtrl, 0x01U};
        if (const auto st = SendRawCommand(tx); !st.is_ok())
        {
            return st;
        }
    }
    if (profile.useDio3Tcxo)
    {
        const std::array<std::uint8_t, 5U> tcxo{kOpcodeSetDio3TcxoCtrl, 0x02U, 0x00U, 0x01U, 0x40U};
        const std::array<std::uint8_t, 3U> clrErr{kOpcodeClearDeviceErrors, 0x00U, 0x00U};
        const std::array<std::uint8_t, 2U> calAll{kOpcodeCalibrate, 0x7FU};
        if (const auto st = SendRawCommand(tcxo); !st.is_ok())
        {
            return st;
        }
        if (const auto st = SendRawCommand(clrErr); !st.is_ok())
        {
            return st;
        }
        if (const auto st = SendRawCommand(calAll); !st.is_ok())
        {
            return st;
        }
    }
    return fnd::StatusCode::Ok;
}

} // namespace gbx::hardware::realizations
