/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Microkernel Virtual File System (World0)
 * Module: GbxKernelVfs
 * File:   LittleFsVolume.hpp
 *
 * Crash-safe wear-leveling NOR flash filesystem with dual A/B CRC32 metadata.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/BlockStorageDevice.hpp"
#include "gbx/Kernel/VirtualFileSystem/MountTable.hpp"

namespace gbx::kernel::virtual_file_system
{

// Compact wear-leveling crash-safe NOR flash filesystem (LittleFS-style A/B superblock ping-pong
// + copy-on-write data blocks + CRC32 metadata/data integrity + coldest-block wear-leveling).
class LittleFsVolume final : public IVfsMountBackend
{
public:
    static constexpr std::uint32_t kBlockSizeBytes = 4096U;
    static constexpr std::uint32_t kMinBlocks = 8U;
    static constexpr std::uint32_t kMaxBlocks = 512U;
    static constexpr std::size_t kMaxEntries = 44U;
    static constexpr std::size_t kMaxBlocksPerFile = 6U;
    static constexpr std::size_t kMaxFileBytes = kMaxBlocksPerFile * kBlockSizeBytes;
    static constexpr std::size_t kMaxPathBytes = 40U;
    static constexpr std::size_t kMaxOpenHandles = 8U;
    static constexpr std::uint16_t kInvalidBlock = 0xFFFFU;

    struct FileRecord
    {
        bool used{false};
        GbxNodeType nodeType{GBX_NODE_REGULAR_FILE};
        std::uint8_t blockCount{0U};
        std::uint8_t pathLen{0U};
        std::uint32_t sizeBytes{0U};
        std::uint32_t dataCrc32{0U};
        std::array<std::uint16_t, kMaxBlocksPerFile> blocks{};
        std::array<char, kMaxPathBytes> path{};

        [[nodiscard]] std::string_view PathView() const noexcept
        {
            return std::string_view{path.data(), pathLen};
        }
    };

    struct WearTelemetry
    {
        std::uint8_t activeSuperblockSlot{0U};
        std::uint64_t committedRevision{0ULL};
        std::uint16_t minDataEraseCount{0U};
        std::uint16_t maxDataEraseCount{0U};
        std::uint32_t totalEraseCount{0U};
        std::uint32_t usedDataBlocks{0U};
        std::uint32_t freeDataBlocks{0U};
    };

    LittleFsVolume() noexcept = default;
    LittleFsVolume(const LittleFsVolume&) = delete;
    LittleFsVolume& operator=(const LittleFsVolume&) = delete;

    [[nodiscard]] foundation::Status
    Format(hardware::abstract::IBlockStorageDevice& flashDevice) noexcept;

    [[nodiscard]] foundation::Status
    Mount(hardware::abstract::IBlockStorageDevice& flashDevice) noexcept;

    [[nodiscard]] foundation::Status
    FormatIfErased(hardware::abstract::IBlockStorageDevice& device) noexcept;
    void Unmount() noexcept;

    [[nodiscard]] bool IsMounted() const noexcept { return m_mounted; }
    [[nodiscard]] WearTelemetry Telemetry() const noexcept;
    [[nodiscard]] std::size_t UsedEntryCount() const noexcept;
    std::size_t ReapStaleEntries() noexcept;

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
    [[nodiscard]] foundation::Status LoadWriteBlock(const FileRecord& oldRec,
                                                    std::uint8_t b) noexcept;
    struct OpenHandle
    {
        bool active{false};
        std::uint64_t handleId{0ULL};
        std::size_t entryIndex{kMaxEntries};
        GbxOpenFlags flags{GBX_OPEN_NONE};
    };

    struct SuperblockImage
    {
        std::uint64_t revision{0ULL};
        std::uint32_t totalBlocks{0U};
        std::uint32_t totalErases{0U};
        std::array<FileRecord, kMaxEntries> entries{};
        std::array<std::uint16_t, kMaxBlocks> eraseCounts{};
    };

    [[nodiscard]] static bool NormalizeRelativePath(std::string_view raw,
                                                    std::array<char, kMaxPathBytes>& outBuf,
                                                    std::uint8_t& outLen) noexcept;
    [[nodiscard]] static bool IsDirectChild(std::string_view dirPath, std::string_view entryPath,
                                            std::string_view& outChildName) noexcept;

    [[nodiscard]] foundation::Status DecodeSuperblock(SuperblockImage& outImg) noexcept;
    [[nodiscard]] foundation::Status CommitSuperblock(const SuperblockImage& nextImg) noexcept;
    [[nodiscard]] foundation::Expected<std::uint16_t>
    AllocateColdestBlock(const SuperblockImage& currentImg,
                         const std::array<bool, kMaxBlocks>& reservedMask) const noexcept;
    void MarkUsedBlocks(const SuperblockImage& img,
                        std::array<bool, kMaxBlocks>& outMask) const noexcept;
    [[nodiscard]] std::size_t FindEntryIndex(const SuperblockImage& img,
                                             std::string_view path) const noexcept;
    [[nodiscard]] std::size_t FindFreeEntryIndex(const SuperblockImage& img) const noexcept;
    [[nodiscard]] OpenHandle* FindHandle(std::uint64_t handleId) noexcept;
    [[nodiscard]] foundation::Status VerifyFileDataCrc(const FileRecord& rec) noexcept;

    hardware::abstract::IBlockStorageDevice* m_device{nullptr};
    bool m_mounted{false};
    std::uint8_t m_activeSuperblock{0U};
    std::uint32_t m_totalBlocks{0U};
    SuperblockImage m_state{};
    std::array<OpenHandle, kMaxOpenHandles> m_handles{};
    std::uint64_t m_nextHandleId{1ULL};
    std::array<std::uint8_t, kBlockSizeBytes> m_sectorScratch{};
};

} // namespace gbx::kernel::virtual_file_system
