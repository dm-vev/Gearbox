/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Architecture / Realizations / EspressifEsp32S3)
 * Module: GbxKernelArchitecture
 * File:   HybridXipMmu.cpp
 *
 * Implements HybridXipMmu slot allocation, W^X checks, pin-aware LRU eviction,
 * and optional write-through sync to Esp32S3MmuPmsController. Zero heap.
 */
#include "gbx/Kernel/Architecture/Realizations/EspressifEsp32S3/HybridXipMmu.hpp"

namespace gbx::kernel::architecture::realizations::esp32s3
{

foundation::Status HybridXipMmu::Initialize(std::size_t activeSlotCount) noexcept
{
    if (activeSlotCount == 0U || activeSlotCount > kMaxSlots)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    for (XipMmuSlotState& slot : m_slots)
    {
        ClearSlot(slot);
    }
    m_activeSlotCount = activeSlotCount;
    m_tickCounter = 0ULL;
    m_hits = 0U;
    m_misses = 0U;
    m_evictions = 0U;
    m_psramEvictions = 0U;
    m_flashEvictions = 0U;
    m_initialized = true;
    return foundation::Status::ok();
}

void HybridXipMmu::AttachHardwareController(Esp32S3MmuPmsController* controller,
                                            std::uint16_t baseMmuEntryIndex) noexcept
{
    if (Esp32S3MmuLayout::IsKernelReservedEntry(baseMmuEntryIndex))
    {
        return;
    }
    m_hwController = controller;
    m_baseMmuEntryIndex = baseMmuEntryIndex;
}

void HybridXipMmu::SyncSlotToHardware(std::uint16_t slotIndex, std::uint32_t logicalWord,
                                      bool valid) noexcept
{
    if (m_hwController == nullptr)
    {
        return;
    }
    const std::uint32_t hwIndex = static_cast<std::uint32_t>(m_baseMmuEntryIndex) + slotIndex;
    if (hwIndex >= GBX_ESP32S3_MMU_TABLE_ENTRY_COUNT)
    {
        return;
    }
    const auto idx = static_cast<std::uint16_t>(hwIndex);
    if (valid)
    {
        (void)m_hwController->ProgramEntry(idx, logicalWord);
        m_hwController->FlushCaches(true, true);
    }
    else
    {
        (void)m_hwController->InvalidateEntry(idx);
        m_hwController->FlushCaches(true, false);
    }
}

std::uint32_t HybridXipMmu::BuildEntryWord(const XipMmuSlotState& slot) noexcept
{
    std::uint32_t word =
        static_cast<std::uint32_t>(slot.backingPageNumber) & GBX_ESP32S3_MMU_PAGE_NUMBER_MASK;
    word |= GBX_ESP32S3_MMU_ENTRY_VALID_BIT;
    if (slot.backingKind == XipBackingKind::kPsramXip)
    {
        word |= GBX_ESP32S3_MMU_TARGET_PSRAM_BIT;
    }
    if ((slot.protection & GBX_MEM_PROT_EXECUTE) != 0U &&
        (slot.protection & GBX_MEM_PROT_READ) == 0U)
    {
        word |= GBX_ESP32S3_MMU_SENSITIVE_BIT;
    }
    return word;
}

void HybridXipMmu::ClearSlot(XipMmuSlotState& slot) noexcept
{
    slot = XipMmuSlotState{};
}

std::uint16_t HybridXipMmu::LookupSlot(GbxProcessId ownerId, std::uint64_t packageHash64,
                                       std::uint16_t pageIndex) const noexcept
{
    if (!m_initialized)
    {
        return kInvalidSlot;
    }
    for (std::size_t i = 0U; i < m_activeSlotCount; ++i)
    {
        const XipMmuSlotState& slot = m_slots[i];
        if (slot.valid && slot.ownerId == ownerId && slot.packageHash64 == packageHash64 &&
            slot.pageIndex == pageIndex)
        {
            return static_cast<std::uint16_t>(i);
        }
    }
    return kInvalidSlot;
}

std::uint16_t HybridXipMmu::FindFreeOrVictimSlot(bool& outEvicted) const noexcept
{
    outEvicted = false;
    for (std::size_t i = 0U; i < m_activeSlotCount; ++i)
    {
        if (!m_slots[i].valid)
        {
            return static_cast<std::uint16_t>(i);
        }
    }
    std::uint16_t victim = kInvalidSlot;
    std::uint64_t oldestTick = 0ULL;
    for (std::size_t i = 0U; i < m_activeSlotCount; ++i)
    {
        const XipMmuSlotState& slot = m_slots[i];
        if (slot.pinCount > 0U)
        {
            continue;
        }
        if (victim == kInvalidSlot || slot.lastUsedTick < oldestTick)
        {
            victim = static_cast<std::uint16_t>(i);
            oldestTick = slot.lastUsedTick;
        }
    }
    outEvicted = (victim != kInvalidSlot);
    return victim;
}

foundation::Expected<XipMmuMappingResult>
HybridXipMmu::MapPage(GbxProcessId ownerId, std::uint64_t packageHash64, std::uint16_t pageIndex,
                      std::uint16_t backingPageNumber, XipBackingKind backingKind,
                      GbxMemoryProtection protection) noexcept
{
    if (!m_initialized)
    {
        return foundation::Status{foundation::StatusCode::InvalidState};
    }
    if (ownerId == 0U || protection == GBX_MEM_PROT_NONE ||
        backingPageNumber > GBX_ESP32S3_MMU_PAGE_NUMBER_MASK)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    if (gbx_memory_protection_violates_wx(protection))
    {
        return foundation::Status{foundation::StatusCode::WriteXorExecuteViolation};
    }

    ++m_tickCounter;
    const std::uint16_t existing = LookupSlot(ownerId, packageHash64, pageIndex);
    if (existing != kInvalidSlot)
    {
        XipMmuSlotState& slot = m_slots[existing];
        if (slot.pinCount > 0U &&
            (slot.backingPageNumber != backingPageNumber || slot.backingKind != backingKind ||
             slot.protection != protection))
        {
            return foundation::Status{foundation::StatusCode::DeviceBusy};
        }
        slot.backingPageNumber = backingPageNumber;
        slot.backingKind = backingKind;
        slot.protection = protection;
        slot.lastUsedTick = m_tickCounter;
        ++m_hits;
        const std::uint32_t entryWord = BuildEntryWord(slot);
        SyncSlotToHardware(existing, entryWord, true);
        return XipMmuMappingResult{existing, entryWord, true, false, 0U};
    }

    ++m_misses;
    bool evicted = false;
    const std::uint16_t target = FindFreeOrVictimSlot(evicted);
    if (target == kInvalidSlot)
    {
        return foundation::Status{foundation::StatusCode::OutOfMemory};
    }

    XipMmuSlotState& slot = m_slots[target];
    std::uint16_t evictedPage = 0U;
    if (evicted)
    {
        evictedPage = slot.backingPageNumber;
        ++m_evictions;
        if (slot.backingKind == XipBackingKind::kPsramXip)
        {
            ++m_psramEvictions;
        }
        else
        {
            ++m_flashEvictions;
        }
    }

    slot.ownerId = ownerId;
    slot.packageHash64 = packageHash64;
    slot.pageIndex = pageIndex;
    slot.backingPageNumber = backingPageNumber;
    slot.backingKind = backingKind;
    slot.protection = protection;
    slot.pinCount = 0U;
    slot.lastUsedTick = m_tickCounter;
    slot.valid = true;
    const std::uint32_t entryWord = BuildEntryWord(slot);
    SyncSlotToHardware(target, entryWord, true);
    return XipMmuMappingResult{target, entryWord, false, evicted, evictedPage};
}

foundation::Status HybridXipMmu::PinSlot(std::uint16_t slotIndex) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (slotIndex >= m_activeSlotCount || !m_slots[slotIndex].valid)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (m_slots[slotIndex].pinCount == 0xFFFFU)
    {
        return foundation::StatusCode::OutOfRange;
    }
    ++m_slots[slotIndex].pinCount;
    return foundation::Status::ok();
}

foundation::Status HybridXipMmu::UnpinSlot(std::uint16_t slotIndex) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (slotIndex >= m_activeSlotCount || !m_slots[slotIndex].valid)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (m_slots[slotIndex].pinCount == 0U)
    {
        return foundation::StatusCode::InvalidState;
    }
    --m_slots[slotIndex].pinCount;
    return foundation::Status::ok();
}

foundation::Status HybridXipMmu::UnmapSlot(std::uint16_t slotIndex) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (slotIndex >= m_activeSlotCount || !m_slots[slotIndex].valid)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (m_slots[slotIndex].pinCount > 0U)
    {
        return foundation::StatusCode::MemoryObjectPinned;
    }
    ClearSlot(m_slots[slotIndex]);
    SyncSlotToHardware(slotIndex, 0U, false);
    return foundation::Status::ok();
}

std::size_t HybridXipMmu::EvictOwner(GbxProcessId ownerId) noexcept
{
    if (!m_initialized || ownerId == 0U)
    {
        return 0U;
    }
    std::size_t reclaimed = 0U;
    for (std::size_t i = 0U; i < m_activeSlotCount; ++i)
    {
        XipMmuSlotState& slot = m_slots[i];
        if (slot.valid && slot.ownerId == ownerId && slot.pinCount == 0U)
        {
            ClearSlot(slot);
            SyncSlotToHardware(static_cast<std::uint16_t>(i), 0U, false);
            ++reclaimed;
        }
    }
    return reclaimed;
}

foundation::Expected<std::uint32_t>
HybridXipMmu::EncodeEntry(std::uint16_t slotIndex) const noexcept
{
    if (!m_initialized)
    {
        return foundation::Status{foundation::StatusCode::InvalidState};
    }
    if (slotIndex >= m_activeSlotCount || !m_slots[slotIndex].valid)
    {
        return foundation::Status{foundation::StatusCode::NotFound};
    }
    return BuildEntryWord(m_slots[slotIndex]);
}

foundation::Expected<XipMmuSlotState>
HybridXipMmu::QuerySlot(std::uint16_t slotIndex) const noexcept
{
    if (!m_initialized)
    {
        return foundation::Status{foundation::StatusCode::InvalidState};
    }
    if (slotIndex >= m_activeSlotCount)
    {
        return foundation::Status{foundation::StatusCode::OutOfRange};
    }
    return m_slots[slotIndex];
}

XipMmuStats HybridXipMmu::Stats() const noexcept
{
    XipMmuStats stats{};
    stats.activeSlotCount = m_activeSlotCount;
    stats.hits = m_hits;
    stats.misses = m_misses;
    stats.evictions = m_evictions;
    stats.psramEvictions = m_psramEvictions;
    stats.flashEvictions = m_flashEvictions;
    for (std::size_t i = 0U; i < m_activeSlotCount; ++i)
    {
        if (m_slots[i].valid)
        {
            ++stats.usedSlotCount;
            if (m_slots[i].pinCount > 0U)
            {
                ++stats.pinnedSlotCount;
            }
        }
    }
    return stats;
}

} // namespace gbx::kernel::architecture::realizations::esp32s3
