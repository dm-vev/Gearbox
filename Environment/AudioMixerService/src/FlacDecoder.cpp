/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   FlacDecoder.cpp
 *
 * Lossless FLAC stream header parser, CRC-8/CRC-16 verifiers, and frame decoder
 * coordinating per-channel subframes and stereo decorrelation inside caller memory.
 */

#include "gbx/Environment/AudioMixerService/FlacDecoder.hpp"

#include "FlacInternal.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::environment::audio_mixer_service
{
namespace
{

[[nodiscard]] std::uint32_t DecodeBlockSizeCode(std::uint8_t code,
                                                flac_detail::FlacBitReader& br) noexcept
{
    if (code == 1U)
    {
        return 192U;
    }
    if (code >= 2U && code <= 5U)
    {
        return 576U << (code - 2U);
    }
    if (code >= 8U && code <= 15U)
    {
        return 256U << (code - 8U);
    }
    std::uint32_t v = 0U;
    if (code == 6U && br.ReadUnsigned(8U, v))
    {
        return v + 1U;
    }
    if (code == 7U && br.ReadUnsigned(16U, v))
    {
        return v + 1U;
    }
    return 0U;
}

void WriteInterleavedSamples(std::span<const std::int32_t> ch0, std::span<const std::int32_t> ch1,
                             std::uint32_t chAssign, std::uint8_t chCount,
                             std::span<std::int16_t> outPcm) noexcept
{
    for (std::size_t i = 0U; i < ch0.size(); ++i)
    {
        std::int32_t left = ch0[i];
        std::int32_t right = (chCount == 2U) ? ch1[i] : left;
        if (chAssign == 8U)
        {
            right = left - right;
        }
        else if (chAssign == 9U)
        {
            left = left + right;
        }
        else if (chAssign == 10U)
        {
            const std::int32_t mid = (left * 2) + (right & 1);
            left = (mid + right) >> 1;
            right = (mid - right) >> 1;
        }
        outPcm[i * chCount] = static_cast<std::int16_t>(left);
        if (chCount == 2U)
        {
            outPcm[(i * chCount) + 1U] = static_cast<std::int16_t>(right);
        }
    }
}

} // namespace

std::uint8_t FlacDecoder::ComputeCrc8(std::span<const std::uint8_t> bytes) noexcept
{
    std::uint8_t crc = 0U;
    for (const std::uint8_t b : bytes)
    {
        crc ^= b;
        for (int i = 0; i < 8; ++i)
        {
            crc = static_cast<std::uint8_t>((crc & 0x80U) ? ((crc << 1U) ^ 0x07U) : (crc << 1U));
        }
    }
    return crc;
}

std::uint16_t FlacDecoder::ComputeCrc16(std::span<const std::uint8_t> bytes) noexcept
{
    std::uint16_t crc = 0U;
    for (const std::uint8_t b : bytes)
    {
        crc ^= static_cast<std::uint16_t>(b) << 8U;
        for (int i = 0; i < 8; ++i)
        {
            crc =
                static_cast<std::uint16_t>((crc & 0x8000U) ? ((crc << 1U) ^ 0x8005U) : (crc << 1U));
        }
    }
    return crc;
}

foundation::Status FlacDecoder::BindWorkArena(std::span<std::uint8_t> workArena) noexcept
{
    if (workArena.size() < kMinWorkArenaBytes)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const auto aligned = (reinterpret_cast<std::uintptr_t>(workArena.data()) + 3U) &
                         ~static_cast<std::uintptr_t>(3U);
    const auto skip =
        static_cast<std::size_t>(aligned - reinterpret_cast<std::uintptr_t>(workArena.data()));
    if (skip >= workArena.size())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const std::size_t totalInts = (workArena.size() - skip) / sizeof(std::int32_t);
    m_maxScratchSamples = totalInts / kMaxChannels;
    auto* base = reinterpret_cast<std::int32_t*>(workArena.data() + skip);
    m_chanScratch[0] = std::span<std::int32_t>{base, m_maxScratchSamples};
    m_chanScratch[1] = std::span<std::int32_t>{base + m_maxScratchSamples, m_maxScratchSamples};
    return foundation::Status::ok();
}

foundation::Expected<std::size_t>
FlacDecoder::ParseStreamHeader(std::span<const std::uint8_t> data) noexcept
{
    if (data.size() < 42U || data[0] != 'f' || data[1] != 'L' || data[2] != 'a' || data[3] != 'C')
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    std::size_t pos = 4U;
    bool sawStreamInfo = false;
    while (pos + 4U <= data.size())
    {
        const bool isLast = (data[pos] & 0x80U) != 0U;
        const std::uint8_t type = data[pos] & 0x7FU;
        const std::uint32_t len = (static_cast<std::uint32_t>(data[pos + 1U]) << 16U) |
                                  (static_cast<std::uint32_t>(data[pos + 2U]) << 8U) |
                                  data[pos + 3U];
        pos += 4U;
        if (pos + len > data.size())
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::MalformedPayload});
        }
        if (type == 0U && len >= 34U)
        {
            const std::uint8_t* p = data.data() + pos;
            m_info.minBlockSize = foundation::read_big_endian_u16(p);
            m_info.maxBlockSize = foundation::read_big_endian_u16(p + 2U);
            m_info.sampleRateHz = (static_cast<std::uint32_t>(p[10]) << 12U) |
                                  (static_cast<std::uint32_t>(p[11]) << 4U) | (p[12] >> 4U);
            m_info.channels = static_cast<std::uint8_t>(((p[12] >> 1U) & 0x07U) + 1U);
            m_info.bitsPerSample =
                static_cast<std::uint8_t>((((p[12] & 1U) << 4U) | (p[13] >> 4U)) + 1U);
            m_info.totalSamples = (static_cast<std::uint64_t>(p[13] & 0x0FU) << 32U) |
                                  foundation::read_big_endian_u32(p + 14U);
            sawStreamInfo = true;
        }
        pos += len;
        if (isLast)
        {
            break;
        }
    }
    if (!sawStreamInfo || m_info.channels > kMaxChannels)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
    }
    m_headerParsed = true;
    return pos;
}

foundation::Expected<std::size_t> FlacDecoder::DecodeFrame(std::span<const std::uint8_t> frameBytes,
                                                           std::span<std::int16_t> outPcm,
                                                           std::size_t& outConsumed) noexcept
{
    outConsumed = 0U;
    if (m_maxScratchSamples == 0U || frameBytes.size() < 8U || frameBytes[0] != 0xFFU ||
        (frameBytes[1] & 0xFEU) != 0xF8U)
    {
        m_stats.syncLosses += 1U;
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    flac_detail::FlacBitReader br{frameBytes};
    std::uint32_t sync = 0U, bsCode = 0U, srCode = 0U, chAssign = 0U, bpsCode = 0U, rsv = 0U;
    std::uint64_t frameNum = 0ULL;
    if (!br.ReadUnsigned(16U, sync) || !br.ReadUnsigned(4U, bsCode) ||
        !br.ReadUnsigned(4U, srCode) || !br.ReadUnsigned(4U, chAssign) ||
        !br.ReadUnsigned(3U, bpsCode) || !br.ReadBit(rsv) || !br.ReadUtf8Number(frameNum))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::uint32_t blockSize = DecodeBlockSizeCode(static_cast<std::uint8_t>(bsCode), br);
    std::uint32_t srSkip = 0U;
    if (srCode == 12U && !br.ReadUnsigned(8U, srSkip))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    if ((srCode == 13U || srCode == 14U) && !br.ReadUnsigned(16U, srSkip))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    std::uint32_t rxCrc8 = 0U;
    const std::size_t hdrEnd = br.ByteOffset();
    if (!br.ReadUnsigned(8U, rxCrc8) || ComputeCrc8(frameBytes.first(hdrEnd)) != rxCrc8)
    {
        m_stats.crcOrFormatErrors += 1U;
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::uint8_t chCount = (chAssign <= 7U) ? static_cast<std::uint8_t>(chAssign + 1U) : 2U;
    const std::uint32_t bps =
        (bpsCode == 0U && m_headerParsed) ? m_info.bitsPerSample : (bpsCode == 1U ? 8U : 16U);
    if (chCount > kMaxChannels || blockSize == 0U || blockSize > m_maxScratchSamples ||
        outPcm.size() < static_cast<std::size_t>(blockSize) * chCount)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    for (std::uint8_t ch = 0U; ch < chCount; ++ch)
    {
        const bool extraBit = (chAssign == 8U && ch == 1U) || (chAssign == 9U && ch == 0U) ||
                              (chAssign == 10U && ch == 1U);
        if (!flac_detail::DecodeSubframe(br, blockSize, bps + (extraBit ? 1U : 0U),
                                         m_chanScratch[ch].first(blockSize)))
        {
            m_stats.crcOrFormatErrors += 1U;
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::MalformedPayload});
        }
    }
    br.AlignToByte();
    const std::size_t crcPos = br.ByteOffset();
    if (crcPos + 2U > frameBytes.size() ||
        ComputeCrc16(frameBytes.first(crcPos)) !=
            foundation::read_big_endian_u16(frameBytes.data() + crcPos))
    {
        m_stats.crcOrFormatErrors += 1U;
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    outConsumed = crcPos + 2U;
    WriteInterleavedSamples(m_chanScratch[0].first(blockSize), m_chanScratch[1].first(blockSize),
                            chAssign, chCount, outPcm);
    m_stats.framesDecoded += 1ULL;
    m_stats.samplesProduced += blockSize;
    return static_cast<std::size_t>(blockSize) * chCount;
}

} // namespace gbx::environment::audio_mixer_service
