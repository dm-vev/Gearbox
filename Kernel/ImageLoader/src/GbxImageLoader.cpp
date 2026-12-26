/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Image Loader (World0)
 * Module: GbxKernelImageLoader
 * File:   GbxImageLoader.cpp
 *
 * Hardware-independent .gbx ELF32 loader with 64 KiB page-aligned multi-page
 * segment mapping, RX/RW relocation application, entry rebasing, and O(1) teardown.
 */
#include "gbx/Kernel/ImageLoader/GbxImageLoader.hpp"

#include <cstring>

#include "gbx/Kernel/ImageLoader/PackageVerifier.hpp"

namespace gbx::kernel::loader
{

GbxImageLoader::GbxImageLoader(const XipMmuBridge& mmuBridge,
                               const architecture::IBinaryRelocator& relocator,
                               memory::PsramPoolManager& psramPool,
                               std::uintptr_t codeWindowBase) noexcept
    : m_mmuBridge(mmuBridge)
    , m_relocator(relocator)
    , m_psramPool(psramPool)
    , m_codeWindowBase(codeWindowBase)
{
}

namespace
{

[[nodiscard]] std::size_t PagesForSegment(std::size_t sizeBytes, std::size_t pageBytes) noexcept
{
    return (sizeBytes == 0U) ? 0U : ((sizeBytes + (pageBytes - 1U)) / pageBytes);
}

[[nodiscard]] foundation::Status
CopyRelocateSegment(std::uint8_t* dst, std::span<const std::uint8_t> elfPayload,
                    const ValidatedSegmentInfo& seg,
                    const architecture::IBinaryRelocator& relocator, std::uintptr_t loadBias,
                    std::span<const architecture::RelocationEntry> relocations) noexcept
{
    std::memcpy(dst, elfPayload.data() + seg.fileOffset, seg.fileSize);
    if (seg.memorySize > seg.fileSize)
    {
        std::memset(dst + seg.fileSize, 0, seg.memorySize - seg.fileSize);
    }
    for (const architecture::RelocationEntry& entry : relocations)
    {
        if (entry.target_offset >= seg.memorySize)
        {
            continue;
        }
        const std::span<const architecture::RelocationEntry> one{&entry, 1U};
        if (const auto st =
                relocator.apply_relocation_batch(dst, seg.memorySize, loadBias, one, {});
            !st.is_ok())
        {
            return st;
        }
    }
    return foundation::Status::ok();
}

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

} // namespace

foundation::Status GbxImageLoader::MapSegments(
    GbxProcessId processId, std::uint64_t contentHash64, std::span<const std::uint8_t> elfPayload,
    std::span<const ValidatedSegmentInfo> segments, const ParsedAppManifest& manifest,
    std::span<const architecture::RelocationEntry> relocations, std::uint64_t nowTick,
    LoadedGbxInstance& outInstance) noexcept
{
    const auto arenaRes =
        m_psramPool.AllocateProcessArena(processId, manifest.psramQuotaBytes, nowTick, false);
    if (!arenaRes.has_value())
    {
        return arenaRes.error();
    }
    const memory::PsramAllocationLease* lease = m_psramPool.FindLease(processId);
    if (lease == nullptr || lease->basePointer == nullptr)
    {
        (void)m_psramPool.ReleaseProcessArena(processId, true);
        return foundation::StatusCode::InternalError;
    }

    const std::uintptr_t rawEntry = outInstance.entryVirtualAddress;
    std::uint8_t* segmentCursor = lease->basePointer;
    std::size_t remaining = lease->byteSize;
    std::uint16_t pageCursor = 0U;

    for (const ValidatedSegmentInfo& seg : segments)
    {
        const std::size_t segPages = PagesForSegment(seg.memorySize, kDefaultMmuPageBytes);
        const std::size_t alignedSpan = segPages * kDefaultMmuPageBytes;
        if (alignedSpan == 0U || alignedSpan > remaining)
        {
            TeardownProcess(processId);
            return foundation::StatusCode::OutOfMemory;
        }
        const bool isExec = (seg.protection & GBX_MEM_PROT_EXECUTE) != 0U;
        const std::uintptr_t segVaddr =
            isExec ? (m_codeWindowBase +
                      static_cast<std::uintptr_t>(pageCursor) * kDefaultMmuPageBytes)
                   : reinterpret_cast<std::uintptr_t>(segmentCursor);
        const std::uintptr_t loadBias = static_cast<std::uintptr_t>(seg.virtualAddress);
        if (const foundation::Status st = CopyRelocateSegment(segmentCursor, elfPayload, seg,
                                                              m_relocator, loadBias, relocations);
            !st.is_ok())
        {
            TeardownProcess(processId);
            return st;
        }
        const GbxXipPlacement place = isExec ? manifest.preferredXip : GBX_XIP_RAM;
        if (const foundation::Status mapSt = MapSegmentPages(
                m_mmuBridge, processId, contentHash64, pageCursor, lease->firstPage, segVaddr,
                segPages, kDefaultMmuPageBytes, place, seg.protection, outInstance.mmuSlotsMapped);
            !mapSt.is_ok())
        {
            TeardownProcess(processId);
            return mapSt;
        }
        if (isExec)
        {
            outInstance.codeVirtualBase = segVaddr;
            outInstance.codeBytes += seg.memorySize;
            const std::uintptr_t segEnd =
                static_cast<std::uintptr_t>(seg.virtualAddress) + seg.memorySize;
            if (rawEntry >= seg.virtualAddress && rawEntry < segEnd)
            {
                outInstance.entryVirtualAddress =
                    segVaddr + (rawEntry - static_cast<std::uintptr_t>(seg.virtualAddress));
            }
        }
        else
        {
            outInstance.dataVirtualBase = segVaddr;
            outInstance.dataBytes += seg.memorySize;
        }
        pageCursor = static_cast<std::uint16_t>(pageCursor + segPages);
        segmentCursor += alignedSpan;
        remaining -= alignedSpan;
    }
    if (m_mmuBridge.flushCaches != nullptr)
    {
        m_mmuBridge.flushCaches(m_mmuBridge.context, true, true);
    }
    return foundation::Status::ok();
}

foundation::Expected<LoadedGbxInstance> GbxImageLoader::LoadPackageBytes(
    std::string_view appId, GbxProcessId processId, std::span<const std::uint8_t> packageBytes,
    const ParsedAppManifest& manifest, const GbxSystemCallTableV1& syscallTable,
    GbxCapabilityMask allowedCeiling, std::span<const architecture::RelocationEntry> relocations,
    std::uint64_t nowTick) noexcept
{
    if (processId == 0U || appId.empty())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (syscallTable.struct_size != sizeof(GbxSystemCallTableV1) || syscallTable.invoke == nullptr)
    {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::AbiVersionMismatch});
    }
    const auto pkgRes =
        PackageVerifier::VerifyPackage(packageBytes, allowedCeiling & manifest.capabilities);
    if (!pkgRes.has_value())
    {
        return foundation::unexpected(pkgRes.error());
    }
    const auto elfHdr = ElfSegmentValidator::ValidateHeader(pkgRes.value().elfPayload,
                                                            m_relocator.supported_elf_machine());
    if (!elfHdr.has_value())
    {
        return foundation::unexpected(elfHdr.error());
    }
    std::array<ValidatedSegmentInfo, kMaxSegments> segments{};
    const auto summary =
        ElfSegmentValidator::ValidateSegments(pkgRes.value().elfPayload, elfHdr.value(), segments);
    if (!summary.has_value())
    {
        return foundation::unexpected(summary.error());
    }
    std::size_t freeIdx = kMaxLoadedApps;
    for (std::size_t i = 0U; i < kMaxLoadedApps; ++i)
    {
        if (!m_loaded[i].active)
        {
            freeIdx = i;
            break;
        }
    }
    if (freeIdx == kMaxLoadedApps)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::QuotaExceeded});
    }
    LoadedGbxInstance inst{};
    inst.processId = processId;
    (void)inst.appId.assign(appId);
    inst.entryVirtualAddress = elfHdr.value().entry;
    inst.effectiveCapabilities = pkgRes.value().effectiveCapabilities;
    inst.contentHash64 = pkgRes.value().header.content_hash64;
    inst.boundSyscallTable = syscallTable;
    const std::span<const ValidatedSegmentInfo> segSpan{segments.data(),
                                                        summary.value().loadSegmentCount};
    if (const foundation::Status mapSt =
            MapSegments(processId, inst.contentHash64, pkgRes.value().elfPayload, segSpan, manifest,
                        relocations, nowTick, inst);
        !mapSt.is_ok())
    {
        return foundation::unexpected(mapSt);
    }
    inst.active = true;
    m_loaded[freeIdx] = inst;
    return inst;
}

foundation::Expected<LoadedGbxInstance> GbxImageLoader::LoadFromSd(
    std::string_view appId, GbxProcessId processId, GbxHandle bootstrapChannel,
    const ImageStorageReader& storage, std::span<std::uint8_t> imageScratch,
    std::span<char> manifestScratch, const GbxSystemCallTableV1& syscallTable,
    GbxCapabilityMask allowedCeiling, std::span<const architecture::RelocationEntry> relocations,
    AppLaunchFn entryTrampoline, std::int32_t& outExitCode, std::uint64_t nowTick) noexcept
{
    if (storage.readFile == nullptr)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    std::array<char, 96> pathBuf{};
    if (const foundation::Status pst = FormatAppPath(appId, "manifest.json", pathBuf); !pst.is_ok())
    {
        return foundation::unexpected(pst);
    }
    const std::span<std::uint8_t> mBytes{reinterpret_cast<std::uint8_t*>(manifestScratch.data()),
                                         manifestScratch.size()};
    const auto mLen = storage.readFile(storage.context, pathBuf.data(), mBytes);
    if (!mLen.has_value())
    {
        return foundation::unexpected(mLen.error());
    }
    const auto manifest = ParseManifestJson(std::string_view{manifestScratch.data(), mLen.value()});
    if (!manifest.has_value())
    {
        return foundation::unexpected(manifest.error());
    }
    if (const foundation::Status pst = FormatAppPath(appId, "app.gbx", pathBuf); !pst.is_ok())
    {
        return foundation::unexpected(pst);
    }
    const auto gbxLen = storage.readFile(storage.context, pathBuf.data(), imageScratch);
    if (!gbxLen.has_value())
    {
        return foundation::unexpected(gbxLen.error());
    }
    const auto loaded =
        LoadPackageBytes(appId, processId, imageScratch.subspan(0U, gbxLen.value()),
                         manifest.value(), syscallTable, allowedCeiling, relocations, nowTick);
    if (loaded.has_value() && entryTrampoline != nullptr)
    {
        outExitCode =
            entryTrampoline(loaded.value().entryVirtualAddress, &loaded.value().boundSyscallTable,
                            processId, bootstrapChannel);
        if (outExitCode != 0)
        {
            TeardownProcess(processId);
        }
    }
    return loaded;
}

void GbxImageLoader::TeardownProcess(GbxProcessId processId) noexcept
{
    if (processId == 0U)
    {
        return;
    }
    if (m_mmuBridge.evictOwner != nullptr)
    {
        m_mmuBridge.evictOwner(m_mmuBridge.context, processId);
    }
    (void)m_psramPool.ReleaseProcessArena(processId, true);
    if (m_mmuBridge.flushCaches != nullptr)
    {
        m_mmuBridge.flushCaches(m_mmuBridge.context, true, true);
    }
    for (LoadedGbxInstance& inst : m_loaded)
    {
        if (inst.active && inst.processId == processId)
        {
            inst = LoadedGbxInstance{};
        }
    }
}

const LoadedGbxInstance* GbxImageLoader::FindLoaded(GbxProcessId processId) const noexcept
{
    for (const LoadedGbxInstance& inst : m_loaded)
    {
        if (inst.active && inst.processId == processId)
        {
            return &inst;
        }
    }
    return nullptr;
}

std::size_t GbxImageLoader::ActiveCount() const noexcept
{
    std::size_t count = 0U;
    for (const LoadedGbxInstance& inst : m_loaded)
    {
        if (inst.active)
        {
            ++count;
        }
    }
    return count;
}

} // namespace gbx::kernel::loader
