/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Microkernel Virtual File System (World0)
 * Module: GbxKernelVfs
 * File:   LittleFsFileIo.cpp
 *
 * Copy-on-write data block read/write operations for the LittleFS volume.
 */

#include "gbx/Kernel/VirtualFileSystem/LittleFsVolume.hpp"

#include <cstring>

#include "gbx/Foundation/Crc32.hpp"

namespace gbx::kernel::virtual_file_system
{
namespace
{

using foundation::Crc32;
using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;

} // namespace

Expected<std::uint64_t> LittleFsVolume::Open(std::string_view relativePath,
                                             GbxOpenFlags openFlags) noexcept
{
    if (!m_mounted)
    {
        return foundation::unexpected(Status{StatusCode::MediaRemoved});
    }
    std::array<char, kMaxPathBytes> normBuf{};
    std::uint8_t normLen = 0U;
    if (!NormalizeRelativePath(relativePath, normBuf, normLen) || normLen == 0U)
    {
        return foundation::unexpected(Status{StatusCode::InvalidArgument});
    }
    const std::string_view normPath{normBuf.data(), normLen};
    std::size_t idx = FindEntryIndex(m_state, normPath);
    if (idx < kMaxEntries)
    {
        if ((openFlags & (GBX_OPEN_CREATE | GBX_OPEN_EXCLUSIVE)) ==
            (GBX_OPEN_CREATE | GBX_OPEN_EXCLUSIVE))
        {
            return foundation::unexpected(Status{StatusCode::AlreadyExists});
        }
        if (m_state.entries[idx].nodeType == GBX_NODE_DIRECTORY &&
            (openFlags & GBX_OPEN_WRITE) != 0U)
        {
            return foundation::unexpected(Status{StatusCode::IsDirectory});
        }
        if ((openFlags & GBX_OPEN_TRUNCATE) != 0U)
        {
            SuperblockImage next = m_state;
            next.entries[idx].blockCount = 0U;
            next.entries[idx].sizeBytes = 0U;
            next.entries[idx].dataCrc32 = Crc32::Compute({});
            next.entries[idx].blocks.fill(kInvalidBlock);
            if (const Status comSt = CommitSuperblock(next); !comSt.is_ok())
            {
                return foundation::unexpected(comSt);
            }
        }
    }
    else
    {
        if ((openFlags & GBX_OPEN_CREATE) == 0U)
        {
            return foundation::unexpected(Status{StatusCode::NotFound});
        }
        idx = FindFreeEntryIndex(m_state);
        if (idx >= kMaxEntries)
        {
            return foundation::unexpected(Status{StatusCode::NoSpaceLeft});
        }
        SuperblockImage next = m_state;
        FileRecord& rec = next.entries[idx];
        rec = FileRecord{};
        rec.used = true;
        rec.nodeType = GBX_NODE_REGULAR_FILE;
        rec.pathLen = normLen;
        rec.path = normBuf;
        rec.dataCrc32 = Crc32::Compute({});
        rec.blocks.fill(kInvalidBlock);
        if (const Status comSt = CommitSuperblock(next); !comSt.is_ok())
        {
            return foundation::unexpected(comSt);
        }
    }
    for (OpenHandle& h : m_handles)
    {
        if (!h.active)
        {
            h = OpenHandle{true, m_nextHandleId++, idx, openFlags};
            return h.handleId;
        }
    }
    return foundation::unexpected(Status{StatusCode::HandleTableExhausted});
}

Status LittleFsVolume::Close(std::uint64_t backendHandle) noexcept
{
    OpenHandle* h = FindHandle(backendHandle);
    if (h == nullptr)
    {
        return StatusCode::InvalidHandle;
    }
    *h = OpenHandle{};
    return Status::ok();
}

Expected<std::size_t> LittleFsVolume::Read(std::uint64_t backendHandle, std::uint64_t offset,
                                           std::span<std::uint8_t> outBuffer) noexcept
{
    if (!m_mounted)
    {
        return foundation::unexpected(Status{StatusCode::MediaRemoved});
    }
    OpenHandle* h = FindHandle(backendHandle);
    if (h == nullptr || h->entryIndex >= kMaxEntries || !m_state.entries[h->entryIndex].used)
    {
        return foundation::unexpected(Status{StatusCode::InvalidHandle});
    }
    const FileRecord& rec = m_state.entries[h->entryIndex];
    if (rec.nodeType == GBX_NODE_DIRECTORY)
    {
        return foundation::unexpected(Status{StatusCode::IsDirectory});
    }
    if (offset >= rec.sizeBytes || outBuffer.empty())
    {
        return static_cast<std::size_t>(0U);
    }
    if (const Status crcSt = VerifyFileDataCrc(rec); !crcSt.is_ok())
    {
        return foundation::unexpected(crcSt);
    }
    const std::size_t avail = static_cast<std::size_t>(rec.sizeBytes - offset);
    const std::size_t toRead = (avail < outBuffer.size()) ? avail : outBuffer.size();
    std::size_t done = 0U;
    while (done < toRead)
    {
        const std::size_t curPos = static_cast<std::size_t>(offset) + done;
        const std::size_t blkIdx = curPos / kBlockSizeBytes;
        const std::size_t blkOff = curPos % kBlockSizeBytes;
        const std::size_t chunk = ((toRead - done) < (kBlockSizeBytes - blkOff))
                                      ? (toRead - done)
                                      : (kBlockSizeBytes - blkOff);
        if (blkIdx >= rec.blockCount || rec.blocks[blkIdx] >= m_totalBlocks)
        {
            return foundation::unexpected(Status{StatusCode::CheckpointCorrupt});
        }
        if (const Status rdSt = m_device->read_blocks(rec.blocks[blkIdx], 1U, m_sectorScratch);
            !rdSt.is_ok())
        {
            return foundation::unexpected(rdSt);
        }
        std::memcpy(outBuffer.data() + done, m_sectorScratch.data() + blkOff, chunk);
        done += chunk;
    }
    return done;
}

Expected<std::size_t> LittleFsVolume::Write(std::uint64_t backendHandle, std::uint64_t offset,
                                            std::span<const std::uint8_t> data) noexcept
{
    if (!m_mounted)
    {
        return foundation::unexpected(Status{StatusCode::MediaRemoved});
    }
    OpenHandle* h = FindHandle(backendHandle);
    if (h == nullptr || h->entryIndex >= kMaxEntries || !m_state.entries[h->entryIndex].used)
    {
        return foundation::unexpected(Status{StatusCode::InvalidHandle});
    }
    if (data.empty())
    {
        return static_cast<std::size_t>(0U);
    }
    if (offset > kMaxFileBytes || data.size() > (kMaxFileBytes - offset))
    {
        return foundation::unexpected(Status{StatusCode::NoSpaceLeft});
    }
    const FileRecord& oldRec = m_state.entries[h->entryIndex];
    if (const auto st = VerifyFileDataCrc(oldRec); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    const std::size_t newSize = ((offset + data.size()) > oldRec.sizeBytes)
                                    ? static_cast<std::size_t>(offset + data.size())
                                    : static_cast<std::size_t>(oldRec.sizeBytes);
    const std::uint8_t neededBlocks =
        static_cast<std::uint8_t>((newSize + kBlockSizeBytes - 1U) / kBlockSizeBytes);

    std::array<bool, kMaxBlocks> reserved{};
    MarkUsedBlocks(m_state, reserved);
    SuperblockImage next = m_state;
    FileRecord& newRec = next.entries[h->entryIndex];
    newRec.blocks.fill(kInvalidBlock);
    newRec.blockCount = neededBlocks;
    newRec.sizeBytes = static_cast<std::uint32_t>(newSize);

    std::uint32_t crcState = Crc32::kInitialSeed;
    for (std::uint8_t b = 0U; b < neededBlocks; ++b)
    {
        const auto allocRes = AllocateColdestBlock(next, reserved);
        if (!allocRes.has_value())
        {
            return foundation::unexpected(allocRes.error());
        }
        const std::uint16_t physBlk = allocRes.value();
        reserved[physBlk] = true;
        newRec.blocks[b] = physBlk;

        if (const auto st = LoadWriteBlock(oldRec, b); !st.is_ok())
        {
            return foundation::unexpected(st);
        }
        const std::size_t blkStart = static_cast<std::size_t>(b) * kBlockSizeBytes;
        const std::size_t offSz = static_cast<std::size_t>(offset);
        const std::size_t ovStart = (blkStart > offSz) ? blkStart : offSz;
        const std::size_t ovEnd = ((blkStart + kBlockSizeBytes) < (offSz + data.size()))
                                      ? (blkStart + kBlockSizeBytes)
                                      : (offSz + data.size());
        if (ovStart < ovEnd)
        {
            std::memcpy(m_sectorScratch.data() + (ovStart - blkStart),
                        data.data() + (ovStart - offSz), ovEnd - ovStart);
        }
        const std::size_t validBytes =
            ((newSize - blkStart) > kBlockSizeBytes) ? kBlockSizeBytes : (newSize - blkStart);
        crcState = Crc32::Update(crcState,
                                 std::span<const std::uint8_t>{m_sectorScratch.data(), validBytes});
        if (const Status wrSt = m_device->write_blocks(physBlk, 1U, m_sectorScratch); !wrSt.is_ok())
        {
            return foundation::unexpected(wrSt);
        }
        next.eraseCounts[physBlk] += (next.eraseCounts[physBlk] < 0xFFFFU) ? 1U : 0U;
        ++next.totalErases;
    }
    newRec.dataCrc32 = Crc32::Finalize(crcState);
    const Status comSt = CommitSuperblock(next);
    return comSt.is_ok() ? Expected<std::size_t>{data.size()}
                         : Expected<std::size_t>{foundation::unexpected(comSt)};
}

std::size_t LittleFsVolume::UsedEntryCount() const noexcept
{
    std::size_t count = 0U;
    for (const FileRecord& rec : m_state.entries)
    {
        count += rec.used ? 1U : 0U;
    }
    return count;
}

std::size_t LittleFsVolume::ReapStaleEntries() noexcept
{
    if (!m_mounted)
    {
        return 0U;
    }
    SuperblockImage next = m_state;
    std::size_t removed = 0U;
    std::size_t crashCount = 0U;
    for (FileRecord& rec : next.entries)
    {
        if (!rec.used)
        {
            continue;
        }
        const std::string_view p = rec.PathView();
        const bool isTemp = (p.find(".tmp_") != std::string_view::npos);
        const bool isCrash = (rec.nodeType == GBX_NODE_REGULAR_FILE) && p.starts_with("crash/");
        if (isTemp || (isCrash && crashCount >= 4U))
        {
            rec = FileRecord{};
            ++removed;
            continue;
        }
        if (isCrash)
        {
            ++crashCount;
        }
    }
    if (removed > 0U && !CommitSuperblock(next).is_ok())
    {
        return 0U;
    }
    return removed;
}

LittleFsVolume::OpenHandle* LittleFsVolume::FindHandle(std::uint64_t handleId) noexcept
{
    for (OpenHandle& h : m_handles)
    {
        if (h.active && h.handleId == handleId)
        {
            return &h;
        }
    }
    return nullptr;
}

Status LittleFsVolume::VerifyFileDataCrc(const FileRecord& rec) noexcept
{
    std::uint32_t crcState = Crc32::kInitialSeed;
    std::size_t rem = rec.sizeBytes;
    for (std::uint8_t b = 0U; b < rec.blockCount && rem > 0U; ++b)
    {
        if (rec.blocks[b] < 2U || rec.blocks[b] >= m_totalBlocks)
        {
            return StatusCode::CheckpointCorrupt;
        }
        if (const Status rdSt = m_device->read_blocks(rec.blocks[b], 1U, m_sectorScratch);
            !rdSt.is_ok())
        {
            return rdSt;
        }
        const std::size_t chunk = (rem > kBlockSizeBytes) ? kBlockSizeBytes : rem;
        crcState =
            Crc32::Update(crcState, std::span<const std::uint8_t>{m_sectorScratch.data(), chunk});
        rem -= chunk;
    }
    return (rem == 0U && Crc32::Finalize(crcState) == rec.dataCrc32)
               ? Status::ok()
               : Status{StatusCode::ChecksumMismatch};
}

Status LittleFsVolume::LoadWriteBlock(const FileRecord& oldRec, std::uint8_t b) noexcept
{
    m_sectorScratch.fill(0U);
    if (b < oldRec.blockCount)
    {
        if (const auto st = m_device->read_blocks(oldRec.blocks[b], 1U, m_sectorScratch);
            !st.is_ok())
        {
            return st;
        }
    }
    return Status::ok();
}

} // namespace gbx::kernel::virtual_file_system
