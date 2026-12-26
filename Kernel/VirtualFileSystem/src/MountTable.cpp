/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (VirtualFileSystem)
 * Module: GbxKernelVfs
 * File:   MountTable.cpp
 *
 * Implements MountTable mount/unmount lifecycle, longest-prefix resolution,
 * and active-mount queries over the static kMaxMounts table. Zero heap.
 */

#include "gbx/Kernel/VirtualFileSystem/MountTable.hpp"

namespace gbx::kernel::virtual_file_system
{

foundation::Expected<GbxMountId> MountTable::Mount(std::string_view mountPath,
                                                   IVfsMountBackend* backend,
                                                   const MountOptions& options) noexcept
{
    if (backend == nullptr)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    PathNormalizer::CanonicalPath canonical{};
    const foundation::Status normStatus = PathNormalizer::Normalize(mountPath, canonical);
    if (!normStatus.is_ok())
    {
        return normStatus;
    }
    foundation::ScopedLock guard(m_lock);
    for (const MountEntry& existing : m_mounts)
    {
        if (existing.active && existing.mountPath.view() == canonical.view())
        {
            return foundation::Status{foundation::StatusCode::AlreadyExists};
        }
    }
    for (MountEntry& slot : m_mounts)
    {
        if (!slot.active)
        {
            slot.active = true;
            slot.mountId = m_nextMountId++;
            if (!slot.mountPath.assign(canonical.view()))
            {
                slot.active = false;
                return foundation::Status{foundation::StatusCode::PathTooLong};
            }
            slot.backend = backend;
            slot.flags = options.flags;
            slot.readCapability = options.readCapability;
            slot.writeCapability = options.writeCapability;
            slot.ownerDomain = options.ownerDomain;
            slot.isolateDomains = options.isolateDomains;
            return slot.mountId;
        }
    }
    return foundation::Status{foundation::StatusCode::QuotaExceeded};
}

foundation::Status MountTable::Unmount(std::string_view mountPath) noexcept
{
    PathNormalizer::CanonicalPath canonical{};
    const foundation::Status normStatus = PathNormalizer::Normalize(mountPath, canonical);
    if (!normStatus.is_ok())
    {
        return normStatus;
    }
    foundation::ScopedLock guard(m_lock);
    for (MountEntry& slot : m_mounts)
    {
        if (slot.active && slot.mountPath.view() == canonical.view())
        {
            slot = MountEntry{};
            return foundation::Status::ok();
        }
    }
    return foundation::StatusCode::NotFound;
}

foundation::Expected<MountMatch>
MountTable::ResolveLongestPrefix(std::string_view canonicalPath) const noexcept
{
    if (canonicalPath.empty() || canonicalPath.front() != '/')
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    foundation::ScopedLock guard(m_lock);
    const MountEntry* best = nullptr;
    std::size_t bestLen = 0U;
    for (const MountEntry& slot : m_mounts)
    {
        if (!slot.active)
        {
            continue;
        }
        const std::string_view mp = slot.mountPath.view();
        if (!PathNormalizer::IsPathPrefix(mp, canonicalPath))
        {
            continue;
        }
        if (best == nullptr || mp.size() > bestLen)
        {
            best = &slot;
            bestLen = mp.size();
        }
    }
    if (best == nullptr)
    {
        return foundation::Status{foundation::StatusCode::NotFound};
    }
    MountMatch match{};
    match.entry = *best;
    const std::string_view rel =
        PathNormalizer::StripMountPrefix(best->mountPath.view(), canonicalPath);
    if (!match.relativePath.assign(rel))
    {
        return foundation::Status{foundation::StatusCode::PathTooLong};
    }
    return match;
}

bool MountTable::IsMountActive(GbxMountId mountId) const noexcept
{
    if (mountId == GBX_MOUNT_ID_INVALID)
    {
        return false;
    }
    foundation::ScopedLock guard(m_lock);
    for (const MountEntry& slot : m_mounts)
    {
        if (slot.active && slot.mountId == mountId)
        {
            return true;
        }
    }
    return false;
}

std::size_t MountTable::MountCount() const noexcept
{
    foundation::ScopedLock guard(m_lock);
    std::size_t count = 0U;
    for (const MountEntry& slot : m_mounts)
    {
        if (slot.active)
        {
            ++count;
        }
    }
    return count;
}

} // namespace gbx::kernel::virtual_file_system
