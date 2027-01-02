/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Microkernel Virtual File System (World0)
 * Module: GbxKernelVfs
 * File:   LittleFsMetadata.cpp
 *
 * LittleFS A/B superblock ping-pong commits, CRC32 verification, and wear leveling.
 */

#include "gbx/Kernel/VirtualFileSystem/LittleFsVolume.hpp"

#include <cstring>

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::kernel::virtual_file_system
{
namespace
{

using foundation::BinaryReader;
using foundation::BinaryWriter;
using foundation::Crc32;
using foundation::Status;
using foundation::StatusCode;

constexpr std::uint32_t kSuperblockMagic = 0x474C4653U; // "GLFS"
constexpr std::uint32_t kCommitMagic = 0x434F4D54U;     // "COMT"
constexpr std::uint16_t kFormatVersion = 1U;
constexpr std::size_t kCommitFooterBytes = 16U;

[[nodiscard]] Status DecodeSuperblockRecord(BinaryReader& reader,
                                            LittleFsVolume::FileRecord& outRec) noexcept
{
    const auto nodeType = reader.ReadU8();
    const auto blkCnt = reader.ReadU8();
    const auto pathLen = reader.ReadU8();
    const auto reserved = reader.ReadU8();
    const auto sizeBytes = reader.ReadU32();
    const auto dataCrc = reader.ReadU32();
    if (!nodeType.has_value() || !blkCnt.has_value() || !pathLen.has_value() ||
        !reserved.has_value() || !sizeBytes.has_value() || !dataCrc.has_value() ||
        blkCnt.value() > LittleFsVolume::kMaxBlocksPerFile || pathLen.value() == 0U ||
        pathLen.value() > LittleFsVolume::kMaxPathBytes)
    {
        return StatusCode::CheckpointCorrupt;
    }
    outRec = LittleFsVolume::FileRecord{};
    outRec.used = true;
    outRec.nodeType = static_cast<GbxNodeType>(nodeType.value());
    outRec.blockCount = blkCnt.value();
    outRec.pathLen = pathLen.value();
    outRec.sizeBytes = sizeBytes.value();
    outRec.dataCrc32 = dataCrc.value();
    outRec.blocks.fill(LittleFsVolume::kInvalidBlock);
    for (std::size_t b = 0U; b < LittleFsVolume::kMaxBlocksPerFile; ++b)
    {
        const auto blk = reader.ReadU16();
        if (!blk.has_value())
        {
            return StatusCode::CheckpointCorrupt;
        }
        outRec.blocks[b] = blk.value();
    }
    const auto pathBytes = reader.SliceBytes(outRec.pathLen);
    if (!pathBytes.has_value())
    {
        return StatusCode::CheckpointCorrupt;
    }
    std::memcpy(outRec.path.data(), pathBytes.value().data(), outRec.pathLen);
    return Status::ok();
}

[[nodiscard]] bool EncodeSuperblockRecord(BinaryWriter& writer,
                                          const LittleFsVolume::FileRecord& rec) noexcept
{
    bool ok = writer.WriteU8(static_cast<std::uint8_t>(rec.nodeType)).is_ok() &&
              writer.WriteU8(rec.blockCount).is_ok() && writer.WriteU8(rec.pathLen).is_ok() &&
              writer.WriteU8(0U).is_ok() && writer.WriteU32(rec.sizeBytes).is_ok() &&
              writer.WriteU32(rec.dataCrc32).is_ok();
    for (std::size_t b = 0U; b < LittleFsVolume::kMaxBlocksPerFile && ok; ++b)
    {
        ok = writer.WriteU16(rec.blocks[b]).is_ok();
    }
    if (ok)
    {
        const auto pathSpan = std::span<const std::uint8_t>{
            reinterpret_cast<const std::uint8_t*>(rec.path.data()), rec.pathLen};
        ok = writer.WriteBytes(pathSpan).is_ok();
    }
    return ok;
}

} // namespace

bool LittleFsVolume::NormalizeRelativePath(std::string_view raw,
                                           std::array<char, kMaxPathBytes>& outBuf,
                                           std::uint8_t& outLen) noexcept
{
    while (!raw.empty() && raw.front() == '/')
    {
        raw.remove_prefix(1U);
    }
    while (!raw.empty() && raw.back() == '/')
    {
        raw.remove_suffix(1U);
    }
    if (raw.size() > kMaxPathBytes)
    {
        return false;
    }
    outBuf.fill('\0');
    if (!raw.empty())
    {
        std::memcpy(outBuf.data(), raw.data(), raw.size());
    }
    outLen = static_cast<std::uint8_t>(raw.size());
    return true;
}

bool LittleFsVolume::IsDirectChild(std::string_view dirPath, std::string_view entryPath,
                                   std::string_view& outChildName) noexcept
{
    if (entryPath.empty())
    {
        return false;
    }
    if (dirPath.empty())
    {
        if (entryPath.find('/') != std::string_view::npos)
        {
            return false;
        }
        outChildName = entryPath;
        return true;
    }
    if (entryPath.size() <= dirPath.size() + 1U || !entryPath.starts_with(dirPath) ||
        entryPath[dirPath.size()] != '/')
    {
        return false;
    }
    const std::string_view rest = entryPath.substr(dirPath.size() + 1U);
    if (rest.empty() || rest.find('/') != std::string_view::npos)
    {
        return false;
    }
    outChildName = rest;
    return true;
}

Status LittleFsVolume::Format(hardware::abstract::IBlockStorageDevice& flashDevice) noexcept
{
    const auto geom = flashDevice.geometry();
    if (geom.block_size_bytes != kBlockSizeBytes || geom.total_blocks < kMinBlocks)
    {
        return StatusCode::InvalidArgument;
    }
    m_device = &flashDevice;
    m_totalBlocks = static_cast<std::uint32_t>(
        (geom.total_blocks > kMaxBlocks) ? kMaxBlocks : geom.total_blocks);
    m_handles.fill(OpenHandle{});
    m_state = SuperblockImage{};
    m_state.totalBlocks = m_totalBlocks;
    m_state.revision = 0ULL;
    m_activeSuperblock = 1U;
    if (const Status erSt = flashDevice.erase_blocks(0U, 2U); !erSt.is_ok())
    {
        m_device = nullptr;
        return erSt;
    }
    if (const Status comSt = CommitSuperblock(m_state); !comSt.is_ok())
    {
        m_device = nullptr;
        return comSt;
    }
    m_mounted = true;
    return Status::ok();
}

Status LittleFsVolume::DecodeSuperblock(SuperblockImage& outImg) noexcept
{
    const std::size_t footerOffset = kBlockSizeBytes - kCommitFooterBytes;
    BinaryReader footerReader{
        std::span<const std::uint8_t>{m_sectorScratch.data() + footerOffset, kCommitFooterBytes}};
    const auto commitMagic = footerReader.ReadU32();
    const auto footerRev = footerReader.ReadU64();
    const auto storedCrc = footerReader.ReadU32();
    if (!commitMagic.has_value() || !footerRev.has_value() || !storedCrc.has_value() ||
        commitMagic.value() != kCommitMagic)
    {
        return StatusCode::ChecksumMismatch;
    }
    const std::uint32_t calcCrc =
        Crc32::Compute(std::span<const std::uint8_t>{m_sectorScratch.data(), footerOffset});
    if (calcCrc != storedCrc.value())
    {
        return StatusCode::ChecksumMismatch;
    }

    BinaryReader reader{std::span<const std::uint8_t>{m_sectorScratch.data(), footerOffset}};
    const auto magic = reader.ReadU32();
    const auto version = reader.ReadU16();
    const auto blockSize = reader.ReadU16();
    const auto totalBlocks = reader.ReadU32();
    const auto rev = reader.ReadU64();
    const auto totalErases = reader.ReadU32();
    const auto entryCount = reader.ReadU32();
    if (!magic.has_value() || !version.has_value() || !blockSize.has_value() ||
        !totalBlocks.has_value() || !rev.has_value() || !totalErases.has_value() ||
        !entryCount.has_value() || magic.value() != kSuperblockMagic ||
        version.value() != kFormatVersion || blockSize.value() != kBlockSizeBytes ||
        totalBlocks.value() != m_totalBlocks || rev.value() != footerRev.value() ||
        entryCount.value() > kMaxEntries)
    {
        return StatusCode::CheckpointCorrupt;
    }

    outImg = SuperblockImage{};
    outImg.revision = rev.value();
    outImg.totalBlocks = totalBlocks.value();
    outImg.totalErases = totalErases.value();
    for (std::uint32_t i = 0U; i < entryCount.value(); ++i)
    {
        if (const Status st = DecodeSuperblockRecord(reader, outImg.entries[i]); !st.is_ok())
        {
            return st;
        }
    }
    for (std::uint32_t b = 0U; b < outImg.totalBlocks; ++b)
    {
        const auto ec = reader.ReadU16();
        if (!ec.has_value())
        {
            return StatusCode::CheckpointCorrupt;
        }
        outImg.eraseCounts[b] = ec.value();
    }
    return Status::ok();
}

Status LittleFsVolume::CommitSuperblock(const SuperblockImage& nextImg) noexcept
{
    if (m_device == nullptr)
    {
        return StatusCode::InvalidState;
    }
    const std::uint8_t targetSlot = static_cast<std::uint8_t>(m_activeSuperblock ^ 1U);
    SuperblockImage staged = nextImg;
    staged.revision = m_state.revision + 1ULL;
    if (staged.eraseCounts[targetSlot] < 0xFFFFU)
    {
        ++staged.eraseCounts[targetSlot];
    }
    ++staged.totalErases;

    std::uint32_t activeCount = 0U;
    for (const FileRecord& rec : staged.entries)
    {
        activeCount += rec.used ? 1U : 0U;
    }

    m_sectorScratch.fill(0xFFU);
    const std::size_t footerOffset = kBlockSizeBytes - kCommitFooterBytes;
    BinaryWriter writer{std::span<std::uint8_t>{m_sectorScratch.data(), footerOffset}};
    bool ok =
        writer.WriteU32(kSuperblockMagic).is_ok() && writer.WriteU16(kFormatVersion).is_ok() &&
        writer.WriteU16(static_cast<std::uint16_t>(kBlockSizeBytes)).is_ok() &&
        writer.WriteU32(staged.totalBlocks).is_ok() && writer.WriteU64(staged.revision).is_ok() &&
        writer.WriteU32(staged.totalErases).is_ok() && writer.WriteU32(activeCount).is_ok();
    for (const FileRecord& rec : staged.entries)
    {
        if (ok && rec.used)
        {
            ok = EncodeSuperblockRecord(writer, rec);
        }
    }
    for (std::uint32_t b = 0U; b < staged.totalBlocks && ok; ++b)
    {
        ok = writer.WriteU16(staged.eraseCounts[b]).is_ok();
    }
    if (!ok)
    {
        return StatusCode::BufferTooSmall;
    }

    const std::uint32_t payloadCrc =
        Crc32::Compute(std::span<const std::uint8_t>{m_sectorScratch.data(), footerOffset});
    BinaryWriter footerWriter{
        std::span<std::uint8_t>{m_sectorScratch.data() + footerOffset, kCommitFooterBytes}};
    if (!footerWriter.WriteU32(kCommitMagic).is_ok() ||
        !footerWriter.WriteU64(staged.revision).is_ok() ||
        !footerWriter.WriteU32(payloadCrc).is_ok())
    {
        return StatusCode::InternalError;
    }

    if (const Status wrSt = m_device->write_blocks(targetSlot, 1U, m_sectorScratch); !wrSt.is_ok())
    {
        return wrSt;
    }
    if (const Status flSt = m_device->flush(); !flSt.is_ok())
    {
        return flSt;
    }
    m_state = staged;
    m_activeSuperblock = targetSlot;
    return Status::ok();
}

Status LittleFsVolume::FormatIfErased(hardware::abstract::IBlockStorageDevice& device) noexcept
{
    const auto geom = device.geometry();
    if (m_mounted || geom.block_size_bytes != kBlockSizeBytes || geom.total_blocks < kMinBlocks ||
        geom.total_blocks > kMaxBlocks)
    {
        return StatusCode::InvalidState;
    }
    for (std::uint32_t block = 0U; block < geom.total_blocks; ++block)
    {
        if (const auto st = device.read_blocks(block, 1U, m_sectorScratch); !st.is_ok())
        {
            return st;
        }
        for (auto byte : m_sectorScratch)
        {
            if (byte != 0xFFU)
            {
                return StatusCode::CheckpointCorrupt;
            }
        }
    }
    return Format(device);
}

} // namespace gbx::kernel::virtual_file_system
