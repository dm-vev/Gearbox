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

// Describes a peripheral sharing the physical SPI bus (display, microSD, radio).
struct SpiClientDescriptor
{
    std::string_view name{};
    std::uint8_t chipSelectGpio{0xFFU};
    std::uint32_t clockHz{10'000'000U};
    abstract::SpiBusClientPriority basePriority{abstract::SpiBusClientPriority::NormalDisplay};
    bool csActiveLow{true};
};

// Issued ticket identifying an enqueued or currently granted SPI bus turn.
struct SpiTransferTicket
{
    std::uint32_t ticketId{0U};
    std::uint8_t clientSlot{0xFFU};
    std::uint8_t chipSelectGpio{0xFFU};
    std::uint32_t clockHz{0U};
    abstract::SpiBusClientPriority effectivePriority{
        abstract::SpiBusClientPriority::BackgroundStorage};
    std::uint64_t enqueueSequence{0U};
    std::uint32_t skippedCount{0U};
    bool keepCsActive{false};
};

// Diagnostic view of the arbiter queue state and active chip-select ownership.
struct SpiArbiterSnapshot
{
    std::uint8_t activeClientSlot{0xFFU};
    std::uint8_t assertedCsGpio{0xFFU};
    bool busLocked{false};
    bool ownerPriorityBoosted{false};
    abstract::SpiBusClientPriority ownerEffectivePriority{
        abstract::SpiBusClientPriority::BackgroundStorage};
    std::size_t pendingCount{0U};
    std::uint64_t completedCount{0U};
    std::uint32_t starvationPromotions{0U};
    std::uint32_t priorityBoosts{0U};
    std::uint32_t csViolationCount{0U};
};

// Deterministic priority-inheriting SPI bus arbiter queue with fair starvation guard
// and strict single-chip-select tracking for display, storage, and radio clients.
class SpiArbiterQueue
{
public:
    static constexpr std::size_t kMaxClients = 8U;
    static constexpr std::size_t kMaxPendingRequests = 16U;
    static constexpr std::uint8_t kInvalidSlot = 0xFFU;
    static constexpr std::uint32_t kDefaultStarvationLimit = 4U;
    static constexpr std::uint32_t kMaxStarvationLimit = 64U;

    explicit SpiArbiterQueue(std::uint32_t starvationLimit = kDefaultStarvationLimit) noexcept;

    [[nodiscard]] foundation::Expected<std::uint8_t>
    RegisterClient(const SpiClientDescriptor& descriptor) noexcept;

    [[nodiscard]] foundation::Status SetStarvationLimit(std::uint32_t limit) noexcept;
    [[nodiscard]] std::uint32_t StarvationLimit() const noexcept { return m_starvationLimit; }

    [[nodiscard]] foundation::Expected<SpiTransferTicket>
    Enqueue(std::uint8_t clientSlot, bool keepCsActive = false) noexcept;

    [[nodiscard]] foundation::Expected<SpiTransferTicket> GrantNext() noexcept;
    [[nodiscard]] foundation::Status ReleaseActive(std::uint32_t ticketId) noexcept;
    [[nodiscard]] foundation::Status CancelTicket(std::uint32_t ticketId) noexcept;
    void ForceDeassertAll() noexcept;

    [[nodiscard]] bool ShouldActiveYield() const noexcept;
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
