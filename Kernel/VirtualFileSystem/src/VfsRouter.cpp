/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (VirtualFileSystem)
 * Module: GbxKernelVfs
 * File:   VfsRouter.cpp
 *
 * Implements VfsRouter descriptor allocation, generation/ownership checks,
 * capability/domain enforcement, and backend dispatch. Zero heap allocation.
 */
#include "gbx/Kernel/VirtualFileSystem/VfsRouter.hpp"

namespace gbx::kernel::virtual_file_system
{

VfsRouter::VfsRouter(MountTable& mountTable) noexcept
    : m_mountTable(mountTable)
{
}

GbxCapabilityScopeKind VfsRouter::ScopeKindForPath(std::string_view canonicalPath) noexcept
{
    if (PathNormalizer::IsPathPrefix("/dev", canonicalPath))
    {
        return GBX_SCOPE_DEVICE_NODE;
    }
    return GBX_SCOPE_VFS_PATH_PREFIX;
}

foundation::Status VfsRouter::CheckMountAccess(const MountEntry& entry,
                                               std::string_view canonicalPath, bool writeIntent,
                                               const messaging::CallerIdentity& caller) noexcept
{
    if (writeIntent && MountTable::IsReadOnly(entry))
    {
        return foundation::StatusCode::ReadOnlyFileSystem;
    }
    const GbxCapabilityMask requiredCap =
        writeIntent ? (entry.readCapability | entry.writeCapability) : entry.readCapability;
    const std::uint8_t accessFlags =
        writeIntent
            ? static_cast<std::uint8_t>(GBX_CAP_SCOPE_ACCESS_READ | GBX_CAP_SCOPE_ACCESS_WRITE)
            : static_cast<std::uint8_t>(GBX_CAP_SCOPE_ACCESS_READ);
    return messaging::CapabilityScopeMatcher::CheckScopedDomainAccess(
        caller, entry.ownerDomain, entry.isolateDomains, requiredCap,
        ScopeKindForPath(canonicalPath), canonicalPath, accessFlags);
}

VfsRouter::DescriptorSlot* VfsRouter::ResolveDescriptorLocked(VfsDescriptor descriptor,
                                                              GbxProcessId callerProcessId,
                                                              foundation::Status& outError) noexcept
{
    if (descriptor == kInvalidVfsDescriptor)
    {
        outError = foundation::StatusCode::InvalidHandle;
        return nullptr;
    }
    const std::uint32_t gen = static_cast<std::uint32_t>(descriptor >> 32U);
    const std::size_t idx = static_cast<std::size_t>(descriptor & 0xFFFFFFFFULL);
    if (idx >= kMaxOpenDescriptors)
    {
        outError = foundation::StatusCode::InvalidHandle;
        return nullptr;
    }
    DescriptorSlot& slot = m_descriptors[idx];
    if (!slot.active || slot.generation != gen)
    {
        outError = foundation::StatusCode::StaleHandle;
        return nullptr;
    }
    if (slot.ownerProcessId != callerProcessId)
    {
        outError = foundation::StatusCode::AccessDenied;
        return nullptr;
    }
    outError = foundation::Status::ok();
    return &slot;
}

foundation::Expected<VfsDescriptor>
VfsRouter::Open(std::string_view rawPath, GbxOpenFlags openFlags,
                const messaging::CallerIdentity& caller) noexcept
{
    PathNormalizer::CanonicalPath canonical{};
    const foundation::Status normStatus = PathNormalizer::Normalize(rawPath, canonical);
    if (!normStatus.is_ok())
    {
        return normStatus;
    }
    const auto match = m_mountTable.ResolveLongestPrefix(canonical.view());
    if (!match.has_value())
    {
        return match.error();
    }
    const bool writeIntent =
        (openFlags & (GBX_OPEN_WRITE | GBX_OPEN_CREATE | GBX_OPEN_TRUNCATE | GBX_OPEN_APPEND)) !=
        0U;
    const foundation::Status access =
        CheckMountAccess(match->entry, canonical.view(), writeIntent, caller);
    if (!access.is_ok())
    {
        return access;
    }
    const auto backendRes = match->entry.backend->Open(match->relativePath.view(), openFlags);
    if (!backendRes.has_value())
    {
        return backendRes.error();
    }
    foundation::ScopedLock guard(m_lock);
    for (std::size_t i = 0U; i < kMaxOpenDescriptors; ++i)
    {
        DescriptorSlot& slot = m_descriptors[i];
        if (!slot.active)
        {
            const std::uint32_t gen = m_nextGeneration++;
            slot.active = true;
            slot.generation = gen;
            slot.ownerProcessId = caller.processId;
            slot.mountId = match->entry.mountId;
            slot.backend = match->entry.backend;
            slot.backendHandle = backendRes.value();
            slot.openFlags = openFlags;
            slot.readOnlyMount = MountTable::IsReadOnly(match->entry);
            return MakeDescriptor(gen, i);
        }
    }
    const foundation::Status closeStatus = match->entry.backend->Close(backendRes.value());
    if (!closeStatus.is_ok())
    {
        return closeStatus;
    }
    return foundation::Status{foundation::StatusCode::HandleTableExhausted};
}

foundation::Status VfsRouter::Close(VfsDescriptor descriptor, GbxProcessId callerProcessId) noexcept
{
    IVfsMountBackend* backend = nullptr;
    std::uint64_t handle = 0U;
    {
        foundation::ScopedLock guard(m_lock);
        foundation::Status err = foundation::Status::ok();
        DescriptorSlot* slot = ResolveDescriptorLocked(descriptor, callerProcessId, err);
        if (slot == nullptr)
        {
            return err;
        }
        backend = slot->backend;
        handle = slot->backendHandle;
        *slot = DescriptorSlot{};
    }
    if (backend == nullptr)
    {
        return foundation::StatusCode::InvalidState;
    }
    return backend->Close(handle);
}

foundation::Expected<std::size_t> VfsRouter::Read(VfsDescriptor descriptor,
                                                  GbxProcessId callerProcessId,
                                                  std::uint64_t offset,
                                                  std::span<std::uint8_t> outBuffer) noexcept
{
    IVfsMountBackend* backend = nullptr;
    std::uint64_t handle = 0U;
    GbxMountId mountId = GBX_MOUNT_ID_INVALID;
    {
        foundation::ScopedLock guard(m_lock);
        foundation::Status err = foundation::Status::ok();
        DescriptorSlot* slot = ResolveDescriptorLocked(descriptor, callerProcessId, err);
        if (slot == nullptr)
        {
            return err;
        }
        if ((slot->openFlags & GBX_OPEN_READ) == 0U)
        {
            return foundation::Status{foundation::StatusCode::InsufficientRights};
        }
        backend = slot->backend;
        handle = slot->backendHandle;
        mountId = slot->mountId;
    }
    if (!m_mountTable.IsMountActive(mountId))
    {
        return foundation::Status{foundation::StatusCode::MediaRemoved};
    }
    return backend->Read(handle, offset, outBuffer);
}

foundation::Expected<std::size_t> VfsRouter::Write(VfsDescriptor descriptor,
                                                   GbxProcessId callerProcessId,
                                                   std::uint64_t offset,
                                                   std::span<const std::uint8_t> data) noexcept
{
    IVfsMountBackend* backend = nullptr;
    std::uint64_t handle = 0U;
    GbxMountId mountId = GBX_MOUNT_ID_INVALID;
    {
        foundation::ScopedLock guard(m_lock);
        foundation::Status err = foundation::Status::ok();
        DescriptorSlot* slot = ResolveDescriptorLocked(descriptor, callerProcessId, err);
        if (slot == nullptr)
        {
            return err;
        }
        if (slot->readOnlyMount)
        {
            return foundation::Status{foundation::StatusCode::ReadOnlyFileSystem};
        }
        if ((slot->openFlags & GBX_OPEN_WRITE) == 0U)
        {
            return foundation::Status{foundation::StatusCode::InsufficientRights};
        }
        backend = slot->backend;
        handle = slot->backendHandle;
        mountId = slot->mountId;
    }
    if (!m_mountTable.IsMountActive(mountId))
    {
        return foundation::Status{foundation::StatusCode::MediaRemoved};
    }
    return backend->Write(handle, offset, data);
}

foundation::Expected<VfsStatInfo> VfsRouter::Stat(std::string_view rawPath,
                                                  const messaging::CallerIdentity& caller) noexcept
{
    PathNormalizer::CanonicalPath canonical{};
    const foundation::Status normStatus = PathNormalizer::Normalize(rawPath, canonical);
    if (!normStatus.is_ok())
    {
        return normStatus;
    }
    const auto match = m_mountTable.ResolveLongestPrefix(canonical.view());
    if (!match.has_value())
    {
        return match.error();
    }
    const foundation::Status access =
        CheckMountAccess(match->entry, canonical.view(), false, caller);
    if (!access.is_ok())
    {
        return access;
    }
    return match->entry.backend->Stat(match->relativePath.view());
}

foundation::Status VfsRouter::Unlink(std::string_view rawPath,
                                     const messaging::CallerIdentity& caller) noexcept
{
    PathNormalizer::CanonicalPath canonical{};
    const foundation::Status normStatus = PathNormalizer::Normalize(rawPath, canonical);
    if (!normStatus.is_ok())
    {
        return normStatus;
    }
    const auto match = m_mountTable.ResolveLongestPrefix(canonical.view());
    if (!match.has_value())
    {
        return match.error();
    }
    const foundation::Status access =
        CheckMountAccess(match->entry, canonical.view(), true, caller);
    if (!access.is_ok())
    {
        return access;
    }
    return match->entry.backend->Unlink(match->relativePath.view());
}

std::size_t VfsRouter::CloseAllForProcess(GbxProcessId exitingProcessId) noexcept
{
    struct PendingClose
    {
        IVfsMountBackend* backend{nullptr};
        std::uint64_t handle{0U};
    };
    std::array<PendingClose, kMaxOpenDescriptors> toClose{};
    std::size_t closeCount = 0U;
    {
        foundation::ScopedLock guard(m_lock);
        for (DescriptorSlot& slot : m_descriptors)
        {
            if (slot.active && slot.ownerProcessId == exitingProcessId)
            {
                toClose[closeCount++] = PendingClose{slot.backend, slot.backendHandle};
                slot = DescriptorSlot{};
            }
        }
    }
    std::size_t closedOk = 0U;
    for (std::size_t i = 0U; i < closeCount; ++i)
    {
        if (toClose[i].backend != nullptr && toClose[i].backend->Close(toClose[i].handle).is_ok())
        {
            ++closedOk;
        }
    }
    return closedOk;
}

std::size_t VfsRouter::OpenDescriptorCount() const noexcept
{
    foundation::ScopedLock guard(m_lock);
    std::size_t count = 0U;
    for (const DescriptorSlot& slot : m_descriptors)
    {
        if (slot.active)
        {
            ++count;
        }
    }
    return count;
}

} // namespace gbx::kernel::virtual_file_system
