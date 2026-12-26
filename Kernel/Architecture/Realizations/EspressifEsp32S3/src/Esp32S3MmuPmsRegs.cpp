/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Architecture Realization (World0)
 * Module: GbxKernelArchitecture
 * File:   Esp32S3MmuPmsRegs.cpp
 *
 * External Memory MMU table programming, safe writeback-before-invalidate cache
 * flushing, TRM Ch. 15 World Controller transitions, and PMS enforcement seams.
 */
#include "gbx/Kernel/Architecture/Realizations/EspressifEsp32S3/Esp32S3MmuPmsRegs.hpp"

#include "gbx/Foundation/CheckedMath.hpp"

#if defined(GEARBOX_TARGET_ESP32S3)
extern "C"
{
    void Cache_WriteBack_All(void);
    void Cache_Invalidate_ICache_All(void);
    void Cache_Invalidate_DCache_All(void);
}
#endif

namespace gbx::kernel::architecture::realizations::esp32s3
{

namespace
{

#if defined(GEARBOX_TARGET_ESP32S3)
void SiliconWriteMmuEntry(void* /*ctx*/, std::uint16_t entryIndex, std::uint32_t hwWord) noexcept
{
    volatile std::uint32_t* table =
        reinterpret_cast<volatile std::uint32_t*>(Esp32S3MmuLayout::kMmuTableBase);
    table[entryIndex] = hwWord;
}

std::uint32_t SiliconReadMmuEntry(void* /*ctx*/, std::uint16_t entryIndex) noexcept
{
    volatile const std::uint32_t* table =
        reinterpret_cast<volatile const std::uint32_t*>(Esp32S3MmuLayout::kMmuTableBase);
    return table[entryIndex];
}

void SiliconInvalidateICache(void* /*ctx*/) noexcept
{
    Cache_Invalidate_ICache_All();
    asm volatile("memw; isync" ::: "memory");
}

void SiliconInvalidateDCache(void* /*ctx*/) noexcept
{
    // Flush dirty cached writes (e.g. newly loaded .gbx code/data in PSRAM) BEFORE
    // invalidating DCache so lines are never silently discarded.
    Cache_WriteBack_All();
    Cache_Invalidate_DCache_All();
    asm volatile("memw; isync" ::: "memory");
}

void SiliconWritePmsRegion(void* /*ctx*/, std::uint8_t /*regionIndex*/,
                           const PmsRegionDescriptor& /*region*/) noexcept
{
    // Intentionally do NOT write synthetic {start,size,flags} tuples into 0x600C1000
    // (SENSITIVE_DMA_APBPERI_PMS_MONITOR_0_REG), which would corrupt/lock unrelated
    // ESP32-S3 SENSITIVE registers. Software enforcement runs via m_pmsRegions /
    // CheckWorld1Access(), while verified TRM Ch. 14 split-line programming plugs
    // into the injectable Esp32S3MmuRegisterOps::writePmsRegion hook.
}

void SiliconSetCoreWorld(void* /*ctx*/, std::uint8_t coreId, std::uintptr_t triggerAddr,
                         std::uint32_t targetWorldMask) noexcept
{
    if (coreId >= GBX_ESP32S3_CPU_CORE_COUNT)
    {
        return;
    }
    const std::uintptr_t coreBase =
        Esp32S3MmuLayout::kWorldCntlBase +
        static_cast<std::uintptr_t>(coreId) * Esp32S3MmuLayout::kWclCoreStride;
    volatile std::uint32_t* triggerReg = reinterpret_cast<volatile std::uint32_t*>(
        coreBase + Esp32S3MmuLayout::kWclTriggerAddrOffset);
    volatile std::uint32_t* prepareReg = reinterpret_cast<volatile std::uint32_t*>(
        coreBase + Esp32S3MmuLayout::kWclWorldPrepareOffset);
    volatile std::uint32_t* updateReg = reinterpret_cast<volatile std::uint32_t*>(
        coreBase + Esp32S3MmuLayout::kWclWorldUpdateOffset);
    *triggerReg = static_cast<std::uint32_t>(triggerAddr);
    *prepareReg = targetWorldMask;
    *updateReg = 1U;
}
#endif

} // namespace

void Esp32S3MmuPmsController::AttachRegisterOps(const Esp32S3MmuRegisterOps& ops) noexcept
{
    m_ops = ops;
}

Esp32S3MmuRegisterOps Esp32S3MmuPmsController::DefaultSiliconOps() noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    return Esp32S3MmuRegisterOps{
        nullptr,
        &SiliconWriteMmuEntry,
        &SiliconReadMmuEntry,
        &SiliconInvalidateICache,
        &SiliconInvalidateDCache,
        &SiliconWritePmsRegion,
        &SiliconSetCoreWorld,
    };
#else
    return Esp32S3MmuRegisterOps{};
#endif
}

bool Esp32S3MmuPmsController::IsValidRange(std::uintptr_t start, std::size_t size) noexcept
{
    if (size == 0U)
    {
        return false;
    }
    return foundation::checked_add<std::uint64_t>(start, size).has_value();
}

foundation::Status Esp32S3MmuPmsController::ProgramEntry(std::uint16_t entryIndex,
                                                         std::uint32_t logicalEntryWord) noexcept
{
    if (entryIndex >= GBX_ESP32S3_MMU_TABLE_ENTRY_COUNT)
    {
        return foundation::StatusCode::OutOfRange;
    }
    if (Esp32S3MmuLayout::IsKernelReservedEntry(entryIndex))
    {
        return foundation::StatusCode::AccessDenied;
    }
    const std::uint32_t hwWord = Esp32S3MmuLayout::ToHardwareMmuEntry(logicalEntryWord);
    m_shadowTable[entryIndex] = hwWord;
    if (m_ops.writeMmuEntry != nullptr)
    {
        m_ops.writeMmuEntry(m_ops.context, entryIndex, hwWord);
    }
    ++m_counters.mmuWrites;
    return foundation::Status::ok();
}

foundation::Status Esp32S3MmuPmsController::InvalidateEntry(std::uint16_t entryIndex) noexcept
{
    if (entryIndex >= GBX_ESP32S3_MMU_TABLE_ENTRY_COUNT)
    {
        return foundation::StatusCode::OutOfRange;
    }
    if (Esp32S3MmuLayout::IsKernelReservedEntry(entryIndex))
    {
        return foundation::StatusCode::AccessDenied;
    }
    const std::uint32_t invalidWord = Esp32S3MmuLayout::kHwMmuInvalidBit;
    m_shadowTable[entryIndex] = invalidWord;
    if (m_ops.writeMmuEntry != nullptr)
    {
        m_ops.writeMmuEntry(m_ops.context, entryIndex, invalidWord);
    }
    ++m_counters.mmuInvalidations;
    return foundation::Status::ok();
}

std::uint32_t Esp32S3MmuPmsController::ReadHardwareEntry(std::uint16_t entryIndex) const noexcept
{
    if (entryIndex >= GBX_ESP32S3_MMU_TABLE_ENTRY_COUNT)
    {
        return Esp32S3MmuLayout::kHwMmuInvalidBit;
    }
    if (m_ops.readMmuEntry != nullptr)
    {
        return m_ops.readMmuEntry(m_ops.context, entryIndex);
    }
    return m_shadowTable[entryIndex];
}

void Esp32S3MmuPmsController::FlushCaches(bool flushInstruction, bool flushData) noexcept
{
    if (flushInstruction)
    {
        if (m_ops.invalidateICache != nullptr)
        {
            m_ops.invalidateICache(m_ops.context);
        }
        ++m_counters.iCacheFlushes;
    }
    if (flushData)
    {
        if (m_ops.invalidateDCache != nullptr)
        {
            m_ops.invalidateDCache(m_ops.context);
        }
        ++m_counters.dCacheFlushes;
    }
}

foundation::Status
Esp32S3MmuPmsController::ConfigureWorld1PmsRegion(std::uint8_t regionIndex,
                                                  const PmsRegionDescriptor& desc) noexcept
{
    if (regionIndex >= kMaxPmsRegions)
    {
        return foundation::StatusCode::OutOfRange;
    }
    if (!IsValidRange(desc.startAddress, desc.sizeBytes))
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (gbx_memory_protection_violates_wx(desc.protection))
    {
        return foundation::StatusCode::WriteXorExecuteViolation;
    }
    // Reject World1 access to World0 internal SRAM/DRAM ranges.
    const std::uint64_t end = static_cast<std::uint64_t>(desc.startAddress) + desc.sizeBytes;
    const bool touchesDram =
        desc.startAddress < GBX_ESP32S3_INTERNAL_DRAM_LIMIT && end > GBX_ESP32S3_INTERNAL_DRAM_BASE;
    const bool touchesIram =
        desc.startAddress < GBX_ESP32S3_INTERNAL_IRAM_LIMIT && end > GBX_ESP32S3_INTERNAL_IRAM_BASE;
    if ((desc.worldMask & Esp32S3MmuLayout::kWorld1Mask) != 0U && (touchesDram || touchesIram))
    {
        return foundation::StatusCode::AccessDenied;
    }
    m_pmsRegions[regionIndex] = desc;
    m_pmsOwners[regionIndex] = m_activeOwner;
    if (m_ops.writePmsRegion != nullptr)
    {
        m_ops.writePmsRegion(m_ops.context, regionIndex, desc);
    }
    ++m_counters.pmsUpdates;
    return foundation::Status::ok();
}

foundation::Status Esp32S3MmuPmsController::ClearWorld1PmsRegions(GbxProcessId ownerId) noexcept
{
    if (ownerId == 0U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    for (std::size_t i = 0U; i < kMaxPmsRegions; ++i)
    {
        if (m_pmsOwners[i] == ownerId)
        {
            m_pmsRegions[i] = PmsRegionDescriptor{};
            m_pmsOwners[i] = 0U;
            if (m_ops.writePmsRegion != nullptr)
            {
                m_ops.writePmsRegion(m_ops.context, static_cast<std::uint8_t>(i), m_pmsRegions[i]);
            }
            ++m_counters.pmsUpdates;
        }
    }
    if (m_activeOwner == ownerId)
    {
        m_activeOwner = 0U;
    }
    return foundation::Status::ok();
}

foundation::Status
Esp32S3MmuPmsController::CheckWorld1Access(std::uintptr_t address, std::size_t sizeBytes,
                                           GbxMemoryProtection requiredProt) const noexcept
{
    if (!IsValidRange(address, sizeBytes) || requiredProt == GBX_MEM_PROT_NONE)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const std::uint64_t end = static_cast<std::uint64_t>(address) + sizeBytes;
    for (std::size_t i = 0U; i < kMaxPmsRegions; ++i)
    {
        const PmsRegionDescriptor& region = m_pmsRegions[i];
        if (region.sizeBytes == 0U || (region.worldMask & Esp32S3MmuLayout::kWorld1Mask) == 0U)
        {
            continue;
        }
        const std::uint64_t regionEnd =
            static_cast<std::uint64_t>(region.startAddress) + region.sizeBytes;
        if (address >= region.startAddress && end <= regionEnd &&
            (region.protection & requiredProt) == requiredProt)
        {
            return foundation::Status::ok();
        }
    }
    return foundation::StatusCode::AccessDenied;
}

foundation::Status Esp32S3MmuPmsController::PrepareWorld1CallGate(std::uint8_t coreId,
                                                                  std::uintptr_t entryAddr) noexcept
{
    if (coreId >= GBX_ESP32S3_CPU_CORE_COUNT || entryAddr == 0U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (m_ops.setCoreWorldTransition != nullptr)
    {
        m_ops.setCoreWorldTransition(m_ops.context, coreId, entryAddr,
                                     Esp32S3MmuLayout::kWorld1Mask);
    }
    ++m_counters.worldTransitions;
    return foundation::Status::ok();
}

void Esp32S3MmuPmsController::SetActiveWorld1Owner(GbxProcessId ownerId) noexcept
{
    m_activeOwner = ownerId;
}

GbxProcessId Esp32S3MmuPmsController::ActiveWorld1Owner() const noexcept
{
    return m_activeOwner;
}

MmuSyncCounters Esp32S3MmuPmsController::Counters() const noexcept
{
    return m_counters;
}

} // namespace gbx::kernel::architecture::realizations::esp32s3
