/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Spi2BusArbiter.cpp
 *
 * Priority-arbitrated, starvation-guarded GP-SPI2 bus controller.
 */

#include "gbx/Hardware/Realizations/Esp32S3Spi2BusArbiter.hpp"

namespace gbx::hardware::realizations
{
namespace
{

using foundation::Expected;
using foundation::ScopedInterruptLock;
using foundation::Status;
using foundation::StatusCode;

} // namespace

Esp32S3Spi2BusArbiter::Esp32S3Spi2BusArbiter(ISpi2HardwarePort& hardwarePort,
                                             std::uint32_t starvationLimit) noexcept
    : m_port(hardwarePort)
    , m_queue(starvationLimit)
{
}

Status Esp32S3Spi2BusArbiter::InitializeBus(std::uint8_t sckGpio, std::uint8_t mosiGpio,
                                            std::uint8_t misoGpio) noexcept
{
    ScopedInterruptLock guard(m_lock);
    const Status st = m_port.InitializePins(sckGpio, mosiGpio, misoGpio);
    m_busInitialized = st.is_ok();
    return st.is_ok() ? DeassertAllChipSelectsLocked() : st;
}

Expected<std::uint8_t>
Esp32S3Spi2BusArbiter::RegisterClient(const Spi2ClientConfig& config) noexcept
{
    if (config.spiMode > 3U)
    {
        return foundation::unexpected(Status{StatusCode::InvalidArgument});
    }
    ScopedInterruptLock guard(m_lock);
    const controllers::SpiClientDescriptor desc{config.name, config.chipSelectGpio, config.clockHz,
                                                config.priority, config.csActiveLow};
    const auto slotRes = m_queue.RegisterClient(desc);
    if (!slotRes.has_value())
    {
        return foundation::unexpected(slotRes.error());
    }
    const Status csCfg = m_port.ConfigureChipSelectPin(config.chipSelectGpio, config.csActiveLow);
    if (!csCfg.is_ok())
    {
        return foundation::unexpected(csCfg);
    }
    const std::uint8_t slot = slotRes.value();
    m_clients[slot] = ClientRecord{config, true};
    m_clientCount = (static_cast<std::size_t>(slot) + 1U > m_clientCount)
                        ? (static_cast<std::size_t>(slot) + 1U)
                        : m_clientCount;
    return slot;
}

Expected<Spi2DefaultDeviceSlots> Esp32S3Spi2BusArbiter::RegisterDefaultDevices() noexcept
{
    const auto disp = RegisterClient(Spi2ClientConfig{
        "display", Esp32S3Spi2Pins::kDisplayCsGpio, Esp32S3Spi2Pins::kDisplayDefaultHz, 0U,
        abstract::SpiBusClientPriority::NormalDisplay, true, true, false});
    const auto sd =
        disp.has_value()
            ? RegisterClient(Spi2ClientConfig{
                  "microsd", Esp32S3Spi2Pins::kMicroSdCsGpio, Esp32S3Spi2Pins::kSdTransferHz, 0U,
                  abstract::SpiBusClientPriority::BackgroundStorage, true, false, true})
            : Expected<std::uint8_t>{foundation::unexpected(disp.error())};
    const auto radio =
        sd.has_value()
            ? RegisterClient(Spi2ClientConfig{
                  "lora", Esp32S3Spi2Pins::kRadioCsGpio, Esp32S3Spi2Pins::kRadioDefaultHz, 0U,
                  abstract::SpiBusClientPriority::RealtimeRadioIrq, true, false, false})
            : Expected<std::uint8_t>{foundation::unexpected(sd.error())};
    if (!radio.has_value())
    {
        return foundation::unexpected(radio.error());
    }
    return Spi2DefaultDeviceSlots{disp.value(), sd.value(), radio.value()};
}

Status Esp32S3Spi2BusArbiter::SetClientClockHz(std::uint8_t clientSlot,
                                               std::uint32_t clockHz) noexcept
{
    ScopedInterruptLock guard(m_lock);
    if (clockHz == 0U || clientSlot >= m_clientCount || !m_clients[clientSlot].registered)
    {
        return StatusCode::InvalidArgument;
    }
    m_clients[clientSlot].config.clockHz = clockHz;
    return (m_activeSlot == clientSlot && m_activeTicketId != 0U)
               ? ApplyClientHardwareConfigLocked(clientSlot)
               : Status::ok();
}

Status Esp32S3Spi2BusArbiter::SetClientMode(std::uint8_t clientSlot, std::uint8_t spiMode) noexcept
{
    ScopedInterruptLock guard(m_lock);
    if (spiMode > 3U || clientSlot >= m_clientCount || !m_clients[clientSlot].registered)
    {
        return StatusCode::InvalidArgument;
    }
    m_clients[clientSlot].config.spiMode = spiMode;
    return (m_activeSlot == clientSlot && m_activeTicketId != 0U)
               ? ApplyClientHardwareConfigLocked(clientSlot)
               : Status::ok();
}

Expected<std::uint32_t> Esp32S3Spi2BusArbiter::EnqueueRequest(std::uint8_t clientSlot) noexcept
{
    ScopedInterruptLock guard(m_lock);
    if (!m_busInitialized || clientSlot >= m_clientCount || !m_clients[clientSlot].registered)
    {
        return foundation::unexpected(
            Status{!m_busInitialized ? StatusCode::InvalidState : StatusCode::InvalidArgument});
    }
    const auto enq = m_queue.Enqueue(clientSlot, false);
    return enq.has_value() ? Expected<std::uint32_t>{enq.value().ticketId}
                           : Expected<std::uint32_t>{foundation::unexpected(enq.error())};
}

Expected<Spi2BusLease> Esp32S3Spi2BusArbiter::GrantNextLease() noexcept
{
    ScopedInterruptLock guard(m_lock);
    if (!m_busInitialized)
    {
        return foundation::unexpected(Status{StatusCode::InvalidState});
    }
    const auto grant = m_queue.GrantNext();
    return grant.has_value() ? ActivateTicketLocked(grant.value())
                             : Expected<Spi2BusLease>{foundation::unexpected(grant.error())};
}

Status Esp32S3Spi2BusArbiter::CancelRequest(std::uint32_t ticketId) noexcept
{
    ScopedInterruptLock guard(m_lock);
    return m_queue.CancelTicket(ticketId);
}

Expected<Spi2BusLease> Esp32S3Spi2BusArbiter::AcquireBus(std::uint8_t clientSlot,
                                                         std::uint32_t timeoutUs) noexcept
{
    const auto ticketRes = EnqueueRequest(clientSlot);
    if (!ticketRes.has_value())
    {
        return foundation::unexpected(ticketRes.error());
    }
    const std::uint32_t myTicketId = ticketRes.value();
    const std::uint64_t startUs = m_port.CurrentTimeUs();
    for (;;)
    {
        {
            ScopedInterruptLock guard(m_lock);
            if (!m_queue.HasActiveClient())
            {
                if (const auto grant = m_queue.GrantNext(); grant.has_value())
                {
                    if (grant.value().ticketId == myTicketId)
                    {
                        return ActivateTicketLocked(grant.value());
                    }
                    (void)m_queue.ReleaseActive(grant.value().ticketId);
                    (void)m_queue.Enqueue(grant.value().clientSlot, false);
                }
            }
            const std::uint64_t nowUs = m_port.CurrentTimeUs();
            if (timeoutUs == 0U || (nowUs >= startUs && (nowUs - startUs) >= timeoutUs))
            {
                (void)m_queue.CancelTicket(myTicketId);
                return foundation::unexpected(Status{StatusCode::TimedOut});
            }
        }
        m_port.PauseSpin();
    }
}

Status Esp32S3Spi2BusArbiter::ReleaseBus(std::uint32_t ticketId) noexcept
{
    ScopedInterruptLock guard(m_lock);
    if (!IsActiveTicketLocked(ticketId))
    {
        return StatusCode::InvalidArgument;
    }
    const ClientRecord& rec = m_clients[m_activeSlot];
    const Status csSt =
        m_port.SetChipSelectAsserted(rec.config.chipSelectGpio, false, rec.config.csActiveLow);
    Status triSt = Status::ok();
    if (csSt.is_ok() && rec.config.emitReleaseDummyByte)
    {
        // Clock 8 unselected SCK pulses (0xFF) so microSD tristates MISO before next SPI2 client.
        const std::array<std::uint8_t, 1U> dummy{0xFFU};
        triSt = m_port.TransferBytes(dummy, {}, 0xFFU, kDefaultTransferTimeoutUs);
    }
    const Status relSt = m_queue.ReleaseActive(ticketId);
    m_activeTicketId = 0U;
    m_activeSlot = controllers::SpiArbiterQueue::kInvalidSlot;
    return !csSt.is_ok() ? csSt : (triSt.is_ok() ? relSt : triSt);
}

Status Esp32S3Spi2BusArbiter::Transfer(std::uint32_t ticketId,
                                       std::span<const std::uint8_t> txBytes,
                                       std::span<std::uint8_t> rxBytes, std::uint8_t txFillByte,
                                       std::uint32_t timeoutUs) noexcept
{
    ScopedInterruptLock guard(m_lock);
    return IsActiveTicketLocked(ticketId)
               ? m_port.TransferBytes(txBytes, rxBytes, txFillByte, timeoutUs)
               : Status{StatusCode::InvalidHandle};
}

Status Esp32S3Spi2BusArbiter::PulseUnselectedDummyBytes(std::uint32_t ticketId,
                                                        std::size_t byteCount,
                                                        std::uint32_t clockHz) noexcept
{
    if (byteCount == 0U || clockHz == 0U)
    {
        return StatusCode::InvalidArgument;
    }
    ScopedInterruptLock guard(m_lock);
    if (!IsActiveTicketLocked(ticketId))
    {
        return StatusCode::InvalidHandle;
    }
    Status st = DeassertAllChipSelectsLocked();
    st = st.is_ok() ? m_port.ConfigureClockMode(clockHz, 0U, false) : st;
    if (!st.is_ok())
    {
        return st;
    }
    m_activeClockHz = clockHz;
    m_activeSpiMode = 0U;
    std::array<std::uint8_t, 16U> dummy{};
    dummy.fill(0xFFU);
    for (std::size_t rem = byteCount; rem > 0U;)
    {
        const std::size_t chunk = (rem > dummy.size()) ? dummy.size() : rem;
        st = m_port.TransferBytes(std::span<const std::uint8_t>{dummy.data(), chunk}, {}, 0xFFU,
                                  kDefaultTransferTimeoutUs);
        if (!st.is_ok())
        {
            return st;
        }
        rem -= chunk;
    }
    st = ApplyClientHardwareConfigLocked(m_activeSlot);
    const ClientRecord& rec = m_clients[m_activeSlot];
    return st.is_ok() ? m_port.SetChipSelectAsserted(rec.config.chipSelectGpio, true,
                                                     rec.config.csActiveLow)
                      : st;
}

bool Esp32S3Spi2BusArbiter::ShouldYield() const noexcept
{
    ScopedInterruptLock guard(m_lock);
    return m_queue.ShouldActiveYield();
}

Status Esp32S3Spi2BusArbiter::DeassertAllChipSelects() noexcept
{
    ScopedInterruptLock guard(m_lock);
    return DeassertAllChipSelectsLocked();
}

controllers::SpiArbiterSnapshot Esp32S3Spi2BusArbiter::Snapshot() const noexcept
{
    ScopedInterruptLock guard(m_lock);
    return m_queue.Snapshot();
}

Expected<Spi2BusLease>
Esp32S3Spi2BusArbiter::ActivateTicketLocked(const controllers::SpiTransferTicket& ticket) noexcept
{
    const ClientRecord& rec = m_clients[ticket.clientSlot];
    Status st = DeassertAllChipSelectsLocked();
    st = st.is_ok() ? ApplyClientHardwareConfigLocked(ticket.clientSlot) : st;
    st = st.is_ok()
             ? m_port.SetChipSelectAsserted(rec.config.chipSelectGpio, true, rec.config.csActiveLow)
             : st;
    if (!st.is_ok())
    {
        (void)m_queue.ReleaseActive(ticket.ticketId);
        return foundation::unexpected(st);
    }
    m_activeTicketId = ticket.ticketId;
    m_activeSlot = ticket.clientSlot;
    return Spi2BusLease{ticket.ticketId, ticket.clientSlot, rec.config.chipSelectGpio,
                        m_activeClockHz, m_activeSpiMode};
}

Status Esp32S3Spi2BusArbiter::ApplyClientHardwareConfigLocked(std::uint8_t slot) noexcept
{
    const Spi2ClientConfig& cfg = m_clients[slot].config;
    const bool clockChanged = (m_activeClockHz != cfg.clockHz);
    const bool modeChanged = (m_activeSpiMode != cfg.spiMode) || (m_activeAllowDma != cfg.allowDma);
    if (!clockChanged && !modeChanged)
    {
        return Status::ok();
    }
    if (const Status st = m_port.ConfigureClockMode(cfg.clockHz, cfg.spiMode, cfg.allowDma);
        !st.is_ok())
    {
        return st;
    }
    m_clockSwitchCount += clockChanged ? 1ULL : 0ULL;
    m_modeSwitchCount += modeChanged ? 1ULL : 0ULL;
    m_activeClockHz = cfg.clockHz;
    m_activeSpiMode = cfg.spiMode;
    m_activeAllowDma = cfg.allowDma;
    return Status::ok();
}

Status Esp32S3Spi2BusArbiter::DeassertAllChipSelectsLocked() noexcept
{
    for (std::size_t i = 0U; i < m_clientCount; ++i)
    {
        if (m_clients[i].registered)
        {
            const auto& c = m_clients[i].config;
            if (const Status st =
                    m_port.SetChipSelectAsserted(c.chipSelectGpio, false, c.csActiveLow);
                !st.is_ok())
            {
                return st;
            }
        }
    }
    return Status::ok();
}

bool Esp32S3Spi2BusArbiter::IsActiveTicketLocked(std::uint32_t ticketId) const noexcept
{
    return ticketId != 0U && m_activeTicketId == ticketId && m_activeSlot < m_clientCount &&
           m_clients[m_activeSlot].registered;
}

} // namespace gbx::hardware::realizations
