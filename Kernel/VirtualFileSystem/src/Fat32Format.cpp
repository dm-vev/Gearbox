/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Microkernel Virtual File System (World0)
 * Module: GbxKernelVfs
 * File:   Fat32Format.cpp
 *
 * FAT32 formatter, BPB/FSInfo parser, and cluster allocation routines.
 */

#include "gbx/Kernel/VirtualFileSystem/Fat32FileSystem.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::kernel::virtual_file_system
{
namespace
{

using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;

constexpr std::uint32_t kFsInfoLeadSig = 0x41615252U;
constexpr std::uint32_t kFsInfoStrucSig = 0x61417272U;
constexpr std::uint32_t kFsInfoTrailSig = 0xAA550000U;
constexpr std::uint32_t kMinFat32Sectors = 128U;

void BuildBootSectorBytes(std::span<std::uint8_t, Fat32FileSystem::kSectorBytes> sec,
                          std::string_view volumeLabel, std::uint8_t sectorsPerCluster,
                          std::uint16_t reservedSectors, std::uint8_t numFats,
                          std::uint32_t totalSectors, std::uint32_t fatSizeSectors) noexcept
{
    std::memset(sec.data(), 0, sec.size());
    sec[0] = 0xEBU;
    sec[1] = 0x58U;
    sec[2] = 0x90U;
    std::memcpy(sec.data() + 3U, "GBXFAT32", 8U);
    foundation::write_little_endian_u16(sec.data() + 11U,
                                        static_cast<std::uint16_t>(Fat32FileSystem::kSectorBytes));
    sec[13] = sectorsPerCluster;
    foundation::write_little_endian_u16(sec.data() + 14U, reservedSectors);
    sec[16] = numFats;
    sec[21] = 0xF8U;
    foundation::write_little_endian_u32(sec.data() + 32U, totalSectors);
    foundation::write_little_endian_u32(sec.data() + 36U, fatSizeSectors);
    foundation::write_little_endian_u32(sec.data() + 44U, 2U);
    foundation::write_little_endian_u16(sec.data() + 48U, 1U);
    foundation::write_little_endian_u16(sec.data() + 50U, 6U);
    sec[66] = 0x29U;
    foundation::write_little_endian_u32(sec.data() + 67U, 0x47425836U);
    std::memset(sec.data() + 71U, ' ', 11U);
    const std::size_t lblLen = (volumeLabel.size() < 11U) ? volumeLabel.size() : 11U;
    std::memcpy(sec.data() + 71U, volumeLabel.data(), lblLen);
    std::memcpy(sec.data() + 82U, "FAT32   ", 8U);
    sec[510] = 0x55U;
    sec[511] = 0xAAU;
}

[[nodiscard]] Status WriteInitialFats(hardware::abstract::IBlockStorageDevice& device,
                                      std::uint16_t reservedSectors, std::uint8_t numFats,
                                      std::uint32_t fatSizeSectors) noexcept
{
    std::array<std::uint8_t, Fat32FileSystem::kSectorBytes> sec{};
    for (std::uint8_t f = 0U; f < numFats; ++f)
    {
        const std::uint32_t base =
            reservedSectors + (static_cast<std::uint32_t>(f) * fatSizeSectors);
        for (std::uint32_t s = 0U; s < fatSizeSectors; ++s)
        {
            std::memset(sec.data(), 0, sec.size());
            if (s == 0U)
            {
                foundation::write_little_endian_u32(sec.data() + 0U, 0x0FFFFFF8U);
                foundation::write_little_endian_u32(sec.data() + 4U, 0x0FFFFFFFU);
                foundation::write_little_endian_u32(sec.data() + 8U, Fat32FileSystem::kFatEocMark);
            }
            if (const Status st = device.write_blocks(base + s, 1U, sec); !st.is_ok())
            {
                return st;
            }
        }
    }
    return Status::ok();
}

} // namespace

Status Fat32FileSystem::FormatVolume(hardware::abstract::IBlockStorageDevice& device,
                                     std::string_view volumeLabel,
                                     std::uint8_t sectorsPerCluster) noexcept
{
    const auto geom = device.geometry();
    if (!device.is_media_present() || geom.block_size_bytes != kSectorBytes ||
        geom.total_blocks < kMinFat32Sectors || sectorsPerCluster == 0U ||
        !foundation::is_power_of_two(sectorsPerCluster))
    {
        return StatusCode::InvalidArgument;
    }
    if (device.is_write_protected())
    {
        return StatusCode::ReadOnlyFileSystem;
    }

    const std::uint32_t totalSectors = (geom.total_blocks > 0xFFFFFFFFULL)
                                           ? 0xFFFFFFFFU
                                           : static_cast<std::uint32_t>(geom.total_blocks);
    constexpr std::uint16_t kReserved = 32U;
    constexpr std::uint8_t kNumFats = 2U;
    const std::uint32_t approxClus = (totalSectors - kReserved) / sectorsPerCluster;
    const std::uint32_t fatSz = (((approxClus + 2U) * 4U) + kSectorBytes - 1U) / kSectorBytes;
    const std::uint32_t firstData = kReserved + (kNumFats * fatSz);
    const std::uint32_t totalClus = (firstData + sectorsPerCluster <= totalSectors)
                                        ? ((totalSectors - firstData) / sectorsPerCluster)
                                        : 0U;
    if (totalClus < 4U)
    {
        return StatusCode::NoSpaceLeft;
    }

    std::array<std::uint8_t, kSectorBytes> sec{};
    BuildBootSectorBytes(sec, volumeLabel, sectorsPerCluster, kReserved, kNumFats, totalSectors,
                         fatSz);
    Status st = device.write_blocks(0U, 1U, sec);
    st = st.is_ok() ? device.write_blocks(6U, 1U, sec) : st;
    if (!st.is_ok())
    {
        return st;
    }
    std::memset(sec.data(), 0, sec.size());
    foundation::write_little_endian_u32(sec.data() + 0U, kFsInfoLeadSig);
    foundation::write_little_endian_u32(sec.data() + 484U, kFsInfoStrucSig);
    foundation::write_little_endian_u32(sec.data() + 488U, totalClus - 1U);
    foundation::write_little_endian_u32(sec.data() + 492U, 3U);
    foundation::write_little_endian_u32(sec.data() + 508U, kFsInfoTrailSig);
    st = device.write_blocks(1U, 1U, sec);
    st = st.is_ok() ? WriteInitialFats(device, kReserved, kNumFats, fatSz) : st;
    if (!st.is_ok())
    {
        return st;
    }
    std::memset(sec.data(), 0, sec.size());
    for (std::uint32_t s = 0U; s < sectorsPerCluster; ++s)
    {
        if (const Status clrSt = device.write_blocks(firstData + s, 1U, sec); !clrSt.is_ok())
        {
            return clrSt;
        }
    }
    return device.flush();
}

Status Fat32FileSystem::ParseBootSector() noexcept
{
    if (const Status st = m_device->read_blocks(0U, 1U, m_sectorBuf); !st.is_ok())
    {
        return st;
    }
    if (m_sectorBuf[510] != 0x55U || m_sectorBuf[511] != 0xAAU)
    {
        return StatusCode::MalformedPayload;
    }
    Fat32BpbInfo bpb{};
    bpb.bytesPerSector = foundation::read_little_endian_u16(m_sectorBuf.data() + 11U);
    bpb.sectorsPerCluster = m_sectorBuf[13];
    bpb.reservedSectors = foundation::read_little_endian_u16(m_sectorBuf.data() + 14U);
    bpb.numFats = m_sectorBuf[16];
    bpb.totalSectors = foundation::read_little_endian_u32(m_sectorBuf.data() + 32U);
    bpb.fatSizeSectors = foundation::read_little_endian_u32(m_sectorBuf.data() + 36U);
    bpb.rootCluster = foundation::read_little_endian_u32(m_sectorBuf.data() + 44U);
    bpb.fsInfoSector = foundation::read_little_endian_u16(m_sectorBuf.data() + 48U);
    if (bpb.bytesPerSector != kSectorBytes || bpb.sectorsPerCluster == 0U ||
        !foundation::is_power_of_two(bpb.sectorsPerCluster) || bpb.numFats == 0U ||
        bpb.fatSizeSectors == 0U || bpb.rootCluster < 2U)
    {
        return StatusCode::MalformedPayload;
    }
    bpb.firstDataSector =
        bpb.reservedSectors + (static_cast<std::uint32_t>(bpb.numFats) * bpb.fatSizeSectors);
    if (bpb.firstDataSector >= bpb.totalSectors)
    {
        return StatusCode::MalformedPayload;
    }
    bpb.totalClusters = (bpb.totalSectors - bpb.firstDataSector) / bpb.sectorsPerCluster;
    if (bpb.totalClusters < 2U)
    {
        return StatusCode::MalformedPayload;
    }
    bpb.freeClusterCount = 0xFFFFFFFFU;
    bpb.nextFreeCluster = 3U;
    if (bpb.fsInfoSector > 0U && bpb.fsInfoSector < bpb.reservedSectors &&
        m_device->read_blocks(bpb.fsInfoSector, 1U, m_sectorBuf).is_ok() &&
        foundation::read_little_endian_u32(m_sectorBuf.data() + 0U) == kFsInfoLeadSig &&
        foundation::read_little_endian_u32(m_sectorBuf.data() + 484U) == kFsInfoStrucSig &&
        foundation::read_little_endian_u32(m_sectorBuf.data() + 508U) == kFsInfoTrailSig)
    {
        bpb.freeClusterCount = foundation::read_little_endian_u32(m_sectorBuf.data() + 488U);
        const std::uint32_t nxt = foundation::read_little_endian_u32(m_sectorBuf.data() + 492U);
        bpb.nextFreeCluster = (nxt >= 2U && nxt < bpb.totalClusters + 2U) ? nxt : 3U;
    }
    m_bpb = bpb;
    if (m_bpb.freeClusterCount > m_bpb.totalClusters)
    {
        std::uint32_t freeCnt = 0U;
        for (std::uint32_t c = 2U; c < m_bpb.totalClusters + 2U; ++c)
        {
            const auto entry = ReadFatEntry(c);
            if (!entry.has_value())
            {
                return entry.error();
            }
            freeCnt += (entry.value() == 0U) ? 1U : 0U;
        }
        m_bpb.freeClusterCount = freeCnt;
    }
    return Status::ok();
}

Status Fat32FileSystem::WriteFsInfo() noexcept
{
    if (m_bpb.fsInfoSector == 0U || m_bpb.fsInfoSector >= m_bpb.reservedSectors)
    {
        return Status::ok();
    }
    m_sectorBuf.fill(0U);
    foundation::write_little_endian_u32(m_sectorBuf.data() + 0U, kFsInfoLeadSig);
    foundation::write_little_endian_u32(m_sectorBuf.data() + 484U, kFsInfoStrucSig);
    foundation::write_little_endian_u32(m_sectorBuf.data() + 488U, m_bpb.freeClusterCount);
    foundation::write_little_endian_u32(m_sectorBuf.data() + 492U, m_bpb.nextFreeCluster);
    foundation::write_little_endian_u32(m_sectorBuf.data() + 508U, kFsInfoTrailSig);
    return m_device->write_blocks(m_bpb.fsInfoSector, 1U, m_sectorBuf);
}

std::uint32_t Fat32FileSystem::ClusterToSector(std::uint32_t cluster) const noexcept
{
    return m_bpb.firstDataSector + ((cluster - 2U) * m_bpb.sectorsPerCluster);
}

Expected<std::uint32_t> Fat32FileSystem::ReadFatEntry(std::uint32_t cluster) noexcept
{
    if (cluster < 2U || cluster >= m_bpb.totalClusters + 2U)
    {
        return foundation::unexpected(Status{StatusCode::OutOfRange});
    }
    const std::uint32_t fatOffset = cluster * 4U;
    const std::uint32_t fatSector = m_bpb.reservedSectors + (fatOffset / kSectorBytes);
    if (const Status st = m_device->read_blocks(fatSector, 1U, m_sectorBuf); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    return foundation::read_little_endian_u32(m_sectorBuf.data() + (fatOffset % kSectorBytes)) &
           kFatMask;
}

Status Fat32FileSystem::WriteFatEntry(std::uint32_t cluster, std::uint32_t value) noexcept
{
    if (cluster < 2U || cluster >= m_bpb.totalClusters + 2U)
    {
        return StatusCode::OutOfRange;
    }
    const std::uint32_t fatOffset = cluster * 4U;
    const std::uint32_t secInFat = fatOffset / kSectorBytes;
    const std::uint32_t byteOff = fatOffset % kSectorBytes;
    for (std::uint8_t f = 0U; f < m_bpb.numFats; ++f)
    {
        const std::uint32_t fatSector = m_bpb.reservedSectors +
                                        (static_cast<std::uint32_t>(f) * m_bpb.fatSizeSectors) +
                                        secInFat;
        if (const Status rdSt = m_device->read_blocks(fatSector, 1U, m_sectorBuf); !rdSt.is_ok())
        {
            return rdSt;
        }
        const std::uint32_t existing =
            foundation::read_little_endian_u32(m_sectorBuf.data() + byteOff);
        foundation::write_little_endian_u32(m_sectorBuf.data() + byteOff,
                                            (existing & 0xF0000000U) | (value & kFatMask));
        if (const Status wrSt = m_device->write_blocks(fatSector, 1U, m_sectorBuf); !wrSt.is_ok())
        {
            return wrSt;
        }
    }
    return Status::ok();
}

Expected<std::uint32_t> Fat32FileSystem::AllocateCluster(bool zeroFill) noexcept
{
    const std::uint32_t maxClus = m_bpb.totalClusters + 2U;
    const std::uint32_t start = (m_bpb.nextFreeCluster >= 2U && m_bpb.nextFreeCluster < maxClus)
                                    ? m_bpb.nextFreeCluster
                                    : 2U;
    for (std::uint32_t iter = 0U; iter < m_bpb.totalClusters; ++iter)
    {
        const std::uint32_t cand = 2U + ((start - 2U + iter) % m_bpb.totalClusters);
        const auto val = ReadFatEntry(cand);
        if (!val.has_value())
        {
            return foundation::unexpected(val.error());
        }
        if (val.value() != 0U)
        {
            continue;
        }
        if (const Status wrSt = WriteFatEntry(cand, kFatEocMark); !wrSt.is_ok())
        {
            return foundation::unexpected(wrSt);
        }
        if (zeroFill)
        {
            if (const Status zSt = ZeroCluster(cand); !zSt.is_ok())
            {
                return foundation::unexpected(zSt);
            }
        }
        m_bpb.freeClusterCount -= (m_bpb.freeClusterCount > 0U) ? 1U : 0U;
        m_bpb.nextFreeCluster = ((cand + 1U) < maxClus) ? (cand + 1U) : 2U;
        return cand;
    }
    return foundation::unexpected(Status{StatusCode::NoSpaceLeft});
}

Expected<std::uint32_t>
Fat32FileSystem::AdvanceOrAllocCluster(std::uint32_t currentCluster) noexcept
{
    const auto nxt = ReadFatEntry(currentCluster);
    if (!nxt.has_value())
    {
        return foundation::unexpected(nxt.error());
    }
    if (nxt.value() >= 2U && nxt.value() < kFatEocMin)
    {
        return nxt.value();
    }
    const auto fresh = AllocateCluster(true);
    if (!fresh.has_value())
    {
        return foundation::unexpected(fresh.error());
    }
    if (const Status linkSt = WriteFatEntry(currentCluster, fresh.value()); !linkSt.is_ok())
    {
        return foundation::unexpected(linkSt);
    }
    return fresh.value();
}

} // namespace gbx::kernel::virtual_file_system
