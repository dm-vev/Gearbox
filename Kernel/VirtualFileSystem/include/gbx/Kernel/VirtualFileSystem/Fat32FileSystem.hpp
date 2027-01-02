/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Microkernel Virtual File System (World0)
 * Module: GbxKernelVfs
 * File:   Fat32FileSystem.hpp
 *
 * Bare-metal FAT32 filesystem with UTF-8 LFN, cluster allocator, and hot-eject fencing.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/BlockStorageDevice.hpp"
#include "gbx/Kernel/VirtualFileSystem/MountTable.hpp"

namespace gbx::kernel::virtual_file_system
{

struct Fat32BpbInfo
{
    std::uint16_t bytesPerSector{512U};
    std::uint8_t sectorsPerCluster{1U};
    std::uint16_t reservedSectors{32U};
    std::uint8_t numFats{2U};
    std::uint32_t fatSizeSectors{0U};
    std::uint32_t totalSectors{0U};
    std::uint32_t rootCluster{2U};
    std::uint16_t fsInfoSector{1U};
    std::uint32_t firstDataSector{0U};
    std::uint32_t totalClusters{0U};
    std::uint32_t freeClusterCount{0U};
    std::uint32_t nextFreeCluster{3U};
};

// Real FAT32 filesystem with UTF-8 LFN (Latin + Cyrillic), cluster allocation, directory
// traversal, atomic rename, free-space accounting, flush, and media_generation hot-eject fencing.
class Fat32FileSystem final : public IVfsMountBackend
{
public:
    static constexpr std::uint32_t kSectorBytes = 512U;
    static constexpr std::uint32_t kDirEntryBytes = 32U;
    static constexpr std::uint32_t kEntriesPerSector = kSectorBytes / kDirEntryBytes;
    static constexpr std::uint32_t kFatMask = 0x0FFFFFFFU;
    static constexpr std::uint32_t kFatEocMin = 0x0FFFFFF8U;
    static constexpr std::uint32_t kFatEocMark = 0x0FFFFFFFU;
    static constexpr std::uint8_t kAttrReadOnly = 0x01U;
    static constexpr std::uint8_t kAttrHidden = 0x02U;
    static constexpr std::uint8_t kAttrSystem = 0x04U;
    static constexpr std::uint8_t kAttrVolumeId = 0x08U;
    static constexpr std::uint8_t kAttrDirectory = 0x10U;
    static constexpr std::uint8_t kAttrArchive = 0x20U;
    static constexpr std::uint8_t kAttrLfn = 0x0FU;
    static constexpr std::size_t kMaxOpenHandles = 8U;

    Fat32FileSystem() noexcept = default;
    Fat32FileSystem(const Fat32FileSystem&) = delete;
    Fat32FileSystem& operator=(const Fat32FileSystem&) = delete;

    [[nodiscard]] static foundation::Status
    FormatVolume(hardware::abstract::IBlockStorageDevice& device,
                 std::string_view volumeLabel = "GEARBOX6",
                 std::uint8_t sectorsPerCluster = 1U) noexcept;

    [[nodiscard]] foundation::Status
    Mount(hardware::abstract::IBlockStorageDevice& device) noexcept;
    void Unmount() noexcept;
    void DetachMedia() noexcept;
    [[nodiscard]] bool HasOpenFiles() const noexcept
    {
        for (const auto& handle : m_handles)
        {
            if (handle.active)
            {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool IsMounted() const noexcept { return m_mounted; }
    [[nodiscard]] const Fat32BpbInfo& Bpb() const noexcept { return m_bpb; }
    [[nodiscard]] std::uint32_t MountedMediaGeneration() const noexcept
    {
        return m_mountedGeneration;
    }

    static void ExtractLfnChars(std::span<const std::uint8_t, 32U> raw,
                                std::span<std::uint16_t, 13U> outChars) noexcept;

    // IVfsMountBackend interface
    [[nodiscard]] foundation::Expected<std::uint64_t>
    Open(std::string_view relativePath, GbxOpenFlags openFlags) noexcept override;
    [[nodiscard]] foundation::Status Close(std::uint64_t backendHandle) noexcept override;
    [[nodiscard]] foundation::Expected<std::size_t>
    Read(std::uint64_t backendHandle, std::uint64_t offset,
         std::span<std::uint8_t> outBuffer) noexcept override;
    [[nodiscard]] foundation::Expected<std::size_t>
    Write(std::uint64_t backendHandle, std::uint64_t offset,
          std::span<const std::uint8_t> data) noexcept override;
    [[nodiscard]] foundation::Expected<VfsStatInfo>
    Stat(std::string_view relativePath) noexcept override;
    [[nodiscard]] foundation::Status Unlink(std::string_view relativePath) noexcept override;
    [[nodiscard]] foundation::Status Mkdir(std::string_view relativePath) noexcept override;
    [[nodiscard]] foundation::Status Rename(std::string_view oldRelativePath,
                                            std::string_view newRelativePath) noexcept override;
    [[nodiscard]] foundation::Expected<bool> ReadDir(std::string_view relativePath,
                                                     std::uint64_t cookie,
                                                     GbxDirectoryEntry& outEntry) noexcept override;
    [[nodiscard]] foundation::Status Sync(std::uint64_t backendHandle) noexcept override;
    [[nodiscard]] foundation::Status SyncVolume() noexcept override;
    [[nodiscard]] foundation::Expected<VfsVolumeStats> StatFs() noexcept override;

private:
    struct DirEntryLocation
    {
        bool found{false};
        std::uint32_t dirCluster{0U};
        std::uint32_t shortSlotIndex{0U};
        std::uint32_t lfnStartSlot{0U};
        std::uint8_t lfnCount{0U};
        std::uint32_t firstCluster{0U};
        std::uint32_t fileSize{0U};
        std::uint8_t attributes{0U};
        std::array<std::uint8_t, 11U> shortName{};
        foundation::StaticString<63U> utf8Name{};
    };

    struct OpenHandle
    {
        bool active{false};
        std::uint64_t handleId{0ULL};
        GbxOpenFlags flags{GBX_OPEN_NONE};
        DirEntryLocation entry{};
    };

    [[nodiscard]] foundation::Status CheckMediaFenced() const noexcept;
    [[nodiscard]] std::uint32_t ClusterToSector(std::uint32_t cluster) const noexcept;
    [[nodiscard]] std::uint32_t ClusterBytes() const noexcept
    {
        return static_cast<std::uint32_t>(m_bpb.sectorsPerCluster) * kSectorBytes;
    }

    // Format / FAT table operations (Fat32Format.cpp)
    [[nodiscard]] foundation::Status ParseBootSector() noexcept;
    [[nodiscard]] foundation::Status WriteFsInfo() noexcept;
    [[nodiscard]] foundation::Expected<std::uint32_t> ReadFatEntry(std::uint32_t cluster) noexcept;
    [[nodiscard]] foundation::Status WriteFatEntry(std::uint32_t cluster,
                                                   std::uint32_t value) noexcept;
    [[nodiscard]] foundation::Expected<std::uint32_t> AllocateCluster(bool zeroFill) noexcept;
    [[nodiscard]] foundation::Expected<std::uint32_t>
    AdvanceOrAllocCluster(std::uint32_t currentCluster) noexcept;
    [[nodiscard]] foundation::Status FreeClusterChain(std::uint32_t startCluster) noexcept;
    [[nodiscard]] foundation::Status ZeroCluster(std::uint32_t cluster) noexcept;

    // Directory / UTF-8 LFN operations (Fat32Directory.cpp)
    [[nodiscard]] foundation::Status LocateDirSlot(std::uint32_t dirCluster, std::uint32_t slotIdx,
                                                   bool extendIfNeeded, std::uint32_t& outSector,
                                                   std::uint32_t& outOffset) noexcept;
    [[nodiscard]] foundation::Status ReadDirSlot(std::uint32_t dirCluster, std::uint32_t slotIdx,
                                                 std::span<std::uint8_t, 32U> outRaw) noexcept;
    [[nodiscard]] foundation::Status WriteDirSlot(std::uint32_t dirCluster, std::uint32_t slotIdx,
                                                  std::span<const std::uint8_t, 32U> raw,
                                                  bool extendIfNeeded) noexcept;
    [[nodiscard]] foundation::Expected<DirEntryLocation>
    FindChildEntry(std::uint32_t dirCluster, std::string_view childName) noexcept;
    [[nodiscard]] foundation::Status ResolveParentPath(std::string_view relativePath,
                                                       std::uint32_t& outParentCluster,
                                                       std::string_view& outBaseName) noexcept;
    [[nodiscard]] foundation::Expected<DirEntryLocation>
    CreateDirEntry(std::uint32_t dirCluster, std::string_view utf8Name, std::uint8_t attributes,
                   std::uint32_t firstCluster, std::uint32_t fileSize) noexcept;
    [[nodiscard]] foundation::Status DeleteDirEntry(const DirEntryLocation& loc) noexcept;
    [[nodiscard]] foundation::Status UpdateShortEntry(const DirEntryLocation& loc) noexcept;
    [[nodiscard]] foundation::Status InitializeDirCluster(std::uint32_t newCluster,
                                                          std::uint32_t parentCluster) noexcept;
    [[nodiscard]] foundation::Expected<bool>
    ReadDirEntryAtCookie(std::uint32_t dirCluster, std::uint64_t cookie,
                         GbxDirectoryEntry& outEntry) noexcept;
    [[nodiscard]] OpenHandle* FindHandle(std::uint64_t handleId) noexcept;

    // UTF-8 / UCS-2 / LFN codec helpers (Fat32LfnCodec.cpp)
    [[nodiscard]] static std::uint8_t
    ComputeShortNameChecksum(std::span<const std::uint8_t, 11U> name83) noexcept;
    [[nodiscard]] static std::size_t Utf8ToUcs2(std::string_view utf8,
                                                std::span<std::uint16_t> outUcs2) noexcept;
    static void Ucs2ToUtf8(std::span<const std::uint16_t> ucs2,
                           foundation::StaticString<63U>& outUtf8) noexcept;
    static void DecodeShortName83(std::span<const std::uint8_t, 11U> raw,
                                  foundation::StaticString<63U>& outUtf8) noexcept;
    static void MakeShortAlias83(std::string_view utf8Name, std::uint32_t collisionSeq,
                                 std::array<std::uint8_t, 11U>& outName83) noexcept;
    static void EncodeLfnEntry(std::uint8_t orderByte, std::uint8_t checksum,
                               std::span<const std::uint16_t> chars, std::size_t startIdx,
                               std::span<std::uint8_t, 32U> outRaw) noexcept;

    hardware::abstract::IBlockStorageDevice* m_device{nullptr};
    bool m_mounted{false};
    std::uint32_t m_mountedGeneration{0U};
    Fat32BpbInfo m_bpb{};
    std::array<OpenHandle, kMaxOpenHandles> m_handles{};
    std::uint64_t m_nextHandleId{1ULL};
    std::array<std::uint8_t, kSectorBytes> m_sectorBuf{};
};

} // namespace gbx::kernel::virtual_file_system
