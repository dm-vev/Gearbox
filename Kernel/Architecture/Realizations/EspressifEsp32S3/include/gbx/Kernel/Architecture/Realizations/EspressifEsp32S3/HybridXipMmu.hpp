/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Architecture / Realizations / EspressifEsp32S3)
 * Module: GbxKernelArchitecture
 * File:   HybridXipMmu.hpp
 *
 * Declares HybridXipMmu, a fixed-capacity 64 KB External Memory MMU slot
 * allocator supporting PSRAM XIP and Flash XIP backing with strict W^X
 * enforcement and pin-aware LRU eviction. Static storage; zero heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Abi/Architecture/EspressifEsp32S3/Esp32S3SoC.h"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"
#include "gbx/Kernel/Architecture/Realizations/EspressifEsp32S3/Esp32S3MmuPmsRegs.hpp"

namespace gbx::kernel::architecture::realizations::esp32s3
{

/// Selects the physical external memory backing for a 64 KB XIP MMU slot.
enum class XipBackingKind : std::uint8_t
{
    kPsramXip = 0, ///< Backed by external PSRAM.
    kFlashXip = 1, ///< Backed by external NOR Flash.
};

/// Result metadata returned by HybridXipMmu::MapPage.
struct XipMmuMappingResult
{
    std::uint16_t slotIndex{0U};         ///< Assigned slot index within the active pool.
    std::uint32_t encodedEntry{0U};      ///< Encoded hardware MMU entry word.
    bool cacheHit{false};                ///< True if an existing mapping was reused.
    bool evictedPrevious{false};         ///< True if a victim slot was evicted.
    std::uint16_t evictedPageNumber{0U}; ///< Backing page number of the evicted victim.
};

/// State snapshot for a single HybridXipMmu slot.
struct XipMmuSlotState
{
    GbxProcessId ownerId{0U};                              ///< Owning World1 process ID.
    std::uint64_t packageHash64{0ULL};                     ///< Package identity digest.
    std::uint16_t pageIndex{0U};                           ///< Logical page index in package.
    std::uint16_t backingPageNumber{0U};                   ///< Physical 64 KB backing page.
    XipBackingKind backingKind{XipBackingKind::kPsramXip}; ///< PSRAM or Flash backing kind.
    GbxMemoryProtection protection{GBX_MEM_PROT_NONE};     ///< Enforced W^X protection mask.
    std::uint16_t pinCount{0U};                            ///< Active pin reference count.
    std::uint64_t lastUsedTick{0ULL};                      ///< Monotonic tick for LRU eviction.
    bool valid{false};                                     ///< True when slot holds a mapping.
};

/// Aggregate occupancy and eviction counters for HybridXipMmu.
struct XipMmuStats
{
    std::size_t activeSlotCount{0U};  ///< Configured slot pool capacity.
    std::size_t usedSlotCount{0U};    ///< Currently valid slots.
    std::size_t pinnedSlotCount{0U};  ///< Valid slots with pinCount > 0.
    std::uint32_t hits{0U};           ///< MapPage cache hits.
    std::uint32_t misses{0U};         ///< MapPage cache misses.
    std::uint32_t evictions{0U};      ///< Total evicted mappings.
    std::uint32_t psramEvictions{0U}; ///< Evictions of PSRAM-backed slots.
    std::uint32_t flashEvictions{0U}; ///< Evictions of Flash-backed slots.
};

/// Deterministic 64 KB External Memory MMU slot allocator supporting hybrid PSRAM XIP
/// and Flash XIP backing with strict W^X rejection and pin-aware LRU eviction.
class HybridXipMmu
{
public:
    static constexpr std::size_t kPageSizeBytes = GBX_ESP32S3_MMU_PAGE_SIZE_BYTES;
    static constexpr std::size_t kMaxSlots = 64U;
    static constexpr std::uint16_t kInvalidSlot = 0xFFFFU;

    HybridXipMmu() noexcept = default;

    /// Initializes the allocator with up to kMaxSlots active slots.
    [[nodiscard]] foundation::Status Initialize(std::size_t activeSlotCount = kMaxSlots) noexcept;
    /// Optionally attaches a hardware MMU controller for write-through synchronization.
    void AttachHardwareController(
        Esp32S3MmuPmsController* controller,
        std::uint16_t baseMmuEntryIndex = Esp32S3MmuLayout::kWorld1IromFirstEntry) noexcept;

    /// Maps or updates a 64 KB XIP page, rejecting W^X violations and pinned conflicts.
    [[nodiscard]] foundation::Expected<XipMmuMappingResult>
    MapPage(GbxProcessId ownerId, std::uint64_t packageHash64, std::uint16_t pageIndex,
            std::uint16_t backingPageNumber, XipBackingKind backingKind,
            GbxMemoryProtection protection) noexcept;

    /// Increments the pin reference count for a valid slot to inhibit eviction.
    [[nodiscard]] foundation::Status PinSlot(std::uint16_t slotIndex) noexcept;
    /// Decrements the pin reference count for a valid pinned slot.
    [[nodiscard]] foundation::Status UnpinSlot(std::uint16_t slotIndex) noexcept;
    /// Unmaps an unpinned slot and invalidates its hardware entry if attached.
    [[nodiscard]] foundation::Status UnmapSlot(std::uint16_t slotIndex) noexcept;
    /// Evicts all unpinned slots owned by ownerId and returns the reclaimed count.
    [[nodiscard]] std::size_t EvictOwner(GbxProcessId ownerId) noexcept;

    /// Finds the slot index matching (ownerId, packageHash64, pageIndex), or kInvalidSlot.
    [[nodiscard]] std::uint16_t LookupSlot(GbxProcessId ownerId, std::uint64_t packageHash64,
                                           std::uint16_t pageIndex) const noexcept;
    /// Returns the encoded hardware MMU entry word for a valid slot.
    [[nodiscard]] foundation::Expected<std::uint32_t>
    EncodeEntry(std::uint16_t slotIndex) const noexcept;
    /// Returns a copy of the state metadata for slotIndex.
    [[nodiscard]] foundation::Expected<XipMmuSlotState>
    QuerySlot(std::uint16_t slotIndex) const noexcept;
    /// Returns a snapshot of occupancy, hit/miss, and eviction counters.
    [[nodiscard]] XipMmuStats Stats() const noexcept;

private:
    [[nodiscard]] static std::uint32_t BuildEntryWord(const XipMmuSlotState& slot) noexcept;
    [[nodiscard]] std::uint16_t FindFreeOrVictimSlot(bool& outEvicted) const noexcept;
    void ClearSlot(XipMmuSlotState& slot) noexcept;
    void SyncSlotToHardware(std::uint16_t slotIndex, std::uint32_t logicalWord,
                            bool valid) noexcept;

    std::array<XipMmuSlotState, kMaxSlots> m_slots{};
    Esp32S3MmuPmsController* m_hwController{nullptr};
    std::uint16_t m_baseMmuEntryIndex{Esp32S3MmuLayout::kWorld1IromFirstEntry};
    std::size_t m_activeSlotCount{0U};
    std::uint64_t m_tickCounter{0ULL};
    std::uint32_t m_hits{0U};
    std::uint32_t m_misses{0U};
    std::uint32_t m_evictions{0U};
    std::uint32_t m_psramEvictions{0U};
    std::uint32_t m_flashEvictions{0U};
    bool m_initialized{false};
};

} // namespace gbx::kernel::architecture::realizations::esp32s3
