/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   RecoverySdDirectory.cpp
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
    const usize dot = name.find('.');
    const bool shortName =
        (dot == std::string_view::npos ? name.size() <= 8U : dot <= 8U && name.size() - dot <= 4U);
    u8 nextOrdinal = 0;
    u8 lfnChksum = 0U;
    bool lfnValid = false;
    u32 cluster = dirStartCluster;
    for (u32 hops = 0U; hops < 256U && cluster >= 2U && cluster < m_clusterEnd; ++hops)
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
                        nextOrdinal = ent[0] & 0x3FU;
                        lfnValid = nextOrdinal <= 5U;
                    }
                    if (!lfnValid || !nextOrdinal || (ent[0] & 0xBFU) != nextOrdinal ||
                        ent[12] != 0U || ent[26] != 0U || ent[27] != 0U || ent[13] != lfnChksum)
                    {
                        lfnValid = false;
                        continue;
                    }
                    --nextOrdinal;
                    DecodeLfnChunk(ent, lfn);
                    continue;
                }
                const bool isDir = (ent[11] & 0x10U) != 0U;
                const bool lfnMatch = lfnValid && !nextOrdinal &&
                                      ComputeLfnChecksum(ent) == lfnChksum &&
                                      EqualsAsciiCi(std::string_view{lfn}, name);
                const bool sfnMatch = shortName && (std::memcmp(ent, target, 11U) == 0);
                lfnValid = false;
                if (!(ent[11] & 0x08U) && isDir == expectDir && (lfnMatch || sfnMatch))
                {
                    outCluster =
                        (static_cast<u32>(foundation::read_little_endian_u16(ent + 20U)) << 16U) |
                        foundation::read_little_endian_u16(ent + 26U);
                    outSize = foundation::read_little_endian_u32(ent + 28U);
                    return outCluster >= 2 && outCluster < m_clusterEnd;
                }
            }
        }
        cluster = NextCluster(cluster);
    }
    return false;
}

} // namespace gbx::bootloader
