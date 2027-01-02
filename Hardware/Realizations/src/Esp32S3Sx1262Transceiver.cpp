/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Sx1262Transceiver.cpp
 *
 * SPI2-arbitrated SX1262 transceiver controller with DIO1 IRQ, CAD, and RX duty-cycle.
 */

#include "gbx/Hardware/Realizations/Esp32S3Sx1262Transceiver.hpp"

namespace gbx::hardware::realizations
{

namespace fnd = foundation;

Esp32S3Sx1262Transceiver::Esp32S3Sx1262Transceiver(ISx1262Bus& bus,
                                                   std::uint32_t busyTimeoutPolls) noexcept
    : m_bus(bus)
    , m_driver(bus, busyTimeoutPolls)
    , m_busyTimeoutPolls(busyTimeoutPolls ? busyTimeoutPolls
                                          : Esp32S3Sx1262Driver::kDefaultBusyTimeoutPolls)
{
}

fnd::Status Esp32S3Sx1262Transceiver::Initialize(const Sx1262RfProfile& profile) noexcept
{
    m_initialized = false;
    m_coldSleep = false;
    if (const auto st = m_driver.HardwareReset(); !st.is_ok())
    {
        return st;
    }
    if (const auto st = m_driver.SetRegulatorMode(profile.useDcDcRegulator); !st.is_ok())
    {
        return st;
    }
    if (const auto st = ConfigureBoardControls(profile); !st.is_ok())
    {
        return st;
    }
    if (const auto st = m_driver.SetFallbackMode(0x20U); !st.is_ok())
    {
        return st;
    }
    if (const auto st = ApplyRfProfile(profile); !st.is_ok())
    {
        return st;
    }
    m_initialized = true;
    return fnd::StatusCode::Ok;
}

fnd::Status Esp32S3Sx1262Transceiver::ApplyRfProfile(const Sx1262RfProfile& profile) noexcept
{
    if (const auto st = Standby(); !st.is_ok())
    {
        return st;
    }
    if (const auto st = m_driver.SetPacketType(Sx1262PacketType::LoRa); !st.is_ok())
    {
        return st;
    }
    if (const auto st = CalibrateImageForBand(profile.frequencyHz); !st.is_ok())
    {
        return st;
    }
    if (const auto st = m_driver.SetRfFrequency(profile.frequencyHz); !st.is_ok())
    {
        return st;
    }
    if (const auto st = WriteSyncWord(profile.syncWord); !st.is_ok())
    {
        return st;
    }
    const Sx1262ModulationConfig mod{profile.spreadingFactor, profile.bandwidth, profile.codingRate,
                                     profile.lowDataRateOptimize};
    if (const auto st = m_driver.SetModulationParams(mod); !st.is_ok())
    {
        return st;
    }
    const Sx1262PacketConfig pkt{profile.preambleLength, false,
                                 static_cast<std::uint8_t>(Esp32S3Sx1262Driver::kMaxPayloadBytes),
                                 profile.crcEnabled, profile.invertIq};
    if (const auto st = m_driver.SetPacketParams(pkt); !st.is_ok())
    {
        return st;
    }
    if (const auto st = m_driver.SetPaConfig(Sx1262PaConfig{}); !st.is_ok())
    {
        return st;
    }
    if (const auto st = m_driver.SetTxParams(profile.txPowerDbm, Sx1262RampTime::Ramp200us);
        !st.is_ok())
    {
        return st;
    }
    if (const auto st = m_driver.SetBufferBaseAddress(kDefaultTxBase, kDefaultRxBase); !st.is_ok())
    {
        return st;
    }
    if (const auto st = m_driver.SetRxGain(profile.boostedRxGain); !st.is_ok())
    {
        return st;
    }
    const std::uint16_t dio1Mask = static_cast<std::uint16_t>(
        Sx1262IrqBits::kTxDone | Sx1262IrqBits::kRxDone | Sx1262IrqBits::kCrcError |
        Sx1262IrqBits::kHeaderError | Sx1262IrqBits::kCadDone | Sx1262IrqBits::kCadDetected |
        Sx1262IrqBits::kTimeout);
    if (const auto st = m_driver.SetDioIrqParams(dio1Mask, dio1Mask, 0U, 0U); !st.is_ok())
    {
        return st;
    }
    if (m_initialized)
    {
        ++m_profileSwitches;
    }
    m_profile = profile;
    return fnd::StatusCode::Ok;
}

fnd::Status Esp32S3Sx1262Transceiver::Standby() noexcept
{
    if (m_coldSleep)
        return Initialize(m_profile);
    if (State() == Sx1262RadioState::Sleep || State() == Sx1262RadioState::DutyCycle)
    {
        // NSS falling wakes the radio. BUSY may stay high until that edge.
        constexpr std::array<std::uint8_t, 2> wake{0xC0, 0};
        std::array<std::uint8_t, 2> reply{};
        if (auto st = m_bus.Transfer(wake, reply); !st.is_ok())
            return st;
    }
    return m_driver.SetStandby(Sx1262StandbyMode::Rc);
}

fnd::Status Esp32S3Sx1262Transceiver::PrepareReceive() noexcept
{
    if (!m_initialized)
        return fnd::StatusCode::InvalidState;
    if (const auto st = Standby(); !st.is_ok())
        return st;
    const Sx1262PacketConfig pkt{m_profile.preambleLength, false, 255, m_profile.crcEnabled,
                                 m_profile.invertIq};
    if (const auto st = m_driver.SetPacketParams(pkt); !st.is_ok())
        return st;
    return m_driver.ClearIrqStatus(Sx1262IrqBits::kAll);
}

fnd::Status Esp32S3Sx1262Transceiver::StartRxContinuous(bool boosted) noexcept
{
    if (auto st = PrepareReceive(); !st.is_ok())
        return st;
    if (auto st = m_driver.SetRxGain(boosted); !st.is_ok())
        return st;
    return m_driver.SetRx(kRxContinuousTimeout);
}

fnd::Status Esp32S3Sx1262Transceiver::StartRxDutyCycle(std::uint32_t rxSteps,
                                                       std::uint32_t sleepSteps) noexcept
{
    if (auto st = PrepareReceive(); !st.is_ok())
        return st;
    if (auto st = m_driver.SetRxGain(false); !st.is_ok())
        return st;
    return m_driver.SetRxDutyCycle(rxSteps, sleepSteps);
}

fnd::Status Esp32S3Sx1262Transceiver::StartCad(std::uint8_t symbolNum, std::uint8_t detPeak,
                                               std::uint8_t detMin) noexcept
{
    if (!m_initialized)
    {
        return fnd::StatusCode::InvalidState;
    }
    if (const auto st = Standby(); !st.is_ok())
    {
        return st;
    }
    if (const auto st = m_driver.SetCadParams(symbolNum, detPeak, detMin, 0U, 0U); !st.is_ok())
    {
        return st;
    }
    if (const auto st = m_driver.ClearIrqStatus(Sx1262IrqBits::kAll); !st.is_ok())
    {
        return st;
    }
    return m_driver.SetCad();
}

fnd::Status Esp32S3Sx1262Transceiver::TransmitFrame(std::span<const std::uint8_t> payload,
                                                    std::uint32_t txTimeoutSteps) noexcept
{
    if (!m_initialized)
    {
        return fnd::StatusCode::InvalidState;
    }
    if (payload.empty() || payload.size() > Esp32S3Sx1262Driver::kMaxPayloadBytes)
    {
        return fnd::StatusCode::MessageTooLarge;
    }
    if (const auto st = Standby(); !st.is_ok())
    {
        return st;
    }
    const Sx1262PacketConfig pkt{m_profile.preambleLength, false,
                                 static_cast<std::uint8_t>(payload.size()), m_profile.crcEnabled,
                                 m_profile.invertIq};
    if (const auto st = m_driver.SetPacketParams(pkt); !st.is_ok())
    {
        return st;
    }
    if (const auto st = m_driver.WriteBuffer(kDefaultTxBase, payload); !st.is_ok())
    {
        return st;
    }
    if (const auto st = m_driver.ClearIrqStatus(Sx1262IrqBits::kAll); !st.is_ok())
    {
        return st;
    }
    const auto st = m_driver.SetTx(txTimeoutSteps);
    if (st.is_ok())
    {
        ++m_txCount;
    }
    return st;
}

fnd::Expected<Sx1262IrqEvent>
Esp32S3Sx1262Transceiver::PollDio1Irq(std::span<std::uint8_t> rxPayloadBuffer,
                                      bool forceReadIrq) noexcept
{
    if (!m_initialized)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidState});
    }
    Sx1262IrqEvent ev{};
    if (!forceReadIrq && !m_driver.ReadDio1())
    {
        return ev;
    }
    const auto irqRes = m_driver.GetIrqStatus();
    if (!irqRes.has_value())
    {
        return fnd::unexpected(irqRes.error());
    }
    ev.rawIrqFlags = *irqRes;
    if (ev.rawIrqFlags == 0U)
    {
        return ev;
    }
    ev.txDone = (ev.rawIrqFlags & Sx1262IrqBits::kTxDone) != 0U;
    ev.rxDone = (ev.rawIrqFlags & Sx1262IrqBits::kRxDone) != 0U;
    ev.cadDone = (ev.rawIrqFlags & Sx1262IrqBits::kCadDone) != 0U;
    ev.cadDetected = (ev.rawIrqFlags & Sx1262IrqBits::kCadDetected) != 0U;
    ev.crcError = (ev.rawIrqFlags & Sx1262IrqBits::kCrcError) != 0U;
    ev.headerError = (ev.rawIrqFlags & Sx1262IrqBits::kHeaderError) != 0U;
    ev.timeout = (ev.rawIrqFlags & Sx1262IrqBits::kTimeout) != 0U;
    if (ev.rxDone && !ev.crcError && !ev.headerError)
    {
        const auto bufSt = m_driver.GetRxBufferStatus();
        if (!bufSt.has_value())
        {
            return fnd::unexpected(bufSt.error());
        }
        if (bufSt->payloadLength > rxPayloadBuffer.size())
        {
            return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
        }
        const auto dst = rxPayloadBuffer.subspan(0U, bufSt->payloadLength);
        if (const auto rd = m_driver.ReadBuffer(bufSt->startPointer, dst); !rd.is_ok())
        {
            return fnd::unexpected(rd);
        }
        const auto pktSt = m_driver.GetPacketStatus();
        if (!pktSt.has_value())
        {
            return fnd::unexpected(pktSt.error());
        }
        ev.rxBytes = bufSt->payloadLength;
        ev.packetStatus = *pktSt;
    }
    // Leave DIO1 pending if any RX transaction failed, so the next poll can retry.
    if (const auto st = m_driver.ClearIrqStatus(ev.rawIrqFlags); !st.is_ok())
        return fnd::unexpected(st);
    m_rxCount += ev.rxBytes != 0;
    m_cadBusyCount += ev.cadDetected;
    return ev;
}

fnd::Status Esp32S3Sx1262Transceiver::EnterSleep(bool warmStart) noexcept
{
    if (!m_initialized)
    {
        return fnd::StatusCode::InvalidState;
    }
    if (auto st = Standby(); !st.is_ok())
        return st;
    const auto st = m_driver.SetSleep(warmStart ? 0x04U : 0x00U);
    if (st.is_ok())
    {
        m_coldSleep = !warmStart;
        m_bus.DelayUs(500);
    }
    return st;
}

} // namespace gbx::hardware::realizations
