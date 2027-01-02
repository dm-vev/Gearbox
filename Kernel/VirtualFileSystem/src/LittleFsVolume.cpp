/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Microkernel Virtual File System (World0)
 * Module: GbxKernelVfs
 * File:   LittleFsVolume.cpp
 *
 * IVfsMountBackend realization for the internal flash LittleFS volume.
 */

#include "gbx/Kernel/VirtualFileSystem/LittleFsVolume.hpp"

#include <cstring>

namespace gbx::kernel::virtual_file_system
{
namespace
{

using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;

} // namespace

Status LittleFsVolume::Mount(hardware::abstract::IBlockStorageDevice& flashDevice) noexcept
{
    const auto geom = flashDevice.geometry();
    if (geom.block_size_bytes != kBlockSizeBytes || geom.total_blocks < kMinBlocks)
    {
        return StatusCode::InvalidArgument;
    }
    Unmount();
    m_totalBlocks = static_cast<std::uint32_t>(
        (geom.total_blocks > kMaxBlocks) ? kMaxBlocks : geom.total_blocks);
    bool valid = false;
    SuperblockImage candidate{};
    for (std::uint8_t slot = 0U; slot < 2U; ++slot)
    {
        // A transport failure can hide the newest valid checkpoint.
        if (const auto st = flashDevice.read_blocks(slot, 1U, m_sectorScratch); !st.is_ok())
        {
            return st;
        }
        if (DecodeSuperblock(candidate).is_ok() &&
            (!valid || candidate.revision > m_state.revision))
        {
            m_state = candidate;
            m_activeSuperblock = slot;
            valid = true;
        }
    }
    if (!valid)
    {
        return StatusCode::CheckpointCorrupt;
    }
    m_device = &flashDevice;
    m_mounted = true;
    return Status::ok();
}

void LittleFsVolume::Unmount() noexcept
{
    m_handles.fill(OpenHandle{});
    m_mounted = false;
    m_device = nullptr;
}

LittleFsVolume::WearTelemetry LittleFsVolume::Telemetry() const noexcept
{
    WearTelemetry out{};
    if (!m_mounted)
    {
        return out;
    }
    std::array<bool, kMaxBlocks> usedMask{};
    MarkUsedBlocks(m_state, usedMask);
    out.activeSuperblockSlot = m_activeSuperblock;
    out.committedRevision = m_state.revision;
    out.totalEraseCount = m_state.totalErases;
    out.minDataEraseCount = 0xFFFFU;
    for (std::uint32_t b = 2U; b < m_totalBlocks; ++b)
    {
        const std::uint16_t ec = m_state.eraseCounts[b];
        out.minDataEraseCount = (ec < out.minDataEraseCount) ? ec : out.minDataEraseCount;
        out.maxDataEraseCount = (ec > out.maxDataEraseCount) ? ec : out.maxDataEraseCount;
        out.usedDataBlocks += usedMask[b] ? 1U : 0U;
        out.freeDataBlocks += usedMask[b] ? 0U : 1U;
    }
    return out;
}

Expected<VfsStatInfo> LittleFsVolume::Stat(std::string_view relativePath) noexcept
{
    if (!m_mounted)
    {
        return foundation::unexpected(Status{StatusCode::MediaRemoved});
    }
    std::array<char, kMaxPathBytes> normBuf{};
    std::uint8_t normLen = 0U;
    if (!NormalizeRelativePath(relativePath, normBuf, normLen))
    {
        return foundation::unexpected(Status{StatusCode::PathTooLong});
    }
    if (normLen == 0U)
    {
        return VfsStatInfo{GBX_NODE_DIRECTORY, 0ULL, GBX_PERM_DEFAULT_DIRECTORY, 0U};
    }
    const std::size_t idx = FindEntryIndex(m_state, std::string_view{normBuf.data(), normLen});
    if (idx >= kMaxEntries)
    {
        return foundation::unexpected(Status{StatusCode::NotFound});
    }
    const FileRecord& rec = m_state.entries[idx];
    const GbxNodePermissions perm =
        (rec.nodeType == GBX_NODE_DIRECTORY) ? GBX_PERM_DEFAULT_DIRECTORY : GBX_PERM_DEFAULT_FILE;
    return VfsStatInfo{rec.nodeType, rec.sizeBytes, perm, 0U};
}

Status LittleFsVolume::Unlink(std::string_view relativePath) noexcept
{
    if (!m_mounted)
    {
        return StatusCode::MediaRemoved;
    }
    std::array<char, kMaxPathBytes> normBuf{};
    std::uint8_t normLen = 0U;
    if (!NormalizeRelativePath(relativePath, normBuf, normLen) || normLen == 0U)
    {
        return StatusCode::InvalidArgument;
    }
    const std::size_t idx = FindEntryIndex(m_state, std::string_view{normBuf.data(), normLen});
    if (idx >= kMaxEntries)
    {
        return StatusCode::NotFound;
    }
    SuperblockImage next = m_state;
    next.entries[idx] = FileRecord{};
    return CommitSuperblock(next);
}

Status LittleFsVolume::Mkdir(std::string_view relativePath) noexcept
{
    if (!m_mounted)
    {
        return StatusCode::MediaRemoved;
    }
    std::array<char, kMaxPathBytes> normBuf{};
    std::uint8_t normLen = 0U;
    if (!NormalizeRelativePath(relativePath, normBuf, normLen) || normLen == 0U)
    {
        return StatusCode::InvalidArgument;
    }
    const std::string_view normPath{normBuf.data(), normLen};
    const std::size_t existing = FindEntryIndex(m_state, normPath);
    if (existing < kMaxEntries)
    {
        return (m_state.entries[existing].nodeType == GBX_NODE_DIRECTORY)
                   ? Status::ok()
                   : Status{StatusCode::AlreadyExists};
    }
    const std::size_t freeIdx = FindFreeEntryIndex(m_state);
    if (freeIdx >= kMaxEntries)
    {
        return StatusCode::NoSpaceLeft;
    }
    SuperblockImage next = m_state;
    FileRecord& rec = next.entries[freeIdx];
    rec = FileRecord{};
    rec.used = true;
    rec.nodeType = GBX_NODE_DIRECTORY;
    rec.pathLen = normLen;
    rec.path = normBuf;
    rec.blocks.fill(kInvalidBlock);
    return CommitSuperblock(next);
}

Status LittleFsVolume::Rename(std::string_view oldRelativePath,
                              std::string_view newRelativePath) noexcept
{
    if (!m_mounted)
    {
        return StatusCode::MediaRemoved;
    }
    std::array<char, kMaxPathBytes> oldBuf{};
    std::array<char, kMaxPathBytes> newBuf{};
    std::uint8_t oldLen = 0U;
    std::uint8_t newLen = 0U;
    if (!NormalizeRelativePath(oldRelativePath, oldBuf, oldLen) ||
        !NormalizeRelativePath(newRelativePath, newBuf, newLen) || oldLen == 0U || newLen == 0U)
    {
        return StatusCode::InvalidArgument;
    }
    const std::string_view oldView{oldBuf.data(), oldLen};
    const std::string_view newView{newBuf.data(), newLen};
    const std::size_t srcIdx = FindEntryIndex(m_state, oldView);
    if (srcIdx >= kMaxEntries)
    {
        return StatusCode::NotFound;
    }
    if (oldView == newView)
    {
        return Status::ok();
    }
    SuperblockImage next = m_state;
    const std::size_t dstIdx = FindEntryIndex(next, newView);
    if (dstIdx < kMaxEntries)
    {
        if (next.entries[dstIdx].nodeType == GBX_NODE_DIRECTORY)
        {
            return StatusCode::IsDirectory;
        }
        next.entries[dstIdx] = FileRecord{};
    }
    next.entries[srcIdx].path = newBuf;
    next.entries[srcIdx].pathLen = newLen;
    return CommitSuperblock(next);
}

Expected<bool> LittleFsVolume::ReadDir(std::string_view relativePath, std::uint64_t cookie,
                                       GbxDirectoryEntry& outEntry) noexcept
{
    if (!m_mounted)
    {
        return foundation::unexpected(Status{StatusCode::MediaRemoved});
    }
    std::array<char, kMaxPathBytes> dirBuf{};
    std::uint8_t dirLen = 0U;
    if (!NormalizeRelativePath(relativePath, dirBuf, dirLen))
    {
        return foundation::unexpected(Status{StatusCode::PathTooLong});
    }
    const std::string_view dirView{dirBuf.data(), dirLen};
    for (std::size_t i = static_cast<std::size_t>(cookie); i < kMaxEntries; ++i)
    {
        const FileRecord& rec = m_state.entries[i];
        std::string_view childName{};
        if (!rec.used || !IsDirectChild(dirView, rec.PathView(), childName))
        {
            continue;
        }
        outEntry = GbxDirectoryEntry{};
        outEntry.struct_size = sizeof(GbxDirectoryEntry);
        outEntry.node_id = i + 1U;
        outEntry.next_cookie = i + 1U;
        outEntry.size_bytes = rec.sizeBytes;
        outEntry.type = rec.nodeType;
        const std::size_t copyLen = (childName.size() < (GBX_VFS_MAX_NAME_BYTES - 1U))
                                        ? childName.size()
                                        : (GBX_VFS_MAX_NAME_BYTES - 1U);
        std::memcpy(outEntry.name, childName.data(), copyLen);
        outEntry.name[copyLen] = '\0';
        outEntry.name_length = static_cast<std::uint16_t>(copyLen);
        return true;
    }
    return false;
}

Status LittleFsVolume::Sync(std::uint64_t backendHandle) noexcept
{
    return (FindHandle(backendHandle) == nullptr) ? Status{StatusCode::InvalidHandle}
                                                  : SyncVolume();
}

Status LittleFsVolume::SyncVolume() noexcept
{
    return (m_mounted && m_device != nullptr) ? m_device->flush()
                                              : Status{StatusCode::MediaRemoved};
}

Expected<VfsVolumeStats> LittleFsVolume::StatFs() noexcept
{
    if (!m_mounted)
    {
        return foundation::unexpected(Status{StatusCode::MediaRemoved});
    }
    const WearTelemetry tel = Telemetry();
    const std::uint64_t dataBlocks = (m_totalBlocks > 2U) ? (m_totalBlocks - 2U) : 0ULL;
    return VfsVolumeStats{dataBlocks * kBlockSizeBytes,
                          static_cast<std::uint64_t>(tel.freeDataBlocks) * kBlockSizeBytes,
                          kBlockSizeBytes, m_device->media_generation()};
}

void LittleFsVolume::MarkUsedBlocks(const SuperblockImage& img,
                                    std::array<bool, kMaxBlocks>& outMask) const noexcept
{
    outMask.fill(false);
    outMask[0] = true;
    outMask[1] = true;
    for (const FileRecord& rec : img.entries)
    {
        for (std::uint8_t i = 0U; rec.used && i < rec.blockCount && i < kMaxBlocksPerFile; ++i)
        {
            if (rec.blocks[i] < m_totalBlocks)
            {
                outMask[rec.blocks[i]] = true;
            }
        }
    }
}

Expected<std::uint16_t> LittleFsVolume::AllocateColdestBlock(
    const SuperblockImage& currentImg,
    const std::array<bool, kMaxBlocks>& reservedMask) const noexcept
{
    std::uint16_t bestBlock = kInvalidBlock;
    std::uint16_t minErase = 0xFFFFU;
    for (std::uint32_t b = 2U; b < m_totalBlocks; ++b)
    {
        if (!reservedMask[b] &&
            (bestBlock == kInvalidBlock || currentImg.eraseCounts[b] < minErase))
        {
            bestBlock = static_cast<std::uint16_t>(b);
            minErase = currentImg.eraseCounts[b];
        }
    }
    return (bestBlock != kInvalidBlock)
               ? Expected<std::uint16_t>{bestBlock}
               : Expected<std::uint16_t>{foundation::unexpected(Status{StatusCode::NoSpaceLeft})};
}

std::size_t LittleFsVolume::FindEntryIndex(const SuperblockImage& img,
                                           std::string_view path) const noexcept
{
    for (std::size_t i = 0U; i < kMaxEntries; ++i)
    {
        if (img.entries[i].used && img.entries[i].PathView() == path)
        {
            return i;
        }
    }
    return kMaxEntries;
}

std::size_t LittleFsVolume::FindFreeEntryIndex(const SuperblockImage& img) const noexcept
{
    for (std::size_t i = 0U; i < kMaxEntries; ++i)
    {
        if (!img.entries[i].used)
        {
            return i;
        }
    }
    return kMaxEntries;
}

} // namespace gbx::kernel::virtual_file_system
