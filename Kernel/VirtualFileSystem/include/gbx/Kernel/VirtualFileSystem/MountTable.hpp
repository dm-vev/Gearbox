/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (VirtualFileSystem)
 * Module: GbxKernelVfs
 * File:   MountTable.hpp
 *
 * Declares IVfsMountBackend and MountTable, a fixed-capacity longest-prefix
 * mount registry for /sd, /flash, /dev, /sys, and /srv trees. Guarded by
 * SpinLock; zero heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/Core/SecurityIdentity.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/Mount.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/VfsTypes.h"
#include "gbx/Kernel/VirtualFileSystem/PathNormalizer.hpp"

namespace gbx::kernel::virtual_file_system
{

/// File-node metadata returned by IVfsMountBackend::Stat.
struct VfsStatInfo
{
    GbxNodeType type{GBX_NODE_REGULAR_FILE};                       ///< Node classification.
    std::uint64_t sizeBytes{0U};                                   ///< Logical byte size.
    GbxNodePermissions permissions{GBX_PERM_DEFAULT_FILE};         ///< POSIX-style permission bits.
    GbxNodeAttributeFlags attributeFlags{GBX_NODE_ATTR_FLAG_NONE}; ///< Backend attribute flags.
};

/// Volume capacity and media-generation metadata returned by StatFs.
struct VfsVolumeStats
{
    std::uint64_t totalBytes{0ULL};
    std::uint64_t freeBytes{0ULL};
    std::uint32_t blockSizeBytes{512U};
    GbxMediaGeneration mediaGeneration{GBX_MEDIA_GENERATION_NONE};
};

/// Lightweight backend contract dispatched by VfsRouter for mounted trees.
class IVfsMountBackend
{
public:
    virtual ~IVfsMountBackend() = default;

    [[nodiscard]] virtual foundation::Expected<std::uint64_t>
    Open(std::string_view relativePath, GbxOpenFlags openFlags) noexcept = 0;

    [[nodiscard]] virtual foundation::Status Close(std::uint64_t backendHandle) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    Read(std::uint64_t backendHandle, std::uint64_t offset,
         std::span<std::uint8_t> outBuffer) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    Write(std::uint64_t backendHandle, std::uint64_t offset,
          std::span<const std::uint8_t> data) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<VfsStatInfo>
    Stat(std::string_view relativePath) noexcept = 0;

    [[nodiscard]] virtual foundation::Status Unlink(std::string_view relativePath) noexcept = 0;

    [[nodiscard]] virtual foundation::Status Mkdir(std::string_view /*relativePath*/) noexcept
    {
        return foundation::StatusCode::NotSupported;
    }

    [[nodiscard]] virtual foundation::Status Rename(std::string_view /*oldRelativePath*/,
                                                    std::string_view /*newRelativePath*/) noexcept
    {
        return foundation::StatusCode::NotSupported;
    }

    [[nodiscard]] virtual foundation::Expected<bool>
    ReadDir(std::string_view /*relativePath*/, std::uint64_t /*cookie*/,
            GbxDirectoryEntry& /*outEntry*/) noexcept
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
    }

    [[nodiscard]] virtual foundation::Status Sync(std::uint64_t /*backendHandle*/) noexcept
    {
        return foundation::Status::ok();
    }

    [[nodiscard]] virtual foundation::Status SyncVolume() noexcept
    {
        return foundation::Status::ok();
    }

    [[nodiscard]] virtual foundation::Expected<VfsVolumeStats> StatFs() noexcept
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
    }
};

/// Access-control and read-only options supplied when mounting a backend.
struct MountOptions
{
    GbxMountFlags flags{GBX_MOUNT_FLAG_NONE};
    GbxCapabilityMask readCapability{GBX_CAP_VFS_READ};
    GbxCapabilityMask writeCapability{GBX_CAP_VFS_WRITE};
    GbxSecurityDomainId ownerDomain{GBX_SECURITY_DOMAIN_SYSTEM};
    bool isolateDomains{false};
};

/// Registered mount slot inside MountTable.
struct MountEntry
{
    bool active{false};
    GbxMountId mountId{GBX_MOUNT_ID_INVALID};
    PathNormalizer::CanonicalPath mountPath{};
    IVfsMountBackend* backend{nullptr};
    GbxMountFlags flags{GBX_MOUNT_FLAG_NONE};
    GbxCapabilityMask readCapability{GBX_CAP_VFS_READ};
    GbxCapabilityMask writeCapability{GBX_CAP_VFS_WRITE};
    GbxSecurityDomainId ownerDomain{GBX_SECURITY_DOMAIN_SYSTEM};
    bool isolateDomains{false};
};

/// Result of longest-prefix mount resolution containing the entry and relative path.
struct MountMatch
{
    MountEntry entry{};
    PathNormalizer::CanonicalPath relativePath{};
};

/// Fixed-capacity longest-prefix mount table for /sd, /flash, /dev, /sys, and /srv trees.
class MountTable
{
public:
    static constexpr std::size_t kMaxMounts = 16U;

    MountTable() noexcept = default;
    MountTable(const MountTable&) = delete;
    MountTable& operator=(const MountTable&) = delete;

    [[nodiscard]] foundation::Expected<GbxMountId> Mount(std::string_view mountPath,
                                                         IVfsMountBackend* backend,
                                                         const MountOptions& options) noexcept;

    [[nodiscard]] foundation::Status Unmount(std::string_view mountPath) noexcept;

    [[nodiscard]] foundation::Expected<MountMatch>
    ResolveLongestPrefix(std::string_view canonicalPath) const noexcept;

    [[nodiscard]] bool IsMountActive(GbxMountId mountId) const noexcept;

    [[nodiscard]] std::size_t MountCount() const noexcept;

    [[nodiscard]] static constexpr bool IsReadOnly(const MountEntry& entry) noexcept
    {
        return (entry.flags & GBX_MOUNT_FLAG_READ_ONLY) != 0U;
    }

private:
    mutable foundation::SpinLock m_lock{};
    std::array<MountEntry, kMaxMounts> m_mounts{};
    GbxMountId m_nextMountId{1U};
};

} // namespace gbx::kernel::virtual_file_system
