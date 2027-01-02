/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (VirtualFileSystem)
 * Module: GbxKernelVfs
 * File:   VfsRouter.hpp
 *
 * Declares VfsRouter, a capability-checked, domain-isolated VFS dispatcher
 * managing generation-tagged descriptors over MountTable backends. Guarded by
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
#include "gbx/Kernel/Messaging/CapabilityScopeMatcher.hpp"
#include "gbx/Kernel/VirtualFileSystem/MountTable.hpp"

namespace gbx::kernel::virtual_file_system
{

using VfsDescriptor = std::uint64_t;
inline constexpr VfsDescriptor kInvalidVfsDescriptor = 0U;

/// Capability-checked, domain-isolated VFS dispatcher over MountTable backends.
class VfsRouter
{
public:
    static constexpr std::size_t kMaxOpenDescriptors = 32U;

    explicit VfsRouter(MountTable& mountTable) noexcept;
    VfsRouter(const VfsRouter&) = delete;
    VfsRouter& operator=(const VfsRouter&) = delete;

    [[nodiscard]] foundation::Expected<VfsDescriptor>
    Open(std::string_view rawPath, GbxOpenFlags openFlags,
         const messaging::CallerIdentity& caller) noexcept;

    [[nodiscard]] foundation::Status Close(VfsDescriptor descriptor,
                                           GbxProcessId callerProcessId) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    Read(VfsDescriptor descriptor, GbxProcessId callerProcessId, std::uint64_t offset,
         std::span<std::uint8_t> outBuffer) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    Write(VfsDescriptor descriptor, GbxProcessId callerProcessId, std::uint64_t offset,
          std::span<const std::uint8_t> data) noexcept;

    [[nodiscard]] foundation::Expected<VfsStatInfo>
    Stat(std::string_view rawPath, const messaging::CallerIdentity& caller) noexcept;

    [[nodiscard]] foundation::Status Unlink(std::string_view rawPath,
                                            const messaging::CallerIdentity& caller) noexcept;

    [[nodiscard]] foundation::Status Mkdir(std::string_view rawPath,
                                           const messaging::CallerIdentity& caller) noexcept;

    [[nodiscard]] foundation::Status Rename(std::string_view oldRawPath,
                                            std::string_view newRawPath,
                                            const messaging::CallerIdentity& caller) noexcept;

    [[nodiscard]] foundation::Expected<bool>
    ReadDir(std::string_view rawPath, std::uint64_t cookie, GbxDirectoryEntry& outEntry,
            const messaging::CallerIdentity& caller) noexcept;

    [[nodiscard]] foundation::Status Sync(VfsDescriptor descriptor,
                                          GbxProcessId callerProcessId) noexcept;

    [[nodiscard]] foundation::Status SyncMount(std::string_view rawPath,
                                               const messaging::CallerIdentity& caller) noexcept;

    [[nodiscard]] foundation::Expected<VfsVolumeStats>
    StatFs(std::string_view rawPath, const messaging::CallerIdentity& caller) noexcept;

    /// Crash-safe temp-file write + sync + atomic rename + volume sync.
    [[nodiscard]] foundation::Status
    WriteFileAtomic(std::string_view rawPath, std::span<const std::uint8_t> data,
                    const messaging::CallerIdentity& caller) noexcept;

    /// Stream a regular file through caller-owned scratch using the same publication rules.
    [[nodiscard]] foundation::Status
    CopyFileAtomic(std::string_view source, std::string_view destination,
                   std::span<std::uint8_t> scratch,
                   const messaging::CallerIdentity& caller) noexcept;

    std::size_t CloseAllForProcess(GbxProcessId exitingProcessId) noexcept;

    [[nodiscard]] std::size_t OpenDescriptorCount() const noexcept;

private:
    template <typename Writer>
    [[nodiscard]] foundation::Status PublishFile(const PathNormalizer::CanonicalPath& canonical,
                                                 const messaging::CallerIdentity& caller,
                                                 Writer write) noexcept;

    [[nodiscard]] foundation::Expected<VfsDescriptor>
    OpenAtomicTemp(const PathNormalizer::CanonicalPath& canonical,
                   PathNormalizer::CanonicalPath& tempPath,
                   const messaging::CallerIdentity& caller) noexcept;
    struct DescriptorSlot
    {
        bool active{false};
        std::uint32_t generation{0U};
        GbxProcessId ownerProcessId{0U};
        GbxMountId mountId{GBX_MOUNT_ID_INVALID};
        IVfsMountBackend* backend{nullptr};
        std::uint64_t backendHandle{0U};
        GbxOpenFlags openFlags{GBX_OPEN_NONE};
        bool readOnlyMount{false};
    };

    [[nodiscard]] static constexpr VfsDescriptor MakeDescriptor(std::uint32_t generation,
                                                                std::size_t slotIndex) noexcept
    {
        return (static_cast<VfsDescriptor>(generation) << 32U) |
               static_cast<VfsDescriptor>(slotIndex & 0xFFFFFFFFULL);
    }

    [[nodiscard]] static foundation::Status
    CheckMountAccess(const MountEntry& entry, std::string_view canonicalPath, bool writeIntent,
                     const messaging::CallerIdentity& caller) noexcept;

    [[nodiscard]] static GbxCapabilityScopeKind
    ScopeKindForPath(std::string_view canonicalPath) noexcept;

    [[nodiscard]] DescriptorSlot* ResolveDescriptorLocked(VfsDescriptor descriptor,
                                                          GbxProcessId callerProcessId,
                                                          foundation::Status& outError) noexcept;

    MountTable& m_mountTable;
    mutable foundation::SpinLock m_lock{};
    std::array<DescriptorSlot, kMaxOpenDescriptors> m_descriptors{};
    std::uint32_t m_nextGeneration{1U};
    std::uint32_t m_nextAtomicTempSeq{1U};
};

} // namespace gbx::kernel::virtual_file_system
