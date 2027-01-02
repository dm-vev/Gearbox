/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Microkernel Virtual File System (World0)
 * Module: GbxKernelVfs
 * File:   Fat32FileIo.cpp
 *
 * FAT32 file handle read, write, truncation, and cluster chain management.
 */

#include "gbx/Kernel/VirtualFileSystem/Fat32FileSystem.hpp"

#include <cstring>

namespace gbx::kernel::virtual_file_system
{
namespace
{

using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;

} // namespace

Expected<std::size_t> Fat32FileSystem::Read(std::uint64_t backendHandle, std::uint64_t offset,
                                            std::span<std::uint8_t> outBuffer) noexcept
{
    if (const Status st = CheckMediaFenced(); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    OpenHandle* h = FindHandle(backendHandle);
    if (h == nullptr)
    {
        return foundation::unexpected(Status{StatusCode::InvalidHandle});
    }
    if ((h->entry.attributes & kAttrDirectory) != 0U)
    {
        return foundation::unexpected(Status{StatusCode::IsDirectory});
    }
    if (offset >= h->entry.fileSize || outBuffer.empty() || h->entry.firstCluster < 2U)
    {
        return static_cast<std::size_t>(0U);
    }
    const std::size_t avail = static_cast<std::size_t>(h->entry.fileSize - offset);
    const std::size_t toRead = (avail < outBuffer.size()) ? avail : outBuffer.size();
    const std::uint32_t clusBytes = ClusterBytes();
    std::uint32_t curClus = h->entry.firstCluster;
    for (std::uint32_t i = 0U; i < static_cast<std::uint32_t>(offset / clusBytes); ++i)
    {
        const auto nxt = ReadFatEntry(curClus);
        if (!nxt)
        {
            return foundation::unexpected(nxt.error());
        }
        if (nxt.value() >= kFatEocMin || nxt.value() < 2U ||
            nxt.value() >= m_bpb.totalClusters + 2U)
        {
            return foundation::unexpected(Status{StatusCode::InputOutputError});
        }
        curClus = nxt.value();
    }

    std::size_t done = 0U;
    std::uint32_t inClusOff = static_cast<std::uint32_t>(offset % clusBytes);
    while (done < toRead)
    {
        const std::uint32_t secOff = inClusOff % kSectorBytes;
        const std::size_t chunk =
            ((toRead - done) < (kSectorBytes - secOff)) ? (toRead - done) : (kSectorBytes - secOff);
        const std::uint32_t physSec = ClusterToSector(curClus) + (inClusOff / kSectorBytes);
        if (const Status rdSt = m_device->read_blocks(physSec, 1U, m_sectorBuf); !rdSt.is_ok())
        {
            return foundation::unexpected(rdSt);
        }
        std::memcpy(outBuffer.data() + done, m_sectorBuf.data() + secOff, chunk);
        done += chunk;
        inClusOff += static_cast<std::uint32_t>(chunk);
        if (inClusOff >= clusBytes && done < toRead)
        {
            inClusOff = 0U;
            const auto nxt = ReadFatEntry(curClus);
            if (!nxt)
            {
                return foundation::unexpected(nxt.error());
            }
            if (nxt.value() >= kFatEocMin || nxt.value() < 2U ||
                nxt.value() >= m_bpb.totalClusters + 2U)
            {
                return foundation::unexpected(Status{StatusCode::InputOutputError});
            }
            curClus = nxt.value();
        }
    }
    return done;
}

Expected<std::size_t> Fat32FileSystem::Write(std::uint64_t backendHandle, std::uint64_t offset,
                                             std::span<const std::uint8_t> data) noexcept
{
    if (const Status st = CheckMediaFenced(); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (m_device->is_write_protected())
    {
        return foundation::unexpected(Status{StatusCode::ReadOnlyFileSystem});
    }
    OpenHandle* h = FindHandle(backendHandle);
    if (h == nullptr)
    {
        return foundation::unexpected(Status{StatusCode::InvalidHandle});
    }
    if (data.empty())
    {
        return static_cast<std::size_t>(0U);
    }
    if (h->entry.firstCluster < 2U)
    {
        const auto clus = AllocateCluster(true);
        if (!clus.has_value())
        {
            return foundation::unexpected(clus.error());
        }
        h->entry.firstCluster = clus.value();
    }

    const std::uint32_t clusBytes = ClusterBytes();
    std::uint32_t curClus = h->entry.firstCluster;
    for (std::uint32_t i = 0U; i < static_cast<std::uint32_t>(offset / clusBytes); ++i)
    {
        const auto nxt = AdvanceOrAllocCluster(curClus);
        if (!nxt.has_value())
        {
            return foundation::unexpected(nxt.error());
        }
        curClus = nxt.value();
    }

    std::size_t done = 0U;
    std::uint32_t inClusOff = static_cast<std::uint32_t>(offset % clusBytes);
    while (done < data.size())
    {
        const std::uint32_t secOff = inClusOff % kSectorBytes;
        const std::size_t chunk = ((data.size() - done) < (kSectorBytes - secOff))
                                      ? (data.size() - done)
                                      : (kSectorBytes - secOff);
        const std::uint32_t physSec = ClusterToSector(curClus) + (inClusOff / kSectorBytes);
        if ((secOff != 0U || chunk < kSectorBytes) &&
            !m_device->read_blocks(physSec, 1U, m_sectorBuf).is_ok())
        {
            return foundation::unexpected(Status{StatusCode::InputOutputError});
        }
        std::memcpy(m_sectorBuf.data() + secOff, data.data() + done, chunk);
        if (const Status wrSt = m_device->write_blocks(physSec, 1U, m_sectorBuf); !wrSt.is_ok())
        {
            return foundation::unexpected(wrSt);
        }
        done += chunk;
        inClusOff += static_cast<std::uint32_t>(chunk);
        if (inClusOff >= clusBytes && done < data.size())
        {
            inClusOff = 0U;
            const auto nxt = AdvanceOrAllocCluster(curClus);
            if (!nxt.has_value())
            {
                return foundation::unexpected(nxt.error());
            }
            curClus = nxt.value();
        }
    }
    if ((offset + data.size()) > h->entry.fileSize)
    {
        h->entry.fileSize = static_cast<std::uint32_t>(offset + data.size());
    }
    const Status upSt = UpdateShortEntry(h->entry);
    return upSt.is_ok() ? Expected<std::size_t>{data.size()}
                        : Expected<std::size_t>{foundation::unexpected(upSt)};
}

Status Fat32FileSystem::FreeClusterChain(std::uint32_t startCluster) noexcept
{
    std::uint32_t cur = startCluster;
    for (std::uint32_t g = 0U;
         g < m_bpb.totalClusters && cur >= 2U && cur < m_bpb.totalClusters + 2U; ++g)
    {
        const auto nextRes = ReadFatEntry(cur);
        if (!nextRes.has_value())
        {
            return nextRes.error();
        }
        if (const Status wrSt = WriteFatEntry(cur, 0U); !wrSt.is_ok())
        {
            return wrSt;
        }
        m_bpb.freeClusterCount += (m_bpb.freeClusterCount < m_bpb.totalClusters) ? 1U : 0U;
        if (nextRes.value() >= kFatEocMin || nextRes.value() < 2U)
        {
            break;
        }
        cur = nextRes.value();
    }
    return Status::ok();
}

Status Fat32FileSystem::ZeroCluster(std::uint32_t cluster) noexcept
{
    m_sectorBuf.fill(0U);
    const std::uint32_t baseSector = ClusterToSector(cluster);
    for (std::uint32_t s = 0U; s < m_bpb.sectorsPerCluster; ++s)
    {
        if (const Status st = m_device->write_blocks(baseSector + s, 1U, m_sectorBuf); !st.is_ok())
        {
            return st;
        }
    }
    return Status::ok();
}

Status Fat32FileSystem::Sync(std::uint64_t backendHandle) noexcept
{
    return (FindHandle(backendHandle) == nullptr) ? Status{StatusCode::InvalidHandle}
                                                  : SyncVolume();
}

Status Fat32FileSystem::SyncVolume() noexcept
{
    if (const Status st = CheckMediaFenced(); !st.is_ok())
    {
        return st;
    }
    if (!m_device->is_write_protected())
    {
        if (const Status fsSt = WriteFsInfo(); !fsSt.is_ok())
        {
            return fsSt;
        }
    }
    return m_device->flush();
}

Expected<VfsVolumeStats> Fat32FileSystem::StatFs() noexcept
{
    if (const Status st = CheckMediaFenced(); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    const std::uint64_t clusBytes = ClusterBytes();
    return VfsVolumeStats{static_cast<std::uint64_t>(m_bpb.totalClusters) * clusBytes,
                          static_cast<std::uint64_t>(m_bpb.freeClusterCount) * clusBytes,
                          static_cast<std::uint32_t>(clusBytes), m_mountedGeneration};
}

Fat32FileSystem::OpenHandle* Fat32FileSystem::FindHandle(std::uint64_t handleId) noexcept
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

} // namespace gbx::kernel::virtual_file_system
