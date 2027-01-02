/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   BootImage.cpp
 *
 * Read-only ESP image inspection with payload CRC, segment XOR and optional appended SHA.
 */
#include "gbx/Bootloader/BootImage.hpp"
#include "gbx/Bootloader/BootCrypto.hpp"
#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::bootloader::esp32s3
{
constexpr u32 kEspDramEnd = 0x3FCE0000;
constexpr u32 kEspIramEnd = 0x403DC000;

static bool RangesOverlap(u32 aStart, u32 aEnd, u32 bStart, u32 bEnd) noexcept
{
    return aStart < bEnd && bStart < aEnd;
}

bool IsIromAddr(u32 addr, u32 len) noexcept
{
    return addr >= kEspIromBase && addr < kEspIromEnd && len <= (kEspIromEnd - addr);
}

bool IsDromAddr(u32 addr, u32 len) noexcept
{
    return addr >= kEspDromBase && addr < kEspDromEnd && len <= (kEspDromEnd - addr);
}

static bool IsSafeRamSegment(u32 addr, u32 len) noexcept
{
    if (len == 0 || len > (0xFFFFFFFF - addr))
    {
        return false;
    }

    const u32 end = addr + len;
    if (addr >= kEspIramBase && end <= kEspIramEnd)
    {
        return !RangesOverlap(addr, end, kEspIramStage2Start, kEspIramStage2End);
    }

    if (addr >= kEspDramBase && end <= kEspDramEnd)
    {
        return !RangesOverlap(addr, end, kEspDramStage2Start, kEspDramStage2End);
    }

    return false;
}

bool ValidHeader(std::span<const u8> header) noexcept
{
    if (header.size() < kEspImageHeaderBytes || header[0] != kEspImageMagic || !header[1] ||
        header[1] > 16U || foundation::read_little_endian_u16(header.data() + 12) != 9U ||
        header[23] > 1U)
        return false;
    const u32 entry = foundation::read_little_endian_u32(header.data() + 4);
    return IsIromAddr(entry, 1) || (entry >= kEspIramBase && IsSafeRamSegment(entry, 1));
}

u32 FirmwareVersion(std::span<const u8> prefix) noexcept
{
    if (!ValidHeader(prefix) || prefix.size() < 40 ||
        !IsDromAddr(foundation::read_little_endian_u32(prefix.data() + 24), 8) ||
        foundation::read_little_endian_u32(prefix.data() + 28) < 8 ||
        foundation::read_little_endian_u32(prefix.data() + 32) != kVersionMagic)
        return 0;
    return foundation::read_little_endian_u32(prefix.data() + 36);
}

namespace
{
using foundation::Crc32;
struct Reader
{
    IBootFlashStorage& flash;
    u32 base;
    u32 limit;
    void (*feed)(void*) noexcept;
    void* context;
    u32 pos{};
    u32 crc{Crc32::kInitialSeed};
    Sha256 sha{};
    bool hash{};
    u8 checksum{0xEF};

    [[nodiscard]] Status Read(u8* dst, u32 count) noexcept
    {
        if (count > limit - pos)
            return StatusCode::InvalidElfHeader;
        const auto st = flash.Read(base + pos, dst, count);
        if (!st.is_ok())
            return st;
        pos += count;
        crc = Crc32::Update(crc, {dst, count});
        if (hash)
            sha.Update(dst, count);
        return Status::ok();
    }

    [[nodiscard]] Status Segment(ChainloadValidation& info, bool& executable) noexcept
    {
        alignas(4) u8 buf[256]{};
        if (const auto st = Read(buf, kEspSegmentHeaderBytes); !st.is_ok())
            return st;
        const u32 addr = foundation::read_little_endian_u32(buf);
        const u32 len = foundation::read_little_endian_u32(buf + 4);
        const bool xip = IsIromAddr(addr, len) || IsDromAddr(addr, len);
        if (!len || len > limit - pos || (len & 3U) != 0 ||
            (xip && (((base + pos) ^ addr) & (kFlashMmuPageBytes - 1)) != 0) ||
            (!xip && addr && !IsSafeRamSegment(addr, len)))
            return StatusCode::InvalidElfHeader;
        if (addr && info.entryAddr >= addr && info.entryAddr - addr < len)
            executable = true;
        for (u32 rem = len; rem;)
        {
            if (feed && ((len - rem) % 4096U) == 0)
                feed(context);
            const u32 n = rem < sizeof(buf) ? rem : sizeof(buf);
            if (const auto st = Read(buf, n); !st.is_ok())
                return st;
            if (pos - n == 32 && IsDromAddr(addr, len) && len >= 8 &&
                foundation::read_little_endian_u32(buf) == kVersionMagic)
                info.version = foundation::read_little_endian_u32(buf + 4);
            for (u32 i = 0; i < n; ++i)
                checksum ^= buf[i];
            rem -= n;
        }
        return Status::ok();
    }
};
} // namespace

Status InspectImage(IBootFlashStorage& flash, u32 offset, u32 limit, ChainloadValidation& out,
                    void (*feed)(void*) noexcept, void* context) noexcept
{
    out = {};
    if (limit < kMinImageBytes || !IsRangeInPartition(flash.TotalBytes(), offset, limit))
        return StatusCode::OutOfRange;
    Reader reader{flash, offset, limit, feed, context};
    u8 header[kEspImageHeaderBytes]{};
    if (const auto st = reader.Read(header, sizeof(header)); !st.is_ok())
        return st;
    if (!ValidHeader(header))
        return StatusCode::InvalidElfHeader;
    reader.hash = header[23] != 0;
    if (reader.hash)
    {
        reader.sha.Reset();
        reader.sha.Update(header, sizeof(header));
    }
    ChainloadValidation info{};
    info.entryAddr = foundation::read_little_endian_u32(header + 4);
    info.segmentCount = header[1];
    bool executable = false;
    for (u8 i = 0; i < info.segmentCount; ++i)
    {
        if (const auto st = reader.Segment(info, executable); !st.is_ok())
            return st;
    }
    if (!executable)
        return StatusCode::InvalidElfHeader;
    const u32 pad = 16U - (reader.pos & 15U);
    if (const auto st = reader.Read(header, pad); !st.is_ok())
        return st;
    if (header[pad - 1] != reader.checksum)
        return StatusCode::ChecksumMismatch;
    if (reader.hash)
    {
        Sha256Digest expected{}, actual{};
        reader.sha.Finalize(actual);
        reader.hash = false;
        if (const auto st = reader.Read(expected.data(), expected.size()); !st.is_ok())
            return st;
        if (!DigestEquals(actual, expected))
            return StatusCode::ChecksumMismatch;
    }
    info.totalImageBytes = reader.pos;
    info.checksumValid = true;
    info.crc32 = Crc32::Finalize(reader.crc);
    out = info;
    return Status::ok();
}
} // namespace gbx::bootloader::esp32s3
