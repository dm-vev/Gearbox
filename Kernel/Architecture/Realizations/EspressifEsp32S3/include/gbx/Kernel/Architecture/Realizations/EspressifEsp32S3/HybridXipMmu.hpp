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

enum class XipBackingKind : std::uint8_t
{
    kPsramXip = 0,
    kFlashXip = 1,
};

struct XipMmuMappingResult
{
    std::uint16_t slotIndex{0U};
    std::uint32_t encodedEntry{0U};
    bool cacheHit{false};
    bool evictedPrevious{false};
    std::uint16_t evictedPageNumber{0U};
};

struct XipMmuSlotState
{
    GbxProcessId ownerId{0U};
    std::uint64_t packageHash64{0ULL};
    std::uint16_t pageIndex{0U};
    std::uint16_t backingPageNumber{0U};
    XipBackingKind backingKind{XipBackingKind::kPsramXip};
    GbxMemoryProtection protection{GBX_MEM_PROT_NONE};
    std::uint16_t pinCount{0U};
    std::uint64_t lastUsedTick{0ULL};
    bool valid{false};
};

struct XipMmuStats
{
    std::size_t activeSlotCount{0U};
    std::size_t usedSlotCount{0U};
    std::size_t pinnedSlotCount{0U};
    std::uint32_t hits{0U};
    std::uint32_t misses{0U};
    std::uint32_t evictions{0U};
    std::uint32_t psramEvictions{0U};
    std::uint32_t flashEvictions{0U};
};

// Deterministic 64 KB External Memory MMU slot allocator supporting hybrid PSRAM XIP
// and Flash XIP backing with strict W^X rejection and pin-aware LRU eviction.
class HybridXipMmu
{
public:
    static constexpr std::size_t kPageSizeBytes = GBX_ESP32S3_MMU_PAGE_SIZE_BYTES;
    static constexpr std::size_t kMaxSlots = 64U;
    static constexpr std::uint16_t kInvalidSlot = 0xFFFFU;

    HybridXipMmu() noexcept = default;

    [[nodiscard]] foundation::Status Initialize(std::size_t activeSlotCount = kMaxSlots) noexcept;
    void AttachHardwareController(
        Esp32S3MmuPmsController* controller,
        std::uint16_t baseMmuEntryIndex = Esp32S3MmuLayout::kWorld1IromFirstEntry) noexcept;

    [[nodiscard]] foundation::Expected<XipMmuMappingResult>
    MapPage(GbxProcessId ownerId, std::uint64_t packageHash64, std::uint16_t pageIndex,
            std::uint16_t backingPageNumber, XipBackingKind backingKind,
            GbxMemoryProtection protection) noexcept;

    [[nodiscard]] foundation::Status PinSlot(std::uint16_t slotIndex) noexcept;
    [[nodiscard]] foundation::Status UnpinSlot(std::uint16_t slotIndex) noexcept;
    [[nodiscard]] foundation::Status UnmapSlot(std::uint16_t slotIndex) noexcept;
    [[nodiscard]] std::size_t EvictOwner(GbxProcessId ownerId) noexcept;

    [[nodiscard]] std::uint16_t LookupSlot(GbxProcessId ownerId, std::uint64_t packageHash64,
                                           std::uint16_t pageIndex) const noexcept;
    [[nodiscard]] foundation::Expected<std::uint32_t>
    EncodeEntry(std::uint16_t slotIndex) const noexcept;
    [[nodiscard]] foundation::Expected<XipMmuSlotState>
    QuerySlot(std::uint16_t slotIndex) const noexcept;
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
