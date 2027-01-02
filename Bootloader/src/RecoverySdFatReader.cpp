/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   RecoverySdFatReader.cpp
 *
 * Implementation of compact read-only FAT32 volume mounting, 8.3 + Long File
 * Name (LFN `0x0F` with short-name checksum verification) directory traversal,
 * and sequential cluster-chain streaming for `/sd/update/gearbox_ota.bin`.
 */

#include "gbx/Bootloader/RecoverySdFatReader.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::bootloader
{
RecoverySdFatReader::RecoverySdFatReader(IMassStorageBlockDevice& device,
                                         std::span<u8, kMscSectorBytes> sectorBuffer) noexcept
    : m_dev(device)
    , m_buf(sectorBuffer)
{
}

foundation::Status RecoverySdFatReader::Mount() noexcept
{
    m_mounted = false;
    if (!m_dev.IsReady())
    {
        return foundation::StatusCode::NotFound;
    }
    if (!m_dev.ReadSectors(0U, 1U, m_buf.data()).is_ok())
    {
        return foundation::StatusCode::InputOutputError;
    }
    if (m_buf[510] != 0x55U || m_buf[511] != 0xAAU)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    u32 bpbLba = 0U;
    u32 capacity = m_dev.SectorCount();
    if (foundation::read_little_endian_u16(m_buf.data() + 11U) != kMscSectorBytes)
    {
        const u8 partType = m_buf[446U + 4U];
        if (partType != 0x0BU && partType != 0x0CU)
        {
            return foundation::StatusCode::MalformedPayload;
        }
        bpbLba = foundation::read_little_endian_u32(m_buf.data() + 446U + 8U);
        const u32 sectors = foundation::read_little_endian_u32(m_buf.data() + 458U);
        if (!bpbLba || bpbLba >= capacity || !sectors || sectors > capacity - bpbLba)
            return foundation::StatusCode::MalformedPayload;
        capacity = sectors;
        if (!m_dev.ReadSectors(bpbLba, 1U, m_buf.data()).is_ok())
        {
            return foundation::StatusCode::InputOutputError;
        }
    }
    const u16 bytesPerSec = foundation::read_little_endian_u16(m_buf.data() + 11U);
    const u8 spc = m_buf[13U];
    const u16 reserved = foundation::read_little_endian_u16(m_buf.data() + 14U);
    const u8 numFats = m_buf[16U];
    const u32 fatSz32 = foundation::read_little_endian_u32(m_buf.data() + 36U);
    const u32 rootClus = foundation::read_little_endian_u32(m_buf.data() + 44U);
    const u32 total = foundation::read_little_endian_u32(m_buf.data() + 32U);
    const u64 data = static_cast<u64>(reserved) + static_cast<u64>(numFats) * fatSz32;
    if (m_buf[510] != 0x55 || m_buf[511] != 0xAA || bytesPerSec != kMscSectorBytes || !spc ||
        (spc & (spc - 1U)) != 0 || !reserved || !numFats || !fatSz32 || total > capacity ||
        data >= total || rootClus < 2U)
        return foundation::StatusCode::MalformedPayload;
    const u64 end = 2U + (total - data) / spc;
    if (end > 0x0FFFFFF0U || end > static_cast<u64>(fatSz32) * (kMscSectorBytes / 4U) ||
        rootClus >= end)
        return foundation::StatusCode::MalformedPayload;
    m_clusterEnd = static_cast<u32>(end);
    m_sectorsPerCluster = spc;
    m_fatStartLba = bpbLba + reserved;
    m_dataStartLba = bpbLba + static_cast<u32>(data);
    m_rootCluster = rootClus;
    m_mounted = true;
    return foundation::Status::ok();
}

u32 RecoverySdFatReader::ClusterToLba(u32 cluster) const noexcept
{
    return m_dataStartLba + ((cluster - 2U) * m_sectorsPerCluster);
}

u32 RecoverySdFatReader::NextCluster(u32 cluster) noexcept
{
    const u32 fatOffset = cluster * 4U;
    const u32 fatSector = m_fatStartLba + (fatOffset / kMscSectorBytes);
    if (!m_dev.ReadSectors(fatSector, 1U, m_buf.data()).is_ok())
    {
        return 0U;
    }
    return foundation::read_little_endian_u32(m_buf.data() + (fatOffset % kMscSectorBytes)) &
           0x0FFFFFFFU;
}

foundation::Status RecoverySdFatReader::OpenFile(std::string_view path,
                                                 FileHandle& outFile) noexcept
{
    outFile = {};
    if (!m_mounted || path.empty())
    {
        return foundation::StatusCode::InvalidState;
    }
    if (path.starts_with("/sd/"))
    {
        path.remove_prefix(4U);
    }
    else if (path.starts_with("/"))
    {
        path.remove_prefix(1U);
    }
    u32 curCluster = m_rootCluster;
    u32 fileSize = 0U;
    while (!path.empty())
    {
        const usize slash = path.find('/');
        const bool isLast = (slash == std::string_view::npos);
        const std::string_view part = isLast ? path : path.substr(0U, slash);
        path = isLast ? std::string_view{} : path.substr(slash + 1U);
        if (part.empty())
        {
            continue;
        }
        u32 nextCluster = 0U;
        if (!FindEntryInDir(curCluster, part, !isLast, nextCluster, fileSize))
        {
            return foundation::StatusCode::NotFound;
        }
        curCluster = nextCluster;
    }
    if (fileSize == 0 ||
        fileSize > static_cast<u64>(m_clusterEnd - 2U) * m_sectorsPerCluster * kMscSectorBytes)
        return foundation::StatusCode::MalformedPayload;
    outFile = {curCluster, curCluster, fileSize, 0U, 0U, 0U, true};
    return foundation::Status::ok();
}

usize RecoverySdFatReader::ReadFile(FileHandle& file, u8* dst, usize maxBytes) noexcept
{
    if (!m_mounted || !file.valid || dst == nullptr || maxBytes == 0U ||
        file.sectorInCluster >= m_sectorsPerCluster || file.offsetInSector >= kMscSectorBytes)
    {
        return 0U;
    }
    usize copied = 0U;
    while (copied < maxBytes && file.bytesRead < file.fileSizeBytes && file.currentCluster >= 2U &&
           file.currentCluster < m_clusterEnd)
    {
        if (!m_dev
                 .ReadSectors(ClusterToLba(file.currentCluster) + file.sectorInCluster, 1U,
                              m_buf.data())
                 .is_ok())
        {
            file.valid = false;
            return 0;
        }
        const usize remFile = static_cast<usize>(file.fileSizeBytes - file.bytesRead);
        const usize remSec = static_cast<usize>(kMscSectorBytes - file.offsetInSector);
        usize step = (maxBytes - copied < remSec) ? (maxBytes - copied) : remSec;
        if (step > remFile)
        {
            step = remFile;
        }
        std::memcpy(dst + copied, m_buf.data() + file.offsetInSector, step);
        copied += step;
        file.bytesRead += static_cast<u32>(step);
        file.offsetInSector += static_cast<u32>(step);
        if (file.bytesRead == file.fileSizeBytes)
        {
            // A chain still pointing at data after the declared end may be cyclic.
            if (NextCluster(file.currentCluster) < kEocThreshold)
            {
                file.valid = false;
                return 0;
            }
            break;
        }
        if (file.offsetInSector >= kMscSectorBytes)
        {
            file.offsetInSector = 0U;
            if (++file.sectorInCluster >= m_sectorsPerCluster)
            {
                file.sectorInCluster = 0U;
                file.currentCluster = NextCluster(file.currentCluster);
                if (file.currentCluster < 2 || file.currentCluster >= m_clusterEnd)
                {
                    file.valid = false;
                    return 0;
                }
            }
        }
    }
    return copied;
}

} // namespace gbx::bootloader
