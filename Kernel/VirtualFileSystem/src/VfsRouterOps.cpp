/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Microkernel Virtual File System (World0)
 * Module: GbxKernelVfs
 * File:   VfsRouterOps.cpp
 *
 * Capability-checked VFS directory, rename, sync, statfs, and atomic write paths.
 */

#include "gbx/Kernel/VirtualFileSystem/VfsRouter.hpp"

#include "gbx/Foundation/AsciiText.hpp"
#include <array>

namespace gbx::kernel::virtual_file_system
{
namespace
{

using foundation::Expected;
using foundation::ScopedLock;
using foundation::Status;
using foundation::StatusCode;

[[nodiscard]] bool BuildSiblingTempPath(std::string_view targetCanonical, std::uint32_t seq,
                                        PathNormalizer::CanonicalPath& outTempPath) noexcept
{
    const std::size_t lastSlash = targetCanonical.rfind('/');
    if (lastSlash == std::string_view::npos)
    {
        return false;
    }
    const std::string_view parent = targetCanonical.substr(0U, lastSlash + 1U);
    std::array<char, 16U> revDigits{};
    std::size_t digitCount = 0U;
    std::uint32_t val = seq;
    do
    {
        revDigits[digitCount++] = static_cast<char>('0' + (val % 10U));
        val /= 10U;
    } while (val > 0U && digitCount < revDigits.size());
    if (!outTempPath.assign(parent) || !outTempPath.append(".tmp_"))
    {
        return false;
    }
    while (digitCount > 0U)
    {
        if (!outTempPath.append_char(revDigits[--digitCount]))
        {
            return false;
        }
    }
    return true;
}

} // namespace

Status VfsRouter::Mkdir(std::string_view rawPath, const messaging::CallerIdentity& caller) noexcept
{
    PathNormalizer::CanonicalPath canonical{};
    if (const Status normSt = PathNormalizer::Normalize(rawPath, canonical); !normSt.is_ok())
    {
        return normSt;
    }
    const auto match = m_mountTable.ResolveLongestPrefix(canonical.view());
    if (!match.has_value())
    {
        return match.error();
    }
    if (const Status acc = CheckMountAccess(match->entry, canonical.view(), true, caller);
        !acc.is_ok())
    {
        return acc;
    }
    return match->entry.backend->Mkdir(match->relativePath.view());
}

Status VfsRouter::Rename(std::string_view oldRawPath, std::string_view newRawPath,
                         const messaging::CallerIdentity& caller) noexcept
{
    PathNormalizer::CanonicalPath oldCanonical{};
    PathNormalizer::CanonicalPath newCanonical{};
    if (const Status st = PathNormalizer::Normalize(oldRawPath, oldCanonical); !st.is_ok())
    {
        return st;
    }
    if (const Status st = PathNormalizer::Normalize(newRawPath, newCanonical); !st.is_ok())
    {
        return st;
    }
    const auto oldMatch = m_mountTable.ResolveLongestPrefix(oldCanonical.view());
    if (!oldMatch.has_value())
    {
        return oldMatch.error();
    }
    const auto newMatch = m_mountTable.ResolveLongestPrefix(newCanonical.view());
    if (!newMatch.has_value())
    {
        return newMatch.error();
    }
    if (oldMatch->entry.mountId != newMatch->entry.mountId)
    {
        return StatusCode::CrossMountRename;
    }
    if (const Status acc = CheckMountAccess(oldMatch->entry, oldCanonical.view(), true, caller);
        !acc.is_ok())
    {
        return acc;
    }
    if (const Status acc = CheckMountAccess(newMatch->entry, newCanonical.view(), true, caller);
        !acc.is_ok())
    {
        return acc;
    }
    return oldMatch->entry.backend->Rename(oldMatch->relativePath.view(),
                                           newMatch->relativePath.view());
}

Expected<bool> VfsRouter::ReadDir(std::string_view rawPath, std::uint64_t cookie,
                                  GbxDirectoryEntry& outEntry,
                                  const messaging::CallerIdentity& caller) noexcept
{
    PathNormalizer::CanonicalPath canonical{};
    if (const Status normSt = PathNormalizer::Normalize(rawPath, canonical); !normSt.is_ok())
    {
        return foundation::unexpected(normSt);
    }
    const auto match = m_mountTable.ResolveLongestPrefix(canonical.view());
    if (!match.has_value())
    {
        return foundation::unexpected(match.error());
    }
    if (const Status acc = CheckMountAccess(match->entry, canonical.view(), false, caller);
        !acc.is_ok())
    {
        return foundation::unexpected(acc);
    }
    return match->entry.backend->ReadDir(match->relativePath.view(), cookie, outEntry);
}

Status VfsRouter::Sync(VfsDescriptor descriptor, GbxProcessId callerProcessId) noexcept
{
    IVfsMountBackend* backend = nullptr;
    std::uint64_t handle = 0U;
    GbxMountId mountId = GBX_MOUNT_ID_INVALID;
    {
        ScopedLock guard(m_lock);
        Status err = Status::ok();
        DescriptorSlot* slot = ResolveDescriptorLocked(descriptor, callerProcessId, err);
        if (slot == nullptr)
        {
            return err;
        }
        backend = slot->backend;
        handle = slot->backendHandle;
        mountId = slot->mountId;
    }
    if (!m_mountTable.IsMountActive(mountId))
    {
        return StatusCode::MediaRemoved;
    }
    return backend->Sync(handle);
}

Status VfsRouter::SyncMount(std::string_view rawPath,
                            const messaging::CallerIdentity& caller) noexcept
{
    PathNormalizer::CanonicalPath canonical{};
    if (const Status normSt = PathNormalizer::Normalize(rawPath, canonical); !normSt.is_ok())
    {
        return normSt;
    }
    const auto match = m_mountTable.ResolveLongestPrefix(canonical.view());
    if (!match.has_value())
    {
        return match.error();
    }
    if (const Status acc = CheckMountAccess(match->entry, canonical.view(), false, caller);
        !acc.is_ok())
    {
        return acc;
    }
    return match->entry.backend->SyncVolume();
}

Expected<VfsVolumeStats> VfsRouter::StatFs(std::string_view rawPath,
                                           const messaging::CallerIdentity& caller) noexcept
{
    PathNormalizer::CanonicalPath canonical{};
    if (const Status normSt = PathNormalizer::Normalize(rawPath, canonical); !normSt.is_ok())
    {
        return foundation::unexpected(normSt);
    }
    const auto match = m_mountTable.ResolveLongestPrefix(canonical.view());
    if (!match.has_value())
    {
        return foundation::unexpected(match.error());
    }
    if (const Status acc = CheckMountAccess(match->entry, canonical.view(), false, caller);
        !acc.is_ok())
    {
        return foundation::unexpected(acc);
    }
    return match->entry.backend->StatFs();
}

Expected<VfsDescriptor> VfsRouter::OpenAtomicTemp(const PathNormalizer::CanonicalPath& canonical,
                                                  PathNormalizer::CanonicalPath& tempPath,
                                                  const messaging::CallerIdentity& caller) noexcept
{
    for (std::size_t attempt = 0U; attempt < kMaxOpenDescriptors; ++attempt)
    {
        std::uint32_t seq;
        {
            ScopedLock guard(m_lock);
            seq = m_nextAtomicTempSeq++;
        }
        if (!BuildSiblingTempPath(canonical.view(), seq, tempPath))
        {
            return Status{StatusCode::PathTooLong};
        }
        if (foundation::AsciiText::EqualsIgnoreCase(canonical.view(), tempPath.view()))
        {
            continue;
        }
        const auto opened =
            Open(tempPath.view(), GBX_OPEN_WRITE | GBX_OPEN_CREATE | GBX_OPEN_EXCLUSIVE, caller);
        if (opened)
        {
            return *opened;
        }
        if (opened.error() != StatusCode::AlreadyExists)
        {
            return opened.error();
        }
    }
    return Status{StatusCode::AlreadyExists};
}

Status VfsRouter::WriteFileAtomic(std::string_view rawPath, std::span<const std::uint8_t> data,
                                  const messaging::CallerIdentity& caller) noexcept
{
    PathNormalizer::CanonicalPath canonical{};
    if (const Status normSt = PathNormalizer::Normalize(rawPath, canonical); !normSt.is_ok())
    {
        return normSt;
    }
    const auto target = m_mountTable.ResolveLongestPrefix(canonical.view());
    if (!target)
    {
        return target.error();
    }
    if (const auto st = CheckMountAccess(target->entry, canonical.view(), true, caller);
        !st.is_ok())
    {
        return st;
    }
    PathNormalizer::CanonicalPath tempPath{};
    const auto opened = OpenAtomicTemp(canonical, tempPath, caller);
    if (!opened)
    {
        return opened.error();
    }
    const auto fd = *opened;
    Status status = Status::ok();
    if (!data.empty())
    {
        const auto wrRes = Write(fd, caller.processId, 0ULL, data);
        if (!wrRes.has_value())
        {
            status = wrRes.error();
        }
        else if (wrRes.value() != data.size())
        {
            status = StatusCode::InputOutputError;
        }
    }
    if (status.is_ok())
    {
        status = Sync(fd, caller.processId);
    }
    const Status closeSt = Close(fd, caller.processId);
    if (!status.is_ok() || !closeSt.is_ok())
    {
        const Status cleanup = Unlink(tempPath.view(), caller);
        if (!cleanup.is_ok() && cleanup != StatusCode::NotFound)
        {
            return cleanup;
        }
        return !status.is_ok() ? status : closeSt;
    }
    if (const Status renSt = Rename(tempPath.view(), canonical.view(), caller); !renSt.is_ok())
    {
        // FAT can fail after publishing the destination. Unlinking the source
        // then frees the live destination chain. Leave uncertain state for recovery.
        return renSt;
    }
    return SyncMount(canonical.view(), caller);
}

} // namespace gbx::kernel::virtual_file_system
