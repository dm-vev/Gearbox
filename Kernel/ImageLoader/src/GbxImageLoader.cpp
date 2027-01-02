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

#include "ElfRelocations.hpp"
#include "gbx/Foundation/CheckedMath.hpp"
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
    const auto arena = m_psramPool.AllocateProcessArena(processId, manifest.psramQuotaBytes,
                                                        nowTick, false, imageBytes);
    if (!arena)
        return arena.error();
    const auto* lease = m_psramPool.FindLease(processId);
    if (!lease)
    {
        TeardownProcess(processId);
        return foundation::StatusCode::InternalError;
    }
    auto* cursor = lease->basePointer;
    const auto entry = outInstance.entryVirtualAddress;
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
        }
        cursor += seg.pages * page;
    }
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
        TeardownProcess(processId);
    else if (m_mmuBridge.flushCaches)
        m_mmuBridge.flushCaches(m_mmuBridge.context, true, true);
    return status;
}

foundation::Expected<LoadedGbxInstance> GbxImageLoader::LoadPackageBytes(
    std::string_view appId, GbxProcessId processId, std::span<const std::uint8_t> packageBytes,
    const ParsedAppManifest& manifest, const GbxSystemCallTableV1& syscallTable,
    GbxCapabilityMask allowedCeiling, std::span<const architecture::RelocationEntry> relocations,
    std::uint64_t nowTick) noexcept
{
    if (!processId || appId.empty() || appId != manifest.appId.view() || appId.size() > 31U)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (syscallTable.struct_size != sizeof(GbxSystemCallTableV1) ||
        syscallTable.invoke == nullptr || syscallTable.abi_version.major != GBX_ABI_VERSION_MAJOR ||
        syscallTable.abi_version.minor > GBX_ABI_VERSION_MINOR)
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
    const auto& header = pkgRes->header;
    if (header.target_elf_machine != m_relocator.supported_elf_machine() ||
        appId != header.manifest.image_identifier ||
        header.manifest.main_stack_bytes != manifest.stackBytes ||
        header.manifest.user_heap_quota_bytes > manifest.psramQuotaBytes ||
        manifest.stackBytes > manifest.psramQuotaBytes)
        return foundation::Status{foundation::StatusCode::MalformedPayload};
    if (header.import_count || header.dependency_count)
        return foundation::Status{foundation::StatusCode::NotSupported};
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
    outExitCode = 0;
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
    if (*mLen > manifestScratch.size())
        return foundation::Status{foundation::StatusCode::BufferTooSmall};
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
    if (*gbxLen > imageScratch.size())
        return foundation::Status{foundation::StatusCode::BufferTooSmall};
    const auto loaded =
        LoadPackageBytes(appId, processId, imageScratch.subspan(0U, gbxLen.value()),
                         manifest.value(), syscallTable, allowedCeiling, relocations, nowTick);
    if (loaded.has_value() && entryTrampoline != nullptr)
    {
        outExitCode =
            entryTrampoline(loaded.value().entryVirtualAddress,
                            &FindLoaded(processId)->boundSyscallTable, processId, bootstrapChannel);
        if (outExitCode != 0)
        {
            TeardownProcess(processId);
            return foundation::Status{foundation::StatusCode::ProcessFaulted};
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
