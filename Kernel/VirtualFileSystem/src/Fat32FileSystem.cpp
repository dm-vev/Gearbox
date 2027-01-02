/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Microkernel Virtual File System (World0)
 * Module: GbxKernelVfs
 * File:   Fat32FileSystem.cpp
 *
 * IVfsMountBackend realization for FAT32 removable storage volumes.
 */

#include "gbx/Kernel/VirtualFileSystem/Fat32FileSystem.hpp"

namespace gbx::kernel::virtual_file_system
{
namespace
{

using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;

} // namespace

Status Fat32FileSystem::Mount(hardware::abstract::IBlockStorageDevice& device) noexcept
{
    if (!device.is_media_present())
    {
        return StatusCode::MediaRemoved;
    }
    m_device = &device;
    m_mountedGeneration = device.media_generation();
    m_handles.fill(OpenHandle{});
    if (const Status st = ParseBootSector(); !st.is_ok())
    {
        m_device = nullptr;
        m_mounted = false;
        return st;
    }
    m_mounted = true;
    return Status::ok();
}

void Fat32FileSystem::Unmount() noexcept
{
    if (m_mounted && m_device != nullptr && CheckMediaFenced().is_ok() &&
        !m_device->is_write_protected())
    {
        (void)WriteFsInfo();
        (void)m_device->flush();
    }
    DetachMedia();
}

void Fat32FileSystem::DetachMedia() noexcept
{
    m_handles.fill(OpenHandle{});
    m_mounted = false;
    m_device = nullptr;
    m_mountedGeneration = 0U;
}

Status Fat32FileSystem::CheckMediaFenced() const noexcept
{
    if (!m_mounted || m_device == nullptr || !m_device->is_media_present() ||
        m_device->media_generation() != m_mountedGeneration)
    {
        return StatusCode::MediaRemoved;
    }
    return Status::ok();
}

Expected<std::uint64_t> Fat32FileSystem::Open(std::string_view relativePath,
                                              GbxOpenFlags openFlags) noexcept
{
    if (const Status st = CheckMediaFenced(); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    std::uint32_t parentClus = 0U;
    std::string_view baseName{};
    if (const Status resSt = ResolveParentPath(relativePath, parentClus, baseName); !resSt.is_ok())
    {
        return foundation::unexpected(resSt);
    }
    if (baseName.empty())
    {
        return foundation::unexpected(Status{StatusCode::IsDirectory});
    }
    DirEntryLocation loc{};
    const auto found = FindChildEntry(parentClus, baseName);
    if (found.has_value())
    {
        if ((openFlags & (GBX_OPEN_CREATE | GBX_OPEN_EXCLUSIVE)) ==
            (GBX_OPEN_CREATE | GBX_OPEN_EXCLUSIVE))
        {
            return foundation::unexpected(Status{StatusCode::AlreadyExists});
        }
        loc = found.value();
        if ((loc.attributes & kAttrDirectory) != 0U && (openFlags & GBX_OPEN_WRITE) != 0U)
        {
            return foundation::unexpected(Status{StatusCode::IsDirectory});
        }
        if ((openFlags & GBX_OPEN_TRUNCATE) != 0U)
        {
            if (loc.firstCluster >= 2U)
            {
                if (const Status frSt = FreeClusterChain(loc.firstCluster); !frSt.is_ok())
                {
                    return foundation::unexpected(frSt);
                }
            }
            loc.firstCluster = 0U;
            loc.fileSize = 0U;
            if (const Status upSt = UpdateShortEntry(loc); !upSt.is_ok())
            {
                return foundation::unexpected(upSt);
            }
        }
    }
    else
    {
        if (found.error() != StatusCode::NotFound)
        {
            return foundation::unexpected(found.error());
        }
        if ((openFlags & GBX_OPEN_CREATE) == 0U)
        {
            return foundation::unexpected(Status{StatusCode::NotFound});
        }
        const auto created = CreateDirEntry(parentClus, baseName, kAttrArchive, 0U, 0U);
        if (!created.has_value())
        {
            return foundation::unexpected(created.error());
        }
        loc = created.value();
    }
    for (OpenHandle& h : m_handles)
    {
        if (!h.active)
        {
            h = OpenHandle{true, m_nextHandleId++, openFlags, loc};
            return h.handleId;
        }
    }
    return foundation::unexpected(Status{StatusCode::HandleTableExhausted});
}

Status Fat32FileSystem::Close(std::uint64_t backendHandle) noexcept
{
    OpenHandle* h = FindHandle(backendHandle);
    if (h == nullptr)
    {
        return StatusCode::InvalidHandle;
    }
    *h = OpenHandle{};
    return Status::ok();
}

Expected<VfsStatInfo> Fat32FileSystem::Stat(std::string_view relativePath) noexcept
{
    if (const Status st = CheckMediaFenced(); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    std::uint32_t parentClus = 0U;
    std::string_view baseName{};
    if (const Status resSt = ResolveParentPath(relativePath, parentClus, baseName); !resSt.is_ok())
    {
        return foundation::unexpected(resSt);
    }
    if (baseName.empty())
    {
        return VfsStatInfo{GBX_NODE_DIRECTORY, 0ULL, GBX_PERM_DEFAULT_DIRECTORY, 0U};
    }
    const auto found = FindChildEntry(parentClus, baseName);
    if (!found.has_value())
    {
        return foundation::unexpected(found.error());
    }
    const bool isDir = (found.value().attributes & kAttrDirectory) != 0U;
    return VfsStatInfo{isDir ? GBX_NODE_DIRECTORY : GBX_NODE_REGULAR_FILE, found.value().fileSize,
                       isDir ? GBX_PERM_DEFAULT_DIRECTORY : GBX_PERM_DEFAULT_FILE, 0U};
}

Status Fat32FileSystem::Unlink(std::string_view relativePath) noexcept
{
    if (const Status st = CheckMediaFenced(); !st.is_ok())
    {
        return st;
    }
    std::uint32_t parentClus = 0U;
    std::string_view baseName{};
    if (const Status resSt = ResolveParentPath(relativePath, parentClus, baseName); !resSt.is_ok())
    {
        return resSt;
    }
    if (baseName.empty())
    {
        return StatusCode::InvalidArgument;
    }
    const auto found = FindChildEntry(parentClus, baseName);
    if (!found.has_value())
    {
        return found.error();
    }
    if (const Status delSt = DeleteDirEntry(found.value()); !delSt.is_ok())
    {
        return delSt;
    }
    return (found.value().firstCluster >= 2U) ? FreeClusterChain(found.value().firstCluster)
                                              : Status::ok();
}

Status Fat32FileSystem::Mkdir(std::string_view relativePath) noexcept
{
    if (const Status st = CheckMediaFenced(); !st.is_ok())
    {
        return st;
    }
    std::uint32_t parentClus = 0U;
    std::string_view baseName{};
    if (const Status resSt = ResolveParentPath(relativePath, parentClus, baseName); !resSt.is_ok())
    {
        return resSt;
    }
    if (baseName.empty())
    {
        return Status::ok();
    }
    if (const auto existing = FindChildEntry(parentClus, baseName); existing.has_value())
    {
        return ((existing.value().attributes & kAttrDirectory) != 0U)
                   ? Status::ok()
                   : Status{StatusCode::AlreadyExists};
    }
    else if (existing.error() != StatusCode::NotFound)
    {
        return existing.error();
    }
    const auto newClus = AllocateCluster(true);
    if (!newClus.has_value())
    {
        return newClus.error();
    }
    if (const Status initSt = InitializeDirCluster(newClus.value(), parentClus); !initSt.is_ok())
    {
        return initSt;
    }
    const auto created = CreateDirEntry(parentClus, baseName, kAttrDirectory, newClus.value(), 0U);
    return created.has_value() ? Status::ok() : created.error();
}

Status Fat32FileSystem::Rename(std::string_view oldRelativePath,
                               std::string_view newRelativePath) noexcept
{
    if (const Status st = CheckMediaFenced(); !st.is_ok())
    {
        return st;
    }
    std::uint32_t oldParent = 0U;
    std::uint32_t newParent = 0U;
    std::string_view oldBase{};
    std::string_view newBase{};
    if (const Status st = ResolveParentPath(oldRelativePath, oldParent, oldBase); !st.is_ok())
    {
        return st;
    }
    if (const Status st = ResolveParentPath(newRelativePath, newParent, newBase); !st.is_ok())
    {
        return st;
    }
    if (oldBase.empty() || newBase.empty())
    {
        return StatusCode::InvalidArgument;
    }
    const auto srcRes = FindChildEntry(oldParent, oldBase);
    if (!srcRes.has_value())
    {
        return srcRes.error();
    }
    const DirEntryLocation src = srcRes.value();
    const auto existingDst = FindChildEntry(newParent, newBase);
    if (existingDst.has_value())
    {
        if (existingDst.value().dirCluster == src.dirCluster &&
            existingDst.value().shortSlotIndex == src.shortSlotIndex)
        {
            return Status::ok();
        }
        if ((existingDst->attributes & kAttrDirectory) != 0U)
        {
            return StatusCode::IsDirectory;
        }
        DirEntryLocation updatedDst = existingDst.value();
        const std::uint32_t oldDstCluster = updatedDst.firstCluster;
        updatedDst.firstCluster = src.firstCluster;
        updatedDst.fileSize = src.fileSize;
        updatedDst.attributes = src.attributes;
        if (const Status upSt = UpdateShortEntry(updatedDst); !upSt.is_ok())
        {
            return upSt;
        }
        if (const Status delSt = DeleteDirEntry(src); !delSt.is_ok())
        {
            return delSt;
        }
        return (oldDstCluster >= 2U && oldDstCluster != src.firstCluster)
                   ? FreeClusterChain(oldDstCluster)
                   : Status::ok();
    }
    if (existingDst.error() != StatusCode::NotFound)
    {
        return existingDst.error();
    }
    const auto created =
        CreateDirEntry(newParent, newBase, src.attributes, src.firstCluster, src.fileSize);
    return created.has_value() ? DeleteDirEntry(src) : created.error();
}
Expected<bool> Fat32FileSystem::ReadDir(std::string_view relativePath, std::uint64_t cookie,
                                        GbxDirectoryEntry& outEntry) noexcept
{
    if (const Status st = CheckMediaFenced(); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    std::uint32_t parentClus = 0U;
    std::string_view baseName{};
    if (const Status resSt = ResolveParentPath(relativePath, parentClus, baseName); !resSt.is_ok())
    {
        return foundation::unexpected(resSt);
    }
    std::uint32_t targetClus = parentClus;
    if (!baseName.empty())
    {
        const auto found = FindChildEntry(parentClus, baseName);
        if (!found.has_value())
        {
            return foundation::unexpected(found.error());
        }
        if ((found.value().attributes & kAttrDirectory) == 0U)
        {
            return foundation::unexpected(Status{StatusCode::NotDirectory});
        }
        targetClus =
            (found.value().firstCluster >= 2U) ? found.value().firstCluster : m_bpb.rootCluster;
    }
    return ReadDirEntryAtCookie(targetClus, cookie, outEntry);
}
} // namespace gbx::kernel::virtual_file_system
