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

#include <algorithm>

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

foundation::Expected<LoadedGbxInstance> GbxImageLoader::LoadPackageBytes(
    std::string_view appId, GbxProcessId processId, std::span<const std::uint8_t> packageBytes,
    const ParsedAppManifest& manifest, const GbxSystemCallTableV1& syscallTable,
    GbxCapabilityMask allowedCeiling, std::span<const architecture::RelocationEntry> relocations,
    std::uint64_t nowTick, BindGateFn bindGate) noexcept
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
    if (!manifest.Allows(header.manifest.capabilities))
        return foundation::Status{foundation::StatusCode::CapabilityMissing};
    if (manifest.psramQuotaBytes > PackageVerifier::kMaxHeapQuotaBytes)
        return foundation::Status{foundation::StatusCode::QuotaExceeded};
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
    if (!bindGate && ActiveCount() == kMaxLoadedApps)
        return foundation::Status{foundation::StatusCode::QuotaExceeded};
    LoadedGbxInstance inst{};
    inst.processId = processId;
    (void)inst.appId.assign(appId);
    inst.entryVirtualAddress = elfHdr.value().entry;
    inst.effectiveCapabilities = pkgRes.value().effectiveCapabilities;
    inst.contentHash64 = pkgRes.value().header.content_hash64;
    inst.boundSyscallTable = syscallTable;
    const std::span<const ValidatedSegmentInfo> segSpan{segments.data(),
                                                        summary.value().loadSegmentCount};
    // A compact manifest may grant a larger ceiling than the binary requests.
    const auto limit = std::min(manifest.psramQuotaBytes,
                                header.manifest.user_heap_quota_bytes + manifest.stackBytes);
    if (const foundation::Status mapSt =
            MapSegments(processId, inst.contentHash64, pkgRes.value().elfPayload, segSpan, limit,
                        manifest.stackBytes, relocations, nowTick, inst);
        !mapSt.is_ok())
    {
        return foundation::unexpected(mapSt);
    }
    if (auto status = Publish(inst, bindGate); !status)
    {
        ReleaseMappings(processId);
        return status;
    }
    return inst;
}

foundation::Status GbxImageLoader::Publish(LoadedGbxInstance& instance,
                                           BindGateFn bindGate) noexcept
{
    if (bindGate)
    {
        instance.boundSyscallTable.gate_context = bindGate();
        if (!instance.boundSyscallTable.gate_context)
            return foundation::StatusCode::QuotaExceeded;
    }
    const auto available = std::find_if(m_loaded.begin(), m_loaded.end(),
                                        [](const auto& slot) { return !slot.active; });
    if (available == m_loaded.end())
        return foundation::StatusCode::QuotaExceeded;
    instance.launchId = ++m_launchId;
    instance.active = true;
    *available = instance;
    return foundation::Status::ok();
}

foundation::Expected<LoadedGbxInstance> GbxImageLoader::LoadFromSd(
    std::string_view appId, GbxProcessId processId, GbxHandle bootstrapChannel,
    const ImageStorageReader& storage, std::span<std::uint8_t> imageScratch,
    std::span<char> manifestScratch, const GbxSystemCallTableV1& syscallTable,
    GbxCapabilityMask allowedCeiling, std::span<const architecture::RelocationEntry> relocations,
    AppLaunchFn entryTrampoline, std::int32_t& outExitCode, std::uint64_t nowTick,
    BindGateFn bindGate) noexcept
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
    const auto loaded = LoadPackageBytes(appId, processId, imageScratch.subspan(0U, gbxLen.value()),
                                         manifest.value(), syscallTable, allowedCeiling,
                                         relocations, nowTick, bindGate);
    if (loaded.has_value() && entryTrampoline != nullptr)
    {
        outExitCode =
            entryTrampoline(loaded.value().entryVirtualAddress,
                            &FindLoaded(processId)->boundSyscallTable, processId, bootstrapChannel);
        const auto* current = FindLoaded(processId);
        if (!current || current->launchId != loaded->launchId)
        {
            if (outExitCode)
                return foundation::Status{foundation::StatusCode::ProcessFaulted};
            return LoadedGbxInstance{.processId = processId, .appId = loaded->appId};
        }
        if (outExitCode != 0)
        {
            TeardownProcess(processId);
            return foundation::Status{foundation::StatusCode::ProcessFaulted};
        }
    }
    return loaded;
}

void GbxImageLoader::ReleaseMappings(GbxProcessId processId) noexcept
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
}

void GbxImageLoader::TeardownProcess(GbxProcessId processId) noexcept
{
    for (LoadedGbxInstance& inst : m_loaded)
    {
        if (inst.active && inst.processId == processId)
        {
            inst = LoadedGbxInstance{};
            ReleaseMappings(processId);
            return;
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
