/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Sx1262ArbitratedBus.cpp
 *
 * SPI2 priority-arbiter wrapper for the SX1262 transceiver bus, guaranteeing
 * mutual exclusion with display and microSD clients on the shared SPI2 bus.
 */

#include "gbx/Hardware/Realizations/Esp32S3Sx1262Transceiver.hpp"

namespace gbx::hardware::realizations
{

namespace fnd = foundation;

Sx1262ArbitratedBus::Sx1262ArbitratedBus(ISx1262Bus& physicalBus,
                                         controllers::SpiArbiterQueue& arbiter,
                                         std::uint8_t clientSlot) noexcept
    : m_physicalBus(physicalBus)
    , m_arbiter(arbiter)
    , m_clientSlot(clientSlot)
{
}

fnd::Expected<std::uint8_t>
Sx1262ArbitratedBus::RegisterRadioClient(controllers::SpiArbiterQueue& arbiter, std::uint8_t csGpio,
                                         std::uint32_t clockHz) noexcept
{
    controllers::SpiClientDescriptor desc{};
    desc.name = "sx1262-lora";
    desc.chipSelectGpio = csGpio;
    desc.clockHz = clockHz;
    desc.basePriority = abstract::SpiBusClientPriority::RealtimeRadioIrq;
    desc.csActiveLow = true;
    return arbiter.RegisterClient(desc);
}

fnd::Status Sx1262ArbitratedBus::Transfer(std::span<const std::uint8_t> txData,
                                          std::span<std::uint8_t> rxData) noexcept
{
    if (m_arbiter.HasActiveClient() || m_arbiter.PendingCount() > 0U)
    {
        ++m_contentions;
        return fnd::StatusCode::Busy;
    }
    const auto ticket = m_arbiter.Enqueue(m_clientSlot, false);
    if (!ticket.has_value())
    {
        ++m_contentions;
        return ticket.error();
    }
    const auto granted = m_arbiter.GrantNext();
    if (!granted.has_value() || granted->ticketId != ticket->ticketId)
    {
        static_cast<void>(m_arbiter.CancelTicket(ticket->ticketId));
        ++m_contentions;
        return granted.has_value() ? fnd::StatusCode::Busy : granted.error();
    }

    const fnd::Status xferSt = m_physicalBus.Transfer(txData, rxData);
    const fnd::Status relSt = m_arbiter.ReleaseActive(granted->ticketId);
    if (xferSt.is_ok())
    {
        ++m_arbitratedTransfers;
    }
    return xferSt.is_ok() ? relSt : xferSt;
}

} // namespace gbx::hardware::realizations
