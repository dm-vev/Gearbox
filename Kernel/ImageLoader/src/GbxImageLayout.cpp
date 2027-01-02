// World0 — reserve the image prefix and main stack before publishing mappings.
#include "ElfRelocations.hpp"
#include <cstring>

namespace gbx::kernel::loader
{
namespace
{

[[nodiscard]] foundation::Status
MapSegmentPages(const XipMmuBridge& bridge, GbxProcessId processId, std::uint64_t contentHash64,
                std::uint16_t pageCursor, std::uint16_t firstPage, std::uintptr_t segVaddr,
                std::size_t segPages, std::size_t pageBytes, GbxXipPlacement place,
                GbxMemoryProtection prot, std::size_t& outSlotsMapped) noexcept
{
    for (std::size_t p = 0U; p < segPages; ++p)
    {
        const auto logicalPage = static_cast<std::uint16_t>(pageCursor + p);
        const auto backingPage = static_cast<std::uint16_t>(firstPage + logicalPage);
        if (bridge.mapSegment != nullptr)
        {
            const foundation::Status st =
                bridge.mapSegment(bridge.context, processId, contentHash64, logicalPage,
                                  backingPage, segVaddr + (p * pageBytes), pageBytes, place, prot);
            if (!st.is_ok())
            {
                return st;
            }
        }
        ++outSlotsMapped;
    }
    return foundation::Status::ok();
}

void CopySegments(std::span<const std::uint8_t> elfPayload, std::span<ImageSegment> mapped,
                  std::uint8_t* cursor, LoadedGbxInstance& outInstance) noexcept
{
    constexpr auto page = GbxImageLoader::kDefaultMmuPageBytes;
    const auto entry = outInstance.entryVirtualAddress;
    std::size_t writable = 0;
    for (auto& seg : mapped)
    {
        const auto& info = seg.info;
        seg.bytes = cursor;
        std::memset(cursor, 0, seg.pages * page);
        std::memcpy(cursor, elfPayload.data() + info.fileOffset, info.fileSize);
        if (info.protection & GBX_MEM_PROT_EXECUTE)
        {
            if (!outInstance.codeBytes)
                outInstance.codeVirtualBase = seg.address;
            outInstance.codeBytes += info.memorySize;
            if (entry >= info.virtualAddress && entry - info.virtualAddress < info.fileSize)
                outInstance.entryVirtualAddress = seg.address + (entry - info.virtualAddress);
        }
        else
        {
            seg.address = reinterpret_cast<std::uintptr_t>(cursor);
            if (!outInstance.dataBytes)
                outInstance.dataVirtualBase = seg.address;
            outInstance.dataBytes += info.memorySize;
            if (info.protection & GBX_MEM_PROT_WRITE)
                outInstance.writable[writable++] = {cursor, info.memorySize};
        }
        cursor += seg.pages * page;
    }
}

} // namespace

foundation::Status GbxImageLoader::MapSegments(
    GbxProcessId processId, std::uint64_t contentHash64, std::span<const std::uint8_t> elfPayload,
    std::span<const ValidatedSegmentInfo> segments, std::uint32_t quotaBytes,
    std::uint32_t stackBytes, std::span<const architecture::RelocationEntry> relocations,
    std::uint64_t nowTick, LoadedGbxInstance& outInstance) noexcept
{
    constexpr auto page = kDefaultMmuPageBytes;
    std::array<ImageSegment, kMaxSegments> layout{};
    const auto mapped = std::span{layout}.first(segments.size());
    std::size_t imageBytes = 0;
    std::uintptr_t code = m_codeWindowBase;
    for (std::size_t i = 0; i < segments.size(); ++i)
    {
        auto& seg = mapped[i];
        seg.info = segments[i];
        seg.pages = 1U + (seg.info.memorySize - 1U) / page;
        if (seg.pages > memory::PsramPoolManager::kMaxPages || seg.info.alignment > page)
            return foundation::StatusCode::OutOfRange;
        imageBytes += seg.pages * page;
        if (seg.info.protection & GBX_MEM_PROT_EXECUTE)
        {
            if (seg.pages > 8 || code - m_codeWindowBase > (8U - seg.pages) * page ||
                code > UINTPTR_MAX - seg.pages * page)
                return foundation::StatusCode::AddressSpaceExhausted;
            seg.address = code;
            code += seg.pages * page;
        }
    }
    if (!m_mmuBridge.mapSegment || !m_mmuBridge.evictOwner)
        return foundation::StatusCode::NotSupported;
    const auto arena =
        m_psramPool.AllocateProcessArena(processId, quotaBytes, nowTick, false, imageBytes);
    if (!arena)
        return arena.error();
    // Image pages are separate. The reserved main stack is charged to the TLSF quota.
    auto* stack = (*arena)->Allocate(stackBytes, 16U);
    if (!stack)
    {
        ReleaseMappings(processId);
        return foundation::StatusCode::QuotaExceeded;
    }
    outInstance.stackBase = reinterpret_cast<std::uintptr_t>(stack);
    outInstance.stackBytes = stackBytes;
    const auto* lease = m_psramPool.FindLease(processId);
    if (!lease)
    {
        ReleaseMappings(processId);
        return foundation::StatusCode::InternalError;
    }
    CopySegments(elfPayload, mapped, lease->basePointer, outInstance);
    auto status = RelocateImage(elfPayload, mapped, m_relocator, relocations);
    std::uint16_t offset = 0;
    for (const auto& seg : mapped)
    {
        if (!status)
            break;
        status = MapSegmentPages(m_mmuBridge, processId, contentHash64, offset, lease->firstPage,
                                 seg.address, seg.pages, page, GBX_XIP_RAM, seg.info.protection,
                                 outInstance.mmuSlotsMapped);
        offset = static_cast<std::uint16_t>(offset + seg.pages);
    }
    if (!status)
        ReleaseMappings(processId);
    else if (m_mmuBridge.flushCaches)
        m_mmuBridge.flushCaches(m_mmuBridge.context, true, true);
    return status;
}

} // namespace gbx::kernel::loader
