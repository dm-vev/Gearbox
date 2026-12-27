/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Architecture Realization (World0)
 * Module: GbxKernelArchitecture
 * File:   Esp32S3MmuPmsRegs.hpp
 *
 * External Memory MMU table programming, cache invalidation, and World0/World1
 * PMS region enforcement behind an injectable MMIO bus for host verification.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Abi/Architecture/EspressifEsp32S3/Esp32S3SoC.h"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"

namespace gbx::kernel::architecture::realizations::esp32s3
{

// Verified ESP32-S3 unified External Memory MMU & World Controller register map.
struct Esp32S3MmuLayout
{
    static constexpr std::uintptr_t kExtmemBase = 0x600C4000U;
    static constexpr std::uintptr_t kMmuTableBase = 0x600C5000U;
    static constexpr std::uintptr_t kWorldCntlBase = 0x600D0000U;
    static constexpr std::uintptr_t kPmsBase = 0x600C1000U;

    // Unified 512-entry (64 KB/page) MMU layout matching Bootloader linker scripts.
    static constexpr std::uint16_t kKernelIromFirstEntry = 0U;
    static constexpr std::uint16_t kKernelIromEntryCount = 24U; // 0x42000000..0x4217FFFF
    static constexpr std::uint16_t kKernelDromFirstEntry = 24U;
    static constexpr std::uint16_t kKernelDromEntryCount = 8U; // 0x3C180000..0x3C1FFFFF

    static constexpr std::uint16_t kWorld1IromFirstEntry = 64U;
    static constexpr std::uint16_t kWorld1IromEntryCount = 8U; // 0x42400000..0x4247FFFF
    static constexpr std::uint16_t kWorld1DromFirstEntry = 72U;
    static constexpr std::uint16_t kWorld1DromEntryCount = 4U; // 0x3C480000..0x3C4BFFFF
    static constexpr std::uint16_t kPsramFirstEntry = 128U;
    static constexpr std::uint16_t kPsramEntryCount = 128U; // 0x3C800000..0x3CFFFFFF

    static constexpr std::uintptr_t kWorld1IromBase = 0x42400000U;
    static constexpr std::uintptr_t kWorld1DromBase = 0x3C480000U;
    static constexpr std::uintptr_t kPsramWindowBase = 0x3C800000U;
    static constexpr std::size_t kPsramWindowBytes = 8U * 1024U * 1024U;

    // Hardware MMU table bit 14 is inverted on ESP32-S3 silicon (1 = INVALID, 0 = VALID).
    static constexpr std::uint32_t kHwMmuInvalidBit = (1U << 14U);
    static constexpr std::uint32_t kHwMmuTargetPsramBit = (1U << 15U);
    static constexpr std::uint32_t kHwMmuSensitiveBit = (1U << 16U);

    // Verified ESP32-S3 TRM Ch. 15 World Controller register offsets (Core 1 at +0x400).
    static constexpr std::uintptr_t kWclCoreStride = 0x400U;
    static constexpr std::uintptr_t kWclTriggerAddrOffset = 0x140U;
    static constexpr std::uintptr_t kWclWorldPrepareOffset = 0x144U;
    static constexpr std::uintptr_t kWclWorldUpdateOffset = 0x148U;
    static constexpr std::uint32_t kWorld0Mask = 0x01U;
    static constexpr std::uint32_t kWorld1Mask = 0x02U;

    [[nodiscard]] static constexpr bool IsKernelReservedEntry(std::uint16_t entryIndex) noexcept
    {
        return entryIndex < (kKernelDromFirstEntry + kKernelDromEntryCount);
    }

    [[nodiscard]] static constexpr bool IsWorld1CodeEntry(std::uint16_t entryIndex) noexcept
    {
        return entryIndex >= kWorld1IromFirstEntry &&
               entryIndex < (kWorld1IromFirstEntry + kWorld1IromEntryCount);
    }

    [[nodiscard]] static constexpr bool IsWorld1DataEntry(std::uint16_t entryIndex) noexcept
    {
        return entryIndex >= kWorld1DromFirstEntry &&
               entryIndex < (kWorld1DromFirstEntry + kWorld1DromEntryCount);
    }

    [[nodiscard]] static constexpr bool IsPsramEntry(std::uint16_t entryIndex) noexcept
    {
        return entryIndex >= kPsramFirstEntry && entryIndex < (kPsramFirstEntry + kPsramEntryCount);
    }

    [[nodiscard]] static constexpr std::uint32_t
    ToHardwareMmuEntry(std::uint32_t logicalWord) noexcept
    {
        const std::uint32_t physPage = logicalWord & GBX_ESP32S3_MMU_PAGE_NUMBER_MASK;
        const bool isValid = (logicalWord & GBX_ESP32S3_MMU_ENTRY_VALID_BIT) != 0U;
        std::uint32_t hw = physPage;
        if (!isValid)
        {
            hw |= kHwMmuInvalidBit;
        }
        if ((logicalWord & GBX_ESP32S3_MMU_TARGET_PSRAM_BIT) != 0U)
        {
            hw |= kHwMmuTargetPsramBit;
        }
        if ((logicalWord & GBX_ESP32S3_MMU_SENSITIVE_BIT) != 0U)
        {
            hw |= kHwMmuSensitiveBit;
        }
        return hw;
    }
};

struct PmsRegionDescriptor
{
    std::uintptr_t startAddress{0U};
    std::size_t sizeBytes{0U};
    GbxMemoryProtection protection{GBX_MEM_PROT_NONE};
    std::uint8_t worldMask{static_cast<std::uint8_t>(Esp32S3MmuLayout::kWorld1Mask)};
    bool locked{false};
};

// Injectable MMIO register bus allowing Host unit tests to verify every EXTMEM MMU,
// cache invalidation, and World Controller PMS write without hardware access.
struct Esp32S3MmuRegisterOps
{
    void* context{nullptr};
    void (*writeMmuEntry)(void* ctx, std::uint16_t entryIndex,
                          std::uint32_t hwWord) noexcept {nullptr};
    std::uint32_t (*readMmuEntry)(void* ctx, std::uint16_t entryIndex) noexcept {nullptr};
    void (*invalidateICache)(void* ctx) noexcept {nullptr};
    void (*invalidateDCache)(void* ctx) noexcept {nullptr};
    void (*writePmsRegion)(void* ctx, std::uint8_t regionIndex,
                           const PmsRegionDescriptor& region) noexcept {nullptr};
    void (*setCoreWorldTransition)(void* ctx, std::uint8_t coreId, std::uintptr_t triggerAddr,
                                   std::uint32_t targetWorldMask) noexcept {nullptr};
};

struct MmuSyncCounters
{
    std::uint32_t mmuWrites{0U};
    std::uint32_t mmuInvalidations{0U};
    std::uint32_t iCacheFlushes{0U};
    std::uint32_t dCacheFlushes{0U};
    std::uint32_t pmsUpdates{0U};
    std::uint32_t worldTransitions{0U};
};

// Hardware EXTMEM MMU table programmer and World0/World1 PMS enforcement controller.
class Esp32S3MmuPmsController
{
public:
    static constexpr std::size_t kMaxPmsRegions = GBX_ESP32S3_PMS_WORLD1_REGION_COUNT;

    Esp32S3MmuPmsController() noexcept = default;

    void AttachRegisterOps(const Esp32S3MmuRegisterOps& ops) noexcept;
    [[nodiscard]] static Esp32S3MmuRegisterOps DefaultSiliconOps() noexcept;

    [[nodiscard]] foundation::Status ProgramEntry(std::uint16_t entryIndex,
                                                  std::uint32_t logicalEntryWord) noexcept;
    [[nodiscard]] foundation::Status InvalidateEntry(std::uint16_t entryIndex) noexcept;
    [[nodiscard]] std::uint32_t ReadHardwareEntry(std::uint16_t entryIndex) const noexcept;
    void FlushCaches(bool flushInstruction, bool flushData) noexcept;

    [[nodiscard]] foundation::Status
    ConfigureWorld1PmsRegion(std::uint8_t regionIndex, const PmsRegionDescriptor& desc) noexcept;
    [[nodiscard]] foundation::Status ClearWorld1PmsRegions(GbxProcessId ownerId) noexcept;
    [[nodiscard]] foundation::Status
    CheckWorld1Access(std::uintptr_t address, std::size_t sizeBytes,
                      GbxMemoryProtection requiredProt) const noexcept;
    [[nodiscard]] foundation::Status PrepareWorld1CallGate(std::uint8_t coreId,
                                                           std::uintptr_t entryAddr) noexcept;
    void SetActiveWorld1Owner(GbxProcessId ownerId) noexcept;
    [[nodiscard]] GbxProcessId ActiveWorld1Owner() const noexcept;
    [[nodiscard]] MmuSyncCounters Counters() const noexcept;

private:
    [[nodiscard]] static bool IsValidRange(std::uintptr_t start, std::size_t size) noexcept;

    Esp32S3MmuRegisterOps m_ops{};
    std::array<std::uint32_t, GBX_ESP32S3_MMU_TABLE_ENTRY_COUNT> m_shadowTable{};
    std::array<PmsRegionDescriptor, kMaxPmsRegions> m_pmsRegions{};
    std::array<GbxProcessId, kMaxPmsRegions> m_pmsOwners{};
    GbxProcessId m_activeOwner{0U};
    MmuSyncCounters m_counters{};
};

} // namespace gbx::kernel::architecture::realizations::esp32s3
