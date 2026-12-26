/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Microkernel Virtual File System (World0)
 * Module: GbxKernelVfs
 * File:   Fat32LfnCodec.cpp
 *
 * FAT32 UTF-8/UCS-2 Long File Name codec, 8.3 alias generation, and checksum helpers.
 */

#include "gbx/Kernel/VirtualFileSystem/Fat32FileSystem.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::kernel::virtual_file_system
{
namespace
{

using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;

struct LfnAccumulator
{
    std::array<std::uint16_t, 130U> chars{};
    bool active{false};
    std::uint8_t expectedSeq{0U};
    std::uint8_t checksum{0U};

    void Reset() noexcept { active = false; }

    void Feed(std::span<const std::uint8_t, 32U> raw) noexcept
    {
        const std::uint8_t seq = raw[0] & 0x1FU;
        if ((raw[0] & 0x40U) != 0U && seq >= 1U && seq <= 10U)
        {
            chars.fill(0xFFFFU);
            active = true;
            expectedSeq = seq;
            checksum = raw[13];
        }
        if (active && seq == expectedSeq && raw[13] == checksum && seq >= 1U)
        {
            std::array<std::uint16_t, 13U> part{};
            Fat32FileSystem::ExtractLfnChars(raw, part);
            std::memcpy(chars.data() + (static_cast<std::size_t>(seq - 1U) * 13U), part.data(),
                        13U * sizeof(std::uint16_t));
            --expectedSeq;
        }
        else
        {
            active = false;
        }
    }
};

} // namespace

std::uint8_t
Fat32FileSystem::ComputeShortNameChecksum(std::span<const std::uint8_t, 11U> name83) noexcept
{
    std::uint8_t sum = 0U;
    for (const std::uint8_t b : name83)
    {
        sum = static_cast<std::uint8_t>((((sum & 1U) != 0U) ? 0x80U : 0U) + (sum >> 1U) + b);
    }
    return sum;
}

std::size_t Fat32FileSystem::Utf8ToUcs2(std::string_view utf8,
                                        std::span<std::uint16_t> outUcs2) noexcept
{
    std::size_t pos = 0U;
    std::size_t outLen = 0U;
    while (pos < utf8.size() && outLen < outUcs2.size())
    {
        const auto dec = foundation::utf8::decode_one(utf8.substr(pos));
        pos += (dec.byte_length == 0U) ? 1U : dec.byte_length;
        outUcs2[outLen++] = (dec.valid && dec.codepoint <= 0xFFFFU)
                                ? static_cast<std::uint16_t>(dec.codepoint)
                                : static_cast<std::uint16_t>('?');
    }
    return outLen;
}

void Fat32FileSystem::Ucs2ToUtf8(std::span<const std::uint16_t> ucs2,
                                 foundation::StaticString<63U>& outUtf8) noexcept
{
    outUtf8.clear();
    for (const std::uint16_t ch : ucs2)
    {
        if (ch == 0x0000U || ch == 0xFFFFU)
        {
            break;
        }
        char buf[4]{};
        const std::uint8_t n = foundation::utf8::encode_one(static_cast<char32_t>(ch), buf);
        if (n == 0U || !outUtf8.append(std::string_view{buf, n}))
        {
            break;
        }
    }
}

void Fat32FileSystem::DecodeShortName83(std::span<const std::uint8_t, 11U> raw,
                                        foundation::StaticString<63U>& outUtf8) noexcept
{
    outUtf8.clear();
    std::size_t baseEnd = 8U;
    while (baseEnd > 0U && raw[baseEnd - 1U] == ' ')
    {
        --baseEnd;
    }
    for (std::size_t i = 0U; i < baseEnd; ++i)
    {
        (void)outUtf8.append_char(static_cast<char>(raw[i]));
    }
    std::size_t extEnd = 3U;
    while (extEnd > 0U && raw[8U + extEnd - 1U] == ' ')
    {
        --extEnd;
    }
    if (extEnd > 0U)
    {
        (void)outUtf8.append_char('.');
        for (std::size_t i = 0U; i < extEnd; ++i)
        {
            (void)outUtf8.append_char(static_cast<char>(raw[8U + i]));
        }
    }
}

void Fat32FileSystem::MakeShortAlias83(std::string_view utf8Name, std::uint32_t collisionSeq,
                                       std::array<std::uint8_t, 11U>& outName83) noexcept
{
    outName83.fill(' ');
    std::string_view base = utf8Name;
    std::string_view ext{};
    const std::size_t dot = utf8Name.rfind('.');
    if (dot != std::string_view::npos && dot > 0U)
    {
        base = utf8Name.substr(0U, dot);
        ext = utf8Name.substr(dot + 1U);
    }
    auto sanitizeChar = [](char c) noexcept -> char
    {
        if (c >= 'a' && c <= 'z')
        {
            return static_cast<char>(c - 'a' + 'A');
        }
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        return ok ? c : '_';
    };
    std::size_t bi = 0U;
    for (const char c : base)
    {
        if (bi >= 6U)
        {
            break;
        }
        if (c != ' ' && c != '.')
        {
            outName83[bi++] = static_cast<std::uint8_t>(sanitizeChar(c));
        }
    }
    if (bi == 0U)
    {
        outName83[bi++] = 'F';
    }
    outName83[bi++] = '~';
    outName83[bi++] = static_cast<std::uint8_t>('1' + (collisionSeq % 9U));
    std::size_t ei = 0U;
    for (const char c : ext)
    {
        if (ei >= 3U)
        {
            break;
        }
        outName83[8U + ei++] = static_cast<std::uint8_t>(sanitizeChar(c));
    }
}

void Fat32FileSystem::ExtractLfnChars(std::span<const std::uint8_t, 32U> raw,
                                      std::span<std::uint16_t, 13U> outChars) noexcept
{
    static constexpr std::array<std::uint8_t, 13U> kOffsets = {1U,  3U,  5U,  7U,  9U,  14U, 16U,
                                                               18U, 20U, 22U, 24U, 28U, 30U};
    for (std::size_t i = 0U; i < 13U; ++i)
    {
        outChars[i] = foundation::read_little_endian_u16(raw.data() + kOffsets[i]);
    }
}

void Fat32FileSystem::EncodeLfnEntry(std::uint8_t orderByte, std::uint8_t checksum,
                                     std::span<const std::uint16_t> chars, std::size_t startIdx,
                                     std::span<std::uint8_t, 32U> outRaw) noexcept
{
    static constexpr std::array<std::uint8_t, 13U> kOffsets = {1U,  3U,  5U,  7U,  9U,  14U, 16U,
                                                               18U, 20U, 22U, 24U, 28U, 30U};
    std::memset(outRaw.data(), 0, outRaw.size());
    outRaw[0] = orderByte;
    outRaw[11] = Fat32FileSystem::kAttrLfn;
    outRaw[13] = checksum;
    for (std::size_t i = 0U; i < 13U; ++i)
    {
        const std::size_t idx = startIdx + i;
        std::uint16_t code = 0xFFFFU;
        if (idx < chars.size())
        {
            code = chars[idx];
        }
        else if (idx == chars.size())
        {
            code = 0x0000U;
        }
        foundation::write_little_endian_u16(outRaw.data() + kOffsets[i], code);
    }
}

Expected<bool> Fat32FileSystem::ReadDirEntryAtCookie(std::uint32_t dirCluster, std::uint64_t cookie,
                                                     GbxDirectoryEntry& outEntry) noexcept
{
    LfnAccumulator lfn{};
    for (std::uint32_t slot = static_cast<std::uint32_t>(cookie); slot < 4096U; ++slot)
    {
        std::array<std::uint8_t, 32U> raw{};
        const Status rdSt = ReadDirSlot(dirCluster, slot, raw);
        if (rdSt.code() == StatusCode::NotFound || (rdSt.is_ok() && raw[0] == 0x00U))
        {
            return false;
        }
        if (!rdSt.is_ok())
        {
            return foundation::unexpected(rdSt);
        }
        if (raw[0] == 0xE5U)
        {
            lfn.Reset();
            continue;
        }
        if (raw[11] == kAttrLfn)
        {
            lfn.Feed(raw);
            continue;
        }
        if ((raw[11] & kAttrVolumeId) != 0U)
        {
            lfn.Reset();
            continue;
        }
        std::array<std::uint8_t, 11U> sname{};
        std::memcpy(sname.data(), raw.data(), 11U);
        foundation::StaticString<63U> utf8{};
        if (lfn.active && lfn.expectedSeq == 0U && lfn.checksum == ComputeShortNameChecksum(sname))
        {
            Ucs2ToUtf8(lfn.chars, utf8);
        }
        else
        {
            DecodeShortName83(sname, utf8);
        }
        lfn.Reset();
        if (utf8.view() == "." || utf8.view() == "..")
        {
            continue;
        }
        outEntry = GbxDirectoryEntry{};
        outEntry.struct_size = sizeof(GbxDirectoryEntry);
        outEntry.node_id = slot + 1U;
        outEntry.next_cookie = slot + 1U;
        outEntry.size_bytes = foundation::read_little_endian_u32(raw.data() + 28U);
        outEntry.type =
            ((raw[11] & kAttrDirectory) != 0U) ? GBX_NODE_DIRECTORY : GBX_NODE_REGULAR_FILE;
        const std::size_t len = (utf8.size() < (GBX_VFS_MAX_NAME_BYTES - 1U))
                                    ? utf8.size()
                                    : (GBX_VFS_MAX_NAME_BYTES - 1U);
        std::memcpy(outEntry.name, utf8.c_str(), len);
        outEntry.name[len] = '\0';
        outEntry.name_length = static_cast<std::uint16_t>(len);
        return true;
    }
    return false;
}

Status Fat32FileSystem::InitializeDirCluster(std::uint32_t newCluster,
                                             std::uint32_t parentCluster) noexcept
{
    const std::uint32_t dotDotClus = (parentCluster == m_bpb.rootCluster) ? 0U : parentCluster;
    auto writeDot = [&](std::uint32_t slot, const char* name11, std::uint32_t clus) noexcept
    {
        std::array<std::uint8_t, 32U> raw{};
        std::memcpy(raw.data(), name11, 11U);
        raw[11] = kAttrDirectory;
        foundation::write_little_endian_u16(raw.data() + 20U,
                                            static_cast<std::uint16_t>(clus >> 16U));
        foundation::write_little_endian_u16(raw.data() + 26U,
                                            static_cast<std::uint16_t>(clus & 0xFFFFU));
        return WriteDirSlot(newCluster, slot, raw, false);
    };
    if (const Status st = writeDot(0U, ".          ", newCluster); !st.is_ok())
    {
        return st;
    }
    return writeDot(1U, "..         ", dotDotClus);
}

} // namespace gbx::kernel::virtual_file_system
