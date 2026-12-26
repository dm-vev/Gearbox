/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Microkernel Virtual File System (World0)
 * Module: GbxKernelVfs
 * File:   Fat32Directory.cpp
 *
 * FAT32 directory traversal, UTF-8 LFN lookup, entry creation, and deletion.
 */

#include "gbx/Kernel/VirtualFileSystem/Fat32FileSystem.hpp"

#include <cstring>

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::kernel::virtual_file_system
{
namespace
{

using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;

constexpr std::size_t kMaxUcs2NameChars = 63U;

struct LfnTracker
{
    std::array<std::uint16_t, 130U> chars{};
    bool active{false};
    std::uint8_t expectedSeq{0U};
    std::uint8_t checksum{0U};
    std::uint32_t startSlot{0U};
    std::uint8_t count{0U};

    void Reset() noexcept { active = false; }

    void Feed(std::uint32_t slot, std::span<const std::uint8_t, 32U> raw) noexcept
    {
        const std::uint8_t seq = raw[0] & 0x1FU;
        if ((raw[0] & 0x40U) != 0U && seq >= 1U && seq <= 10U)
        {
            chars.fill(0xFFFFU);
            active = true;
            expectedSeq = seq;
            checksum = raw[13];
            startSlot = slot;
            count = seq;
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

[[nodiscard]] bool NamesMatch(std::string_view a, std::string_view b) noexcept
{
    return (a == b) || foundation::AsciiText::EqualsIgnoreCase(a, b);
}

} // namespace

Status Fat32FileSystem::LocateDirSlot(std::uint32_t dirCluster, std::uint32_t slotIdx,
                                      bool extendIfNeeded, std::uint32_t& outSector,
                                      std::uint32_t& outOffset) noexcept
{
    const std::uint32_t entriesPerCluster = m_bpb.sectorsPerCluster * kEntriesPerSector;
    const std::uint32_t clusterSteps = slotIdx / entriesPerCluster;
    const std::uint32_t inClusterSlot = slotIdx % entriesPerCluster;
    std::uint32_t cur = dirCluster;
    for (std::uint32_t i = 0U; i < clusterSteps; ++i)
    {
        const auto nxtRes = ReadFatEntry(cur);
        if (!nxtRes.has_value())
        {
            return nxtRes.error();
        }
        if (nxtRes.value() >= kFatEocMin || nxtRes.value() < 2U)
        {
            if (!extendIfNeeded)
            {
                return StatusCode::NotFound;
            }
            const auto newClus = AllocateCluster(true);
            if (!newClus.has_value())
            {
                return newClus.error();
            }
            if (const Status linkSt = WriteFatEntry(cur, newClus.value()); !linkSt.is_ok())
            {
                return linkSt;
            }
            cur = newClus.value();
        }
        else
        {
            cur = nxtRes.value();
        }
    }
    outSector = ClusterToSector(cur) + (inClusterSlot / kEntriesPerSector);
    outOffset = (inClusterSlot % kEntriesPerSector) * kDirEntryBytes;
    return Status::ok();
}

Status Fat32FileSystem::ReadDirSlot(std::uint32_t dirCluster, std::uint32_t slotIdx,
                                    std::span<std::uint8_t, 32U> outRaw) noexcept
{
    std::uint32_t sec = 0U;
    std::uint32_t off = 0U;
    if (const Status st = LocateDirSlot(dirCluster, slotIdx, false, sec, off); !st.is_ok())
    {
        return st;
    }
    if (const Status rdSt = m_device->read_blocks(sec, 1U, m_sectorBuf); !rdSt.is_ok())
    {
        return rdSt;
    }
    std::memcpy(outRaw.data(), m_sectorBuf.data() + off, kDirEntryBytes);
    return Status::ok();
}

Status Fat32FileSystem::WriteDirSlot(std::uint32_t dirCluster, std::uint32_t slotIdx,
                                     std::span<const std::uint8_t, 32U> raw,
                                     bool extendIfNeeded) noexcept
{
    std::uint32_t sec = 0U;
    std::uint32_t off = 0U;
    if (const Status st = LocateDirSlot(dirCluster, slotIdx, extendIfNeeded, sec, off); !st.is_ok())
    {
        return st;
    }
    if (const Status rdSt = m_device->read_blocks(sec, 1U, m_sectorBuf); !rdSt.is_ok())
    {
        return rdSt;
    }
    std::memcpy(m_sectorBuf.data() + off, raw.data(), kDirEntryBytes);
    return m_device->write_blocks(sec, 1U, m_sectorBuf);
}

Expected<Fat32FileSystem::DirEntryLocation>
Fat32FileSystem::FindChildEntry(std::uint32_t dirCluster, std::string_view childName) noexcept
{
    LfnTracker lfn{};
    for (std::uint32_t slot = 0U; slot < 4096U; ++slot)
    {
        std::array<std::uint8_t, 32U> raw{};
        const Status rdSt = ReadDirSlot(dirCluster, slot, raw);
        if (rdSt.code() == StatusCode::NotFound || (rdSt.is_ok() && raw[0] == 0x00U))
        {
            break;
        }
        if (!rdSt.is_ok())
        {
            return foundation::unexpected(rdSt);
        }
        if (raw[0] == 0xE5U || ((raw[11] & kAttrVolumeId) != 0U && raw[11] != kAttrLfn))
        {
            lfn.Reset();
            continue;
        }
        if (raw[11] == kAttrLfn)
        {
            lfn.Feed(slot, raw);
            continue;
        }
        DirEntryLocation loc{};
        loc.found = true;
        loc.dirCluster = dirCluster;
        loc.shortSlotIndex = slot;
        loc.attributes = raw[11];
        loc.firstCluster =
            (static_cast<std::uint32_t>(foundation::read_little_endian_u16(raw.data() + 20U))
             << 16U) |
            foundation::read_little_endian_u16(raw.data() + 26U);
        loc.fileSize = foundation::read_little_endian_u32(raw.data() + 28U);
        std::memcpy(loc.shortName.data(), raw.data(), 11U);
        if (lfn.active && lfn.expectedSeq == 0U &&
            lfn.checksum == ComputeShortNameChecksum(loc.shortName))
        {
            loc.lfnStartSlot = lfn.startSlot;
            loc.lfnCount = lfn.count;
            Ucs2ToUtf8(lfn.chars, loc.utf8Name);
        }
        else
        {
            loc.lfnStartSlot = slot;
            loc.lfnCount = 0U;
            DecodeShortName83(loc.shortName, loc.utf8Name);
        }
        lfn.Reset();
        if (NamesMatch(loc.utf8Name.view(), childName))
        {
            return loc;
        }
    }
    return foundation::unexpected(Status{StatusCode::NotFound});
}

Status Fat32FileSystem::ResolveParentPath(std::string_view relativePath,
                                          std::uint32_t& outParentCluster,
                                          std::string_view& outBaseName) noexcept
{
    while (!relativePath.empty() && relativePath.front() == '/')
    {
        relativePath.remove_prefix(1U);
    }
    while (!relativePath.empty() && relativePath.back() == '/')
    {
        relativePath.remove_suffix(1U);
    }
    if (relativePath.empty())
    {
        outParentCluster = m_bpb.rootCluster;
        outBaseName = {};
        return Status::ok();
    }
    std::uint32_t curCluster = m_bpb.rootCluster;
    for (;;)
    {
        const std::size_t slash = relativePath.find('/');
        if (slash == std::string_view::npos)
        {
            outParentCluster = curCluster;
            outBaseName = relativePath;
            return Status::ok();
        }
        const std::string_view segment = relativePath.substr(0U, slash);
        relativePath.remove_prefix(slash + 1U);
        const auto child = FindChildEntry(curCluster, segment);
        if (!child.has_value())
        {
            return child.error();
        }
        if ((child.value().attributes & kAttrDirectory) == 0U)
        {
            return StatusCode::NotDirectory;
        }
        curCluster =
            (child.value().firstCluster >= 2U) ? child.value().firstCluster : m_bpb.rootCluster;
    }
}

Expected<Fat32FileSystem::DirEntryLocation>
Fat32FileSystem::CreateDirEntry(std::uint32_t dirCluster, std::string_view utf8Name,
                                std::uint8_t attributes, std::uint32_t firstCluster,
                                std::uint32_t fileSize) noexcept
{
    if (utf8Name.empty() || utf8Name.size() > 63U)
    {
        return foundation::unexpected(Status{StatusCode::InvalidArgument});
    }
    std::array<std::uint16_t, kMaxUcs2NameChars> ucs2{};
    const std::size_t ucs2Len = Utf8ToUcs2(utf8Name, ucs2);
    const std::uint8_t lfnCount = static_cast<std::uint8_t>((ucs2Len + 12U) / 13U);
    const std::uint32_t totalNeeded = static_cast<std::uint32_t>(lfnCount) + 1U;

    std::uint32_t runStart = 0U;
    std::uint32_t runLen = 0U;
    for (std::uint32_t slot = 0U; slot < 4096U && runLen < totalNeeded; ++slot)
    {
        std::array<std::uint8_t, 32U> raw{};
        const Status rdSt = ReadDirSlot(dirCluster, slot, raw);
        if (!rdSt.is_ok() && rdSt.code() != StatusCode::NotFound)
        {
            return foundation::unexpected(rdSt);
        }
        const bool isFree =
            (rdSt.code() == StatusCode::NotFound) || raw[0] == 0x00U || raw[0] == 0xE5U;
        if (isFree)
        {
            runStart = (runLen == 0U) ? slot : runStart;
            ++runLen;
        }
        else
        {
            runLen = 0U;
        }
    }
    if (runLen < totalNeeded)
    {
        return foundation::unexpected(Status{StatusCode::NoSpaceLeft});
    }

    std::array<std::uint8_t, 11U> shortName{};
    MakeShortAlias83(utf8Name, runStart, shortName);
    const std::uint8_t checksum = ComputeShortNameChecksum(shortName);
    for (std::uint8_t i = 0U; i < lfnCount; ++i)
    {
        const std::uint8_t seq = static_cast<std::uint8_t>(lfnCount - i);
        const std::uint8_t order = (i == 0U) ? static_cast<std::uint8_t>(0x40U | seq) : seq;
        std::array<std::uint8_t, 32U> lfnRaw{};
        EncodeLfnEntry(order, checksum, std::span<const std::uint16_t>{ucs2.data(), ucs2Len},
                       static_cast<std::size_t>(seq - 1U) * 13U, lfnRaw);
        if (const Status wrSt = WriteDirSlot(dirCluster, runStart + i, lfnRaw, true); !wrSt.is_ok())
        {
            return foundation::unexpected(wrSt);
        }
    }

    DirEntryLocation loc{true,         dirCluster, runStart + lfnCount, runStart,  lfnCount,
                         firstCluster, fileSize,   attributes,          shortName, {}};
    (void)loc.utf8Name.assign(utf8Name);
    if (const Status wrSt = UpdateShortEntry(loc); !wrSt.is_ok())
    {
        return foundation::unexpected(wrSt);
    }
    return loc;
}

Status Fat32FileSystem::DeleteDirEntry(const DirEntryLocation& loc) noexcept
{
    std::array<std::uint8_t, 32U> deleted{};
    deleted[0] = 0xE5U;
    for (std::uint32_t s = loc.lfnStartSlot; s <= loc.shortSlotIndex; ++s)
    {
        if (const Status st = WriteDirSlot(loc.dirCluster, s, deleted, false); !st.is_ok())
        {
            return st;
        }
    }
    return Status::ok();
}

Status Fat32FileSystem::UpdateShortEntry(const DirEntryLocation& loc) noexcept
{
    std::array<std::uint8_t, 32U> raw{};
    std::memcpy(raw.data(), loc.shortName.data(), 11U);
    raw[11] = loc.attributes;
    foundation::write_little_endian_u16(raw.data() + 20U,
                                        static_cast<std::uint16_t>(loc.firstCluster >> 16U));
    foundation::write_little_endian_u16(raw.data() + 26U,
                                        static_cast<std::uint16_t>(loc.firstCluster & 0xFFFFU));
    foundation::write_little_endian_u32(raw.data() + 28U, loc.fileSize);
    return WriteDirSlot(loc.dirCluster, loc.shortSlotIndex, raw, true);
}

} // namespace gbx::kernel::virtual_file_system
