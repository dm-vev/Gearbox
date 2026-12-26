/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Controllers
 * Module: GbxHardwareControllers
 * File:   SpiArbiterQueue.cpp
 *
 * Implementation of the priority-inheriting SPI bus arbiter queue, starvation
 * promotion selector, and single-chip-select ownership tracking.
 */

#include "gbx/Hardware/Controllers/SpiArbiterQueue.hpp"

#include "gbx/Foundation/AsciiText.hpp"

namespace gbx::hardware::controllers
{

namespace
{

[[nodiscard]] constexpr std::uint8_t PriorityRank(abstract::SpiBusClientPriority priority) noexcept
{
    return static_cast<std::uint8_t>(priority);
}

[[nodiscard]] constexpr abstract::SpiBusClientPriority
HigherPriority(abstract::SpiBusClientPriority lhs, abstract::SpiBusClientPriority rhs) noexcept
{
    return (PriorityRank(lhs) >= PriorityRank(rhs)) ? lhs : rhs;
}

[[nodiscard]] constexpr bool IsBetterCandidate(const SpiTransferTicket& cand,
                                               const SpiTransferTicket& best,
                                               std::uint32_t starvationLimit) noexcept
{
    const bool candStarved = cand.skippedCount >= starvationLimit;
    const bool bestStarved = best.skippedCount >= starvationLimit;
    if (candStarved != bestStarved)
    {
        return candStarved;
    }
    if (candStarved)
    {
        return (cand.skippedCount > best.skippedCount) ||
               (cand.skippedCount == best.skippedCount &&
                cand.enqueueSequence < best.enqueueSequence);
    }
    return (PriorityRank(cand.effectivePriority) > PriorityRank(best.effectivePriority)) ||
           (cand.effectivePriority == best.effectivePriority &&
            cand.enqueueSequence < best.enqueueSequence);
}

} // namespace

SpiArbiterQueue::SpiArbiterQueue(std::uint32_t starvationLimit) noexcept
    : m_starvationLimit((starvationLimit == 0U) ? kDefaultStarvationLimit : starvationLimit)
{
    if (m_starvationLimit > kMaxStarvationLimit)
    {
        m_starvationLimit = kMaxStarvationLimit;
    }
}

foundation::Expected<std::uint8_t>
SpiArbiterQueue::RegisterClient(const SpiClientDescriptor& descriptor) noexcept
{
    if (descriptor.name.empty() || descriptor.clockHz == 0U ||
        descriptor.chipSelectGpio == kInvalidSlot)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    if (m_clientCount >= kMaxClients)
    {
        return foundation::Status{foundation::StatusCode::QueueFull};
    }
    for (std::size_t i = 0U; i < m_clientCount; ++i)
    {
        if (m_clients[i].descriptor.chipSelectGpio == descriptor.chipSelectGpio ||
            foundation::AsciiText::EqualsIgnoreCase(m_clients[i].descriptor.name, descriptor.name))
        {
            return foundation::Status{foundation::StatusCode::AlreadyExists};
        }
    }
    const auto slot = static_cast<std::uint8_t>(m_clientCount);
    m_clients[m_clientCount++] = ClientEntry{descriptor, true};
    return slot;
}

foundation::Status SpiArbiterQueue::SetStarvationLimit(std::uint32_t limit) noexcept
{
    if (limit == 0U || limit > kMaxStarvationLimit)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_starvationLimit = limit;
    return foundation::Status::ok();
}

foundation::Expected<SpiTransferTicket> SpiArbiterQueue::Enqueue(std::uint8_t clientSlot,
                                                                 bool keepCsActive) noexcept
{
    if (clientSlot >= m_clientCount || !m_clients[clientSlot].registered)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    if (m_pendingCount >= kMaxPendingRequests)
    {
        return foundation::Status{foundation::StatusCode::QueueFull};
    }
    for (PendingEntry& entry : m_pending)
    {
        if (entry.occupied)
        {
            continue;
        }
        const SpiClientDescriptor& desc = m_clients[clientSlot].descriptor;
        const std::uint32_t ticketId = m_nextTicketId++;
        if (m_nextTicketId == 0U)
        {
            m_nextTicketId = 1U;
        }
        const SpiTransferTicket ticket{ticketId,     clientSlot,        desc.chipSelectGpio,
                                       desc.clockHz, desc.basePriority, m_nextSequence++,
                                       0U,           keepCsActive};
        entry = PendingEntry{ticket, true};
        ++m_pendingCount;
        ApplyPriorityInheritanceIfNeeded(ticket.effectivePriority);
        return ticket;
    }
    return foundation::Status{foundation::StatusCode::QueueFull};
}

foundation::Expected<SpiTransferTicket> SpiArbiterQueue::GrantNext() noexcept
{
    if (m_busLocked)
    {
        return foundation::Status{foundation::StatusCode::DeviceBusy};
    }
    if (m_pendingCount == 0U)
    {
        return foundation::Status{foundation::StatusCode::QueueEmpty};
    }
    if (m_assertedCsGpio != kInvalidSlot)
    {
        ++m_csViolationCount;
        return foundation::Status{foundation::StatusCode::InvalidState};
    }

    bool starvationPromoted = false;
    const std::size_t chosenIndex = SelectNextPendingIndex(starvationPromoted);
    if (chosenIndex >= kMaxPendingRequests)
    {
        return foundation::Status{foundation::StatusCode::QueueEmpty};
    }

    const SpiTransferTicket chosen = m_pending[chosenIndex].ticket;
    m_pending[chosenIndex].occupied = false;
    --m_pendingCount;

    for (PendingEntry& entry : m_pending)
    {
        if (entry.occupied && entry.ticket.enqueueSequence < chosen.enqueueSequence)
        {
            ++entry.ticket.skippedCount;
        }
    }
    if (starvationPromoted)
    {
        ++m_starvationPromotions;
    }

    m_activeTicket = chosen;
    m_busLocked = true;
    m_assertedCsGpio = chosen.chipSelectGpio;
    m_ownerPriorityBoosted = false;
    RecomputeOwnerEffectivePriority();
    return m_activeTicket;
}

foundation::Status SpiArbiterQueue::ReleaseActive(std::uint32_t ticketId) noexcept
{
    if (!m_busLocked)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (ticketId != m_activeTicket.ticketId)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    ForceDeassertAll();
    ++m_completedCount;
    return foundation::Status::ok();
}

foundation::Status SpiArbiterQueue::CancelTicket(std::uint32_t ticketId) noexcept
{
    if (ticketId == 0U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    for (PendingEntry& entry : m_pending)
    {
        if (entry.occupied && entry.ticket.ticketId == ticketId)
        {
            entry.occupied = false;
            --m_pendingCount;
            if (m_busLocked)
            {
                RecomputeOwnerEffectivePriority();
            }
            return foundation::Status::ok();
        }
    }
    return foundation::StatusCode::NotFound;
}

void SpiArbiterQueue::ForceDeassertAll() noexcept
{
    m_assertedCsGpio = kInvalidSlot;
    m_busLocked = false;
    m_activeTicket = {};
    m_ownerPriorityBoosted = false;
}

bool SpiArbiterQueue::ShouldActiveYield() const noexcept
{
    if (!m_busLocked || m_pendingCount == 0U)
    {
        return false;
    }
    const auto ownerBase = m_clients[m_activeTicket.clientSlot].descriptor.basePriority;
    for (const PendingEntry& entry : m_pending)
    {
        if (entry.occupied &&
            (entry.ticket.skippedCount >= m_starvationLimit ||
             PriorityRank(entry.ticket.effectivePriority) > PriorityRank(ownerBase)))
        {
            return true;
        }
    }
    return false;
}

foundation::Expected<abstract::SpiBusClientPriority>
SpiArbiterQueue::ActiveEffectivePriority(std::uint8_t clientSlot) const noexcept
{
    if (!m_busLocked || clientSlot != m_activeTicket.clientSlot)
    {
        return foundation::Status{foundation::StatusCode::InvalidState};
    }
    return m_activeTicket.effectivePriority;
}

SpiArbiterSnapshot SpiArbiterQueue::Snapshot() const noexcept
{
    return SpiArbiterSnapshot{m_busLocked ? m_activeTicket.clientSlot : kInvalidSlot,
                              m_assertedCsGpio,
                              m_busLocked,
                              m_ownerPriorityBoosted,
                              m_activeTicket.effectivePriority,
                              m_pendingCount,
                              m_completedCount,
                              m_starvationPromotions,
                              m_priorityBoosts,
                              m_csViolationCount};
}

std::size_t SpiArbiterQueue::SelectNextPendingIndex(bool& outStarvationPromoted) const noexcept
{
    std::size_t bestIndex = kMaxPendingRequests;
    for (std::size_t i = 0U; i < kMaxPendingRequests; ++i)
    {
        if (!m_pending[i].occupied)
        {
            continue;
        }
        if (bestIndex >= kMaxPendingRequests ||
            IsBetterCandidate(m_pending[i].ticket, m_pending[bestIndex].ticket, m_starvationLimit))
        {
            bestIndex = i;
        }
    }
    outStarvationPromoted = (bestIndex < kMaxPendingRequests) &&
                            (m_pending[bestIndex].ticket.skippedCount >= m_starvationLimit);
    return bestIndex;
}

abstract::SpiBusClientPriority SpiArbiterQueue::HighestPendingPriority() const noexcept
{
    auto highest = abstract::SpiBusClientPriority::BackgroundStorage;
    for (const PendingEntry& entry : m_pending)
    {
        if (entry.occupied)
        {
            highest = HigherPriority(highest, entry.ticket.effectivePriority);
        }
    }
    return highest;
}

void SpiArbiterQueue::ApplyPriorityInheritanceIfNeeded(
    abstract::SpiBusClientPriority waiterPriority) noexcept
{
    if (m_busLocked &&
        PriorityRank(waiterPriority) > PriorityRank(m_activeTicket.effectivePriority))
    {
        m_activeTicket.effectivePriority = waiterPriority;
        m_ownerPriorityBoosted = true;
        ++m_priorityBoosts;
    }
}

void SpiArbiterQueue::RecomputeOwnerEffectivePriority() noexcept
{
    if (!m_busLocked)
    {
        return;
    }
    const auto base = m_clients[m_activeTicket.clientSlot].descriptor.basePriority;
    const auto effective = HigherPriority(base, HighestPendingPriority());
    const bool boosted = PriorityRank(effective) > PriorityRank(base);
    if (boosted && !m_ownerPriorityBoosted)
    {
        ++m_priorityBoosts;
    }
    m_activeTicket.effectivePriority = effective;
    m_ownerPriorityBoosted = boosted;
}

} // namespace gbx::hardware::controllers
