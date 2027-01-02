/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Controllers
 * Module: GbxHardwareControllers
 * File:   SpiArbiterQueue.hpp
 *
 * Deterministic priority-inheriting SPI bus arbiter queue with bounded
 * starvation promotion and strict single-chip-select ownership tracking across
 * shared peripherals (display, microSD, radio).
 *
 * Invariants:
 *   - Fixed arrays (`kMaxClients` = 8, `kMaxPendingRequests` = 16); zero heap.
 *   - At most one client may hold the bus lock and assert a chip-select GPIO.
 *   - Starvation limit prevents low-priority storage I/O from being indefinitely
 *     preempted by bursty high-priority display or radio traffic.
 *
 * Concurrency:
 *   - Pure state machine; callers must hold the platform bus spinlock/mutex.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/Buses.hpp"

namespace gbx::hardware::controllers
{

/// @brief Describes a peripheral sharing the physical SPI bus (display, microSD, radio).
struct SpiClientDescriptor
{
    std::string_view name{};            ///< Unique diagnostic client name.
    std::uint8_t chipSelectGpio{0xFFU}; ///< Dedicated CS GPIO pin (must be unique).
    std::uint32_t clockHz{10'000'000U}; ///< Requested bus clock frequency in Hz.
    abstract::SpiBusClientPriority basePriority{
        abstract::SpiBusClientPriority::NormalDisplay}; ///< Static scheduling priority.
    bool csActiveLow{true};                             ///< True when chip select asserts low.
};

/// @brief Issued ticket identifying an enqueued or currently granted SPI bus turn.
struct SpiTransferTicket
{
    std::uint32_t ticketId{0U};         ///< Non-zero unique ticket identifier.
    std::uint8_t clientSlot{0xFFU};     ///< Registered client slot index.
    std::uint8_t chipSelectGpio{0xFFU}; ///< Client CS GPIO latched on grant.
    std::uint32_t clockHz{0U};          ///< Client SPI clock frequency in Hz.
    abstract::SpiBusClientPriority effectivePriority{
        abstract::SpiBusClientPriority::BackgroundStorage}; ///< Priority incl. inheritance.
    std::uint64_t enqueueSequence{0U}; ///< Monotonic FIFO tie-breaker sequence.
    std::uint32_t skippedCount{0U};    ///< Times bypassed by newer grants.
    bool keepCsActive{false};          ///< Hint to preserve CS between sub-xfers.
};

/// @brief Diagnostic view of the arbiter queue state and active chip-select ownership.
struct SpiArbiterSnapshot
{
    std::uint8_t activeClientSlot{0xFFU}; ///< Slot owning the bus, or `kInvalidSlot`.
    std::uint8_t assertedCsGpio{0xFFU};   ///< Currently asserted CS pin, or invalid.
    bool busLocked{false};                ///< True when a client holds the bus.
    bool ownerPriorityBoosted{false};     ///< True when priority inheritance is active.
    abstract::SpiBusClientPriority ownerEffectivePriority{
        abstract::SpiBusClientPriority::BackgroundStorage}; ///< Active owner priority.
    std::size_t pendingCount{0U};                           ///< Waiting ticket count in queue.
    std::uint64_t completedCount{0U};                       ///< Total released transfers.
    std::uint32_t starvationPromotions{0U};                 ///< Grants promoted due to starvation.
    std::uint32_t priorityBoosts{0U};                       ///< Inheritance boost transitions.
    std::uint32_t csViolationCount{0U};                     ///< Detected CS-still-asserted faults.
};

/// @brief Priority-inheriting SPI bus arbiter queue with fair starvation protection.
class SpiArbiterQueue
{
public:
    static constexpr std::size_t kMaxClients = 8U;
    static constexpr std::size_t kMaxPendingRequests = 16U;
    static constexpr std::uint8_t kInvalidSlot = 0xFFU;
    static constexpr std::uint32_t kDefaultStarvationLimit = 4U;
    static constexpr std::uint32_t kMaxStarvationLimit = 64U;

    /// @brief Constructs an arbiter queue with the given starvation skip threshold.
    explicit SpiArbiterQueue(std::uint32_t starvationLimit = kDefaultStarvationLimit) noexcept;

    /// @brief Registers a peripheral client with unique name and chip-select GPIO.
    [[nodiscard]] foundation::Expected<std::uint8_t>
    RegisterClient(const SpiClientDescriptor& descriptor) noexcept;

    /// @brief Updates the max skip count before a waiting ticket is promoted.
    [[nodiscard]] foundation::Status SetStarvationLimit(std::uint32_t limit) noexcept;
    [[nodiscard]] std::uint32_t StarvationLimit() const noexcept { return m_starvationLimit; }

    /// @brief Enqueues a bus request for `clientSlot` and boosts active owner if needed.
    [[nodiscard]] foundation::Expected<SpiTransferTicket>
    Enqueue(std::uint8_t clientSlot, bool keepCsActive = false) noexcept;

    /// @brief Selects and grants the bus to the highest-priority or starved waiter.
    [[nodiscard]] foundation::Expected<SpiTransferTicket> GrantNext() noexcept;

    /// @brief Releases the active bus lock matching `ticketId` and deasserts CS.
    [[nodiscard]] foundation::Status ReleaseActive(std::uint32_t ticketId) noexcept;

    /// @brief Removes a pending (not yet granted) ticket and recomputes inheritance.
    [[nodiscard]] foundation::Status CancelTicket(std::uint32_t ticketId) noexcept;

    /// @brief Emergency recovery clearing active lock and chip-select tracking.
    void ForceDeassertAll() noexcept;

    /// @brief Returns true if a higher-priority or starved client is waiting.
    [[nodiscard]] bool ShouldActiveYield() const noexcept;

    /// @brief Returns the active owner's effective priority (with inheritance).
    [[nodiscard]] foundation::Expected<abstract::SpiBusClientPriority>
    ActiveEffectivePriority(std::uint8_t clientSlot) const noexcept;

    [[nodiscard]] bool HasActiveClient() const noexcept { return m_busLocked; }
    [[nodiscard]] std::uint8_t AssertedChipSelectGpio() const noexcept { return m_assertedCsGpio; }
    [[nodiscard]] bool IsChipSelectAsserted(std::uint8_t gpioPin) const noexcept
    {
        return m_assertedCsGpio != kInvalidSlot && m_assertedCsGpio == gpioPin;
    }
    [[nodiscard]] std::size_t PendingCount() const noexcept { return m_pendingCount; }
    [[nodiscard]] std::size_t RegisteredClientCount() const noexcept { return m_clientCount; }
    [[nodiscard]] SpiArbiterSnapshot Snapshot() const noexcept;
    [[nodiscard]] bool IsNext(std::uint32_t ticketId) const noexcept
    {
        bool promoted = false;
        const auto index = SelectNextPendingIndex(promoted);
        return index < m_pending.size() && m_pending[index].ticket.ticketId == ticketId;
    }

    void Reset() noexcept { *this = SpiArbiterQueue{m_starvationLimit}; }

private:
    struct ClientEntry
    {
        SpiClientDescriptor descriptor{};
        bool registered{false};
    };

    struct PendingEntry
    {
        SpiTransferTicket ticket{};
        bool occupied{false};
    };

    [[nodiscard]] std::size_t SelectNextPendingIndex(bool& outStarvationPromoted) const noexcept;
    [[nodiscard]] abstract::SpiBusClientPriority HighestPendingPriority() const noexcept;
    void ApplyPriorityInheritanceIfNeeded(abstract::SpiBusClientPriority waiterPriority) noexcept;
    void RecomputeOwnerEffectivePriority() noexcept;

    std::uint32_t m_starvationLimit{kDefaultStarvationLimit};
    std::array<ClientEntry, kMaxClients> m_clients{};
    std::size_t m_clientCount{0U};

    std::array<PendingEntry, kMaxPendingRequests> m_pending{};
    std::size_t m_pendingCount{0U};

    std::uint64_t m_nextSequence{1U};
    std::uint32_t m_nextTicketId{1U};

    bool m_busLocked{false};
    SpiTransferTicket m_activeTicket{};
    std::uint8_t m_assertedCsGpio{kInvalidSlot};
    bool m_ownerPriorityBoosted{false};

    std::uint64_t m_completedCount{0U};
    std::uint32_t m_starvationPromotions{0U};
    std::uint32_t m_priorityBoosts{0U};
    std::uint32_t m_csViolationCount{0U};
};

} // namespace gbx::hardware::controllers
