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
namespace
{

constexpr usize kMaxLfnBytes = 64U;

[[nodiscard]] char ToUpperAscii(char c) noexcept
{
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - ('a' - 'A')) : c;
}

[[nodiscard]] bool EqualsAsciiCi(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size())
    {
        return false;
    }
    for (usize i = 0U; i < a.size(); ++i)
    {
        if (ToUpperAscii(a[i]) != ToUpperAscii(b[i]))
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] u8 ComputeLfnChecksum(const u8 sfn[11]) noexcept
{
    u8 sum = 0U;
    for (usize i = 0U; i < 11U; ++i)
    {
        sum = static_cast<u8>(((sum & 1U) ? 0x80U : 0x00U) + (sum >> 1U) + sfn[i]);
    }
    return sum;
}

void DecodeLfnChunk(const u8* ent, char outName[kMaxLfnBytes]) noexcept
{
    const u8 ord = static_cast<u8>(ent[0] & 0x3FU);
    if (ord == 0U || ord > 5U)
    {
        return;
    }
    const usize base = static_cast<usize>(ord - 1U) * 13U;
    static constexpr u8 kOffsets[13]{1U, 3U, 5U, 7U, 9U, 14U, 16U, 18U, 20U, 22U, 24U, 28U, 30U};
    for (usize i = 0U; i < 13U && (base + i) < (kMaxLfnBytes - 1U); ++i)
    {
        const u16 ch = foundation::read_little_endian_u16(ent + kOffsets[i]);
        if (ch == 0x0000U || ch == 0xFFFFU)
        {
            outName[base + i] = '\0';
            break;
        }
        outName[base + i] = (ch < 0x80U) ? static_cast<char>(ch) : '?';
    }
}

} // namespace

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
    if (foundation::read_little_endian_u16(m_buf.data() + 11U) != kMscSectorBytes)
    {
        const u8 partType = m_buf[446U + 4U];
        if (partType != 0x0BU && partType != 0x0CU)
        {
            return foundation::StatusCode::MalformedPayload;
        }
        bpbLba = foundation::read_little_endian_u32(m_buf.data() + 446U + 8U);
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
    if (bytesPerSec != kMscSectorBytes || spc == 0U || numFats == 0U || fatSz32 == 0U ||
        rootClus < 2U)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    m_sectorsPerCluster = spc;
    m_fatStartLba = bpbLba + reserved;
    m_fatSectors = fatSz32;
    m_dataStartLba = m_fatStartLba + (static_cast<u32>(numFats) * fatSz32);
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
        return 0x0FFFFFFFU;
    }
    return foundation::read_little_endian_u32(m_buf.data() + (fatOffset % kMscSectorBytes)) &
           0x0FFFFFFFU;
}

void RecoverySdFatReader::FormatShortName(std::string_view component, u8 out11[11]) noexcept
{
    std::memset(out11, ' ', 11U);
    const usize dot = component.find('.');
    const std::string_view base =
        (dot == std::string_view::npos) ? component : component.substr(0U, dot);
    const std::string_view ext =
        (dot == std::string_view::npos) ? std::string_view{} : component.substr(dot + 1U);
    for (usize i = 0U; i < base.size() && i < 8U; ++i)
    {
        out11[i] = static_cast<u8>(ToUpperAscii(base[i]));
    }
    for (usize i = 0U; i < ext.size() && i < 3U; ++i)
    {
        out11[8U + i] = static_cast<u8>(ToUpperAscii(ext[i]));
    }
}

bool RecoverySdFatReader::FindEntryInDir(u32 dirStartCluster, std::string_view name, bool expectDir,
                                         u32& outCluster, u32& outSize) noexcept
{
    u8 target[11];
    FormatShortName(name, target);
    char lfn[kMaxLfnBytes]{};
    u8 lfnChksum = 0U;
    bool lfnValid = false;
    u32 cluster = dirStartCluster;
    for (u32 hops = 0U; hops < 256U && cluster >= 2U && cluster < kEocThreshold; ++hops)
    {
        const u32 baseLba = ClusterToLba(cluster);
        for (u32 s = 0U; s < m_sectorsPerCluster; ++s)
        {
            if (!m_dev.ReadSectors(baseLba + s, 1U, m_buf.data()).is_ok())
            {
                return false;
            }
            for (u32 off = 0U; off < kMscSectorBytes; off += 32U)
            {
                const u8* ent = m_buf.data() + off;
                if (ent[0] == 0x00U)
                {
                    return false;
                }
                if (ent[0] == 0xE5U)
                {
                    lfnValid = false;
                    continue;
                }
                if (ent[11] == 0x0FU)
                {
                    if ((ent[0] & 0x40U) != 0U)
                    {
                        std::memset(lfn, 0, sizeof(lfn));
                        lfnChksum = ent[13];
                        lfnValid = true;
                    }
                    else if (!lfnValid || ent[13] != lfnChksum)
                    {
                        lfnValid = false;
                        continue;
                    }
                    DecodeLfnChunk(ent, lfn);
                    continue;
                }
                const bool isDir = (ent[11] & 0x10U) != 0U;
                const bool lfnMatch = lfnValid && ComputeLfnChecksum(ent) == lfnChksum &&
                                      EqualsAsciiCi(std::string_view{lfn}, name);
                const bool sfnMatch = (std::memcmp(ent, target, 11U) == 0);
                lfnValid = false;
                if (isDir == expectDir && (lfnMatch || sfnMatch))
                {
                    outCluster =
                        (static_cast<u32>(foundation::read_little_endian_u16(ent + 20U)) << 16U) |
                        foundation::read_little_endian_u16(ent + 26U);
                    outSize = foundation::read_little_endian_u32(ent + 28U);
                    return true;
                }
            }
        }
        cluster = NextCluster(cluster);
    }
    return false;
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
    outFile = {curCluster, curCluster, fileSize, 0U, 0U, 0U, true};
    return foundation::Status::ok();
}

usize RecoverySdFatReader::ReadFile(FileHandle& file, u8* dst, usize maxBytes) noexcept
{
    if (!m_mounted || !file.valid || dst == nullptr || maxBytes == 0U)
    {
        return 0U;
    }
    usize copied = 0U;
    while (copied < maxBytes && file.bytesRead < file.fileSizeBytes && file.currentCluster >= 2U &&
           file.currentCluster < kEocThreshold)
    {
        if (!m_dev
                 .ReadSectors(ClusterToLba(file.currentCluster) + file.sectorInCluster, 1U,
                              m_buf.data())
                 .is_ok())
        {
            break;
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
        if (file.offsetInSector >= kMscSectorBytes)
        {
            file.offsetInSector = 0U;
            if (++file.sectorInCluster >= m_sectorsPerCluster)
            {
                file.sectorInCluster = 0U;
                file.currentCluster = NextCluster(file.currentCluster);
            }
        }
    }
    return copied;
}

} // namespace gbx::bootloader
