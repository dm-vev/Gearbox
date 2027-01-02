/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Sx1262Power.cpp
 *
 * SX1262 power/regulator configuration, RX duty-cycle scheduling, CAD mode,
 * boosted RX gain register updates, and SNR-adaptive TX power control.
 */

#include "gbx/Hardware/Realizations/Esp32S3Sx1262Driver.hpp"

#include <array>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::hardware::realizations
{
namespace
{

constexpr std::uint16_t kRxGainRegisterAddress = 0x08ACU;
constexpr std::uint8_t kRxGainPowerSaving = 0x94U;
constexpr std::uint8_t kRxGainBoosted = 0x96U;
constexpr std::uint8_t kMaxCadSymbolNum = 4U;
constexpr std::uint8_t kMaxCadExitMode = 1U;
constexpr std::uint8_t kFallbackStandbyRc = 0x20U;
constexpr std::uint8_t kFallbackStandbyXosc = 0x30U;
constexpr std::uint8_t kFallbackFs = 0x40U;
constexpr std::int8_t kAdaptiveMinPowerDbm = 2;

} // namespace

foundation::Status Esp32S3Sx1262Driver::SetRegulatorMode(bool useDcDc) noexcept
{
    const std::array<std::uint8_t, 2> cmd{
        static_cast<std::uint8_t>(Sx1262Opcode::SetRegulatorMode),
        static_cast<std::uint8_t>(useDcDc ? 0x01U : 0x00U),
    };
    return WriteCommand(cmd);
}

foundation::Status Esp32S3Sx1262Driver::SetRxDutyCycle(std::uint32_t rxSteps,
                                                       std::uint32_t sleepSteps) noexcept
{
    if (!rxSteps || !sleepSteps || rxSteps > kMaxTimeoutSteps || sleepSteps > kMaxTimeoutSteps)
    {
        return foundation::StatusCode::OutOfRange;
    }
    const std::array<std::uint8_t, 7> cmd{
        static_cast<std::uint8_t>(Sx1262Opcode::SetRxDutyCycle),
        static_cast<std::uint8_t>((rxSteps >> 16U) & 0xFFU),
        static_cast<std::uint8_t>((rxSteps >> 8U) & 0xFFU),
        static_cast<std::uint8_t>(rxSteps & 0xFFU),
        static_cast<std::uint8_t>((sleepSteps >> 16U) & 0xFFU),
        static_cast<std::uint8_t>((sleepSteps >> 8U) & 0xFFU),
        static_cast<std::uint8_t>(sleepSteps & 0xFFU),
    };
    const auto status = WriteCommand(cmd);
    if (status.is_ok())
    {
        m_state = Sx1262RadioState::DutyCycle;
    }
    return status;
}

foundation::Status Esp32S3Sx1262Driver::SetCadParams(std::uint8_t symbolNum, std::uint8_t detPeak,
                                                     std::uint8_t detMin, std::uint8_t exitMode,
                                                     std::uint32_t timeoutSteps) noexcept
{
    if (timeoutSteps > kMaxTimeoutSteps)
    {
        return foundation::StatusCode::OutOfRange;
    }
    if (symbolNum > kMaxCadSymbolNum || exitMode > kMaxCadExitMode)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const std::array<std::uint8_t, 8> cmd{
        static_cast<std::uint8_t>(Sx1262Opcode::SetCadParams),
        symbolNum,
        detPeak,
        detMin,
        exitMode,
        static_cast<std::uint8_t>((timeoutSteps >> 16U) & 0xFFU),
        static_cast<std::uint8_t>((timeoutSteps >> 8U) & 0xFFU),
        static_cast<std::uint8_t>(timeoutSteps & 0xFFU),
    };
    return WriteCommand(cmd);
}

foundation::Status Esp32S3Sx1262Driver::SetCad() noexcept
{
    const std::array<std::uint8_t, 1> cmd{static_cast<std::uint8_t>(Sx1262Opcode::SetCad)};
    const auto status = WriteCommand(cmd);
    if (status.is_ok())
        m_state = Sx1262RadioState::Cad;
    return status;
}

foundation::Status Esp32S3Sx1262Driver::SetRxGain(bool boosted) noexcept
{
    std::array<std::uint8_t, 4> cmd{};
    cmd[0] = static_cast<std::uint8_t>(Sx1262Opcode::WriteRegister);
    foundation::write_big_endian_u16(cmd.data() + 1U, kRxGainRegisterAddress);
    cmd[3] = boosted ? kRxGainBoosted : kRxGainPowerSaving;
    return WriteCommand(cmd);
}

foundation::Status Esp32S3Sx1262Driver::SetFallbackMode(std::uint8_t mode) noexcept
{
    if (mode != kFallbackStandbyRc && mode != kFallbackStandbyXosc && mode != kFallbackFs)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const std::array<std::uint8_t, 2> cmd{
        static_cast<std::uint8_t>(Sx1262Opcode::SetFallbackMode),
        mode,
    };
    return WriteCommand(cmd);
}

foundation::Status Esp32S3Sx1262Driver::SetTxPowerAdaptive(std::int8_t lastPeerSnrQdb,
                                                           std::int8_t maxAllowedDbm,
                                                           Sx1262RampTime rampTime) noexcept
{
    if (maxAllowedDbm < kMinTxPowerDbm || maxAllowedDbm > kMaxTxPowerDbm)
    {
        return foundation::StatusCode::OutOfRange;
    }
    std::int8_t targetDbm = maxAllowedDbm;
    if (lastPeerSnrQdb >= 40)
    {
        targetDbm = 10;
    }
    else if (lastPeerSnrQdb >= 24)
    {
        targetDbm = 14;
    }
    else if (lastPeerSnrQdb >= 8)
    {
        targetDbm = 17;
    }
    if (targetDbm < kAdaptiveMinPowerDbm)
    {
        targetDbm = kAdaptiveMinPowerDbm;
    }
    if (targetDbm > maxAllowedDbm)
    {
        targetDbm = maxAllowedDbm;
    }
    return SetTxParams(targetDbm, rampTime);
}

} // namespace gbx::hardware::realizations
