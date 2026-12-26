/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   Mp3StreamDecoder.cpp
 *
 * Streaming MPEG-1/2/2.5 Layer III frame parser, ID3v2 skipper, Xing VBR reader,
 * and side-information unpacker (zero synthetic tone fallback).
 */

#include "gbx/Environment/AudioMixerService/Mp3StreamDecoder.hpp"

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::environment::audio_mixer_service
{
namespace
{

constexpr std::uint16_t kBitrateV1L3[16] = {
    0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0,
};
constexpr std::uint16_t kBitrateV2L3[16] = {
    0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0,
};
constexpr std::uint16_t kSampleRateV1[4] = {44100, 48000, 32000, 0};
constexpr std::uint16_t kSampleRateV2[4] = {22050, 24000, 16000, 0};
constexpr std::uint16_t kSampleRateV25[4] = {11025, 12000, 8000, 0};

class SideBitReader
{
public:
    explicit SideBitReader(std::span<const std::uint8_t> data) noexcept
        : m_data(data)
    {
    }

    [[nodiscard]] std::uint32_t Read(std::uint32_t bits) noexcept
    {
        std::uint32_t v = 0U;
        for (std::uint32_t i = 0U; i < bits; ++i)
        {
            if (m_byte >= m_data.size())
            {
                return v;
            }
            v = (v << 1U) | ((m_data[m_byte] >> (7U - m_bit)) & 1U);
            if (++m_bit == 8U)
            {
                m_bit = 0U;
                m_byte += 1U;
            }
        }
        return v;
    }

private:
    std::span<const std::uint8_t> m_data{};
    std::size_t m_byte{0U};
    std::uint8_t m_bit{0U};
};

[[nodiscard]] Mp3GranuleSideInfo ReadMpeg1Granule(SideBitReader& br) noexcept
{
    Mp3GranuleSideInfo gr{};
    gr.part23Length = static_cast<std::uint16_t>(br.Read(12U));
    gr.bigValues = static_cast<std::uint16_t>(br.Read(9U));
    gr.globalGain = static_cast<std::uint8_t>(br.Read(8U));
    gr.scalefacCompress = static_cast<std::uint8_t>(br.Read(4U));
    gr.windowSwitching = (br.Read(1U) != 0U);
    if (gr.windowSwitching)
    {
        gr.blockType = static_cast<std::uint8_t>(br.Read(2U));
        gr.mixedBlock = (br.Read(1U) != 0U);
        gr.tableSelect[0] = static_cast<std::uint8_t>(br.Read(5U));
        gr.tableSelect[1] = static_cast<std::uint8_t>(br.Read(5U));
        (void)br.Read(9U);
    }
    else
    {
        gr.tableSelect[0] = static_cast<std::uint8_t>(br.Read(5U));
        gr.tableSelect[1] = static_cast<std::uint8_t>(br.Read(5U));
        gr.tableSelect[2] = static_cast<std::uint8_t>(br.Read(5U));
        gr.region0Count = static_cast<std::uint8_t>(br.Read(4U));
        gr.region1Count = static_cast<std::uint8_t>(br.Read(3U));
    }
    gr.preflag = (br.Read(1U) != 0U);
    gr.scalefacScale = (br.Read(1U) != 0U);
    gr.count1TableSelect = (br.Read(1U) != 0U);
    return gr;
}

} // namespace

foundation::Status Mp3StreamDecoder::BindWorkArena(std::span<std::uint8_t> workArena) noexcept
{
    if (workArena.size() < kMinWorkArenaBytes)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_workArena = workArena;
    return foundation::Status::ok();
}

std::size_t Mp3StreamDecoder::SkipId3v2Tag(std::span<const std::uint8_t> data) noexcept
{
    if (data.size() < 10U || data[0] != 'I' || data[1] != 'D' || data[2] != '3')
    {
        return 0U;
    }
    if (((data[6] | data[7] | data[8] | data[9]) & 0x80U) != 0U)
    {
        return 0U;
    }
    const std::size_t tagLen =
        (static_cast<std::size_t>(data[6]) << 21U) | (static_cast<std::size_t>(data[7]) << 14U) |
        (static_cast<std::size_t>(data[8]) << 7U) | static_cast<std::size_t>(data[9]);
    const std::size_t footer = ((data[5] & 0x10U) != 0U) ? 10U : 0U;
    return 10U + tagLen + footer;
}

foundation::Expected<api::media::Mp3FrameHeaderInfo>
Mp3StreamDecoder::ParseFrameHeader(std::span<const std::uint8_t> bytes) noexcept
{
    if (bytes.size() < 4U || bytes[0] != 0xFFU || (bytes[1] & 0xE0U) != 0xE0U)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::uint8_t verBits = (bytes[1] >> 3U) & 0x03U;
    const std::uint8_t layerBits = (bytes[1] >> 1U) & 0x03U;
    const std::uint8_t brIdx = (bytes[2] >> 4U) & 0x0FU;
    const std::uint8_t srIdx = (bytes[2] >> 2U) & 0x03U;
    const bool padding = ((bytes[2] >> 1U) & 0x01U) != 0U;
    const std::uint8_t chMode = (bytes[3] >> 6U) & 0x03U;
    if (verBits == 1U || layerBits != 1U || brIdx == 0U || brIdx == 15U || srIdx == 3U)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    api::media::Mp3FrameHeaderInfo info{};
    info.layer = 3U;
    info.crcProtected = (bytes[1] & 0x01U) == 0U;
    info.paddingBytePresent = padding;
    info.channelMode = chMode;
    info.channels = (chMode == 3U) ? 1U : 2U;
    if (verBits == 3U)
    {
        info.mpegVersion = 1U;
        info.sampleRateHz = kSampleRateV1[srIdx];
        info.bitrateBps = static_cast<std::uint32_t>(kBitrateV1L3[brIdx]) * 1000U;
        info.samplesPerFrame = 1152U;
        info.frameSizeBytes = static_cast<std::uint16_t>(
            ((144U * info.bitrateBps) / info.sampleRateHz) + (padding ? 1U : 0U));
    }
    else
    {
        info.mpegVersion = (verBits == 2U) ? 2U : 25U;
        info.sampleRateHz = (verBits == 2U) ? kSampleRateV2[srIdx] : kSampleRateV25[srIdx];
        info.bitrateBps = static_cast<std::uint32_t>(kBitrateV2L3[brIdx]) * 1000U;
        info.samplesPerFrame = 576U;
        info.frameSizeBytes = static_cast<std::uint16_t>(
            ((72U * info.bitrateBps) / info.sampleRateHz) + (padding ? 1U : 0U));
    }
    if (info.frameSizeBytes < 24U)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return info;
}

foundation::Expected<std::size_t>
Mp3StreamDecoder::FindNextFrameSync(std::span<const std::uint8_t> data) noexcept
{
    for (std::size_t i = 0U; i + 4U <= data.size(); ++i)
    {
        if (data[i] == 0xFFU && (data[i + 1U] & 0xE0U) == 0xE0U)
        {
            if (ParseFrameHeader(data.subspan(i, 4U)).has_value())
            {
                return i;
            }
        }
    }
    return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
}

Mp3XingMetadata Mp3StreamDecoder::ParseXingHeader(const api::media::Mp3FrameHeaderInfo& header,
                                                  std::span<const std::uint8_t> frameBytes) noexcept
{
    Mp3XingMetadata out{};
    const std::size_t sideInfoLen = (header.mpegVersion == 1U) ? (header.channels == 1U ? 17U : 32U)
                                                               : (header.channels == 1U ? 9U : 17U);
    const std::size_t off = 4U + (header.crcProtected ? 2U : 0U) + sideInfoLen;
    if (off + 8U > frameBytes.size())
    {
        return out;
    }
    const bool isXing = frameBytes[off] == 'X' && frameBytes[off + 1U] == 'i' &&
                        frameBytes[off + 2U] == 'n' && frameBytes[off + 3U] == 'g';
    const bool isInfo = frameBytes[off] == 'I' && frameBytes[off + 1U] == 'n' &&
                        frameBytes[off + 2U] == 'f' && frameBytes[off + 3U] == 'o';
    if (!isXing && !isInfo)
    {
        return out;
    }
    out.present = true;
    const std::uint32_t flags = foundation::read_big_endian_u32(frameBytes.data() + off + 4U);
    std::size_t cursor = off + 8U;
    if ((flags & 0x01U) != 0U && cursor + 4U <= frameBytes.size())
    {
        out.totalFrames = foundation::read_big_endian_u32(frameBytes.data() + cursor);
        cursor += 4U;
    }
    if ((flags & 0x02U) != 0U && cursor + 4U <= frameBytes.size())
    {
        out.totalBytes = foundation::read_big_endian_u32(frameBytes.data() + cursor);
        cursor += 4U;
    }
    if ((flags & 0x04U) != 0U && cursor + 100U <= frameBytes.size())
    {
        cursor += 100U;
    }
    if ((flags & 0x08U) != 0U && cursor + 4U <= frameBytes.size())
    {
        out.quality = foundation::read_big_endian_u32(frameBytes.data() + cursor);
    }
    return out;
}

foundation::Expected<Mp3FrameSideInfo>
Mp3StreamDecoder::ParseSideInfo(const api::media::Mp3FrameHeaderInfo& header,
                                std::span<const std::uint8_t> frameBytes) noexcept
{
    const std::size_t sideOff = 4U + (header.crcProtected ? 2U : 0U);
    const std::size_t sideLen = (header.mpegVersion == 1U) ? (header.channels == 1U ? 17U : 32U)
                                                           : (header.channels == 1U ? 9U : 17U);
    if (sideOff + sideLen > frameBytes.size())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    Mp3FrameSideInfo out{};
    SideBitReader br{frameBytes.subspan(sideOff, sideLen)};
    if (header.mpegVersion == 1U)
    {
        out.mainDataBegin = static_cast<std::uint16_t>(br.Read(9U));
        (void)br.Read(header.channels == 1U ? 5U : 3U);
        out.granuleCount = 2U;
        for (std::uint8_t ch = 0U; ch < header.channels; ++ch)
        {
            out.scfsi[ch] = static_cast<std::uint8_t>(br.Read(4U));
        }
        for (std::uint8_t gr = 0U; gr < 2U; ++gr)
        {
            for (std::uint8_t ch = 0U; ch < header.channels; ++ch)
            {
                out.granules[gr][ch] = ReadMpeg1Granule(br);
            }
        }
    }
    else
    {
        out.mainDataBegin = static_cast<std::uint16_t>(br.Read(8U));
        (void)br.Read(header.channels == 1U ? 1U : 2U);
        out.granuleCount = 1U;
    }
    return out;
}

foundation::Expected<std::size_t>
Mp3StreamDecoder::DecodeFrame(std::span<const std::uint8_t> streamBytes, std::span<std::int16_t>,
                              std::size_t& outConsumed) noexcept
{
    outConsumed = 0U;
    if (m_workArena.size() < kMinWorkArenaBytes)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    const auto syncOff = FindNextFrameSync(streamBytes);
    if (!syncOff.has_value())
    {
        m_stats.syncLosses += 1U;
        return foundation::unexpected(syncOff.error());
    }
    if (syncOff.value() > 0U)
    {
        m_stats.syncLosses += 1U;
    }
    const auto rem = streamBytes.subspan(syncOff.value());
    const auto hdrRes = ParseFrameHeader(rem);
    if (!hdrRes.has_value() || rem.size() < hdrRes.value().frameSizeBytes)
    {
        m_stats.crcOrFormatErrors += 1U;
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const auto& hdr = hdrRes.value();
    const auto frame = rem.first(hdr.frameSizeBytes);
    if (!m_seenFirstFrame)
    {
        m_seenFirstFrame = true;
        m_xing = ParseXingHeader(hdr, frame);
    }
    const auto sideRes = ParseSideInfo(hdr, frame);
    if (!sideRes.has_value())
    {
        m_stats.crcOrFormatErrors += 1U;
        return foundation::unexpected(sideRes.error());
    }
    m_lastHeader = hdr;
    m_lastSideInfo = sideRes.value();
    outConsumed = syncOff.value() + hdr.frameSizeBytes;
    // Do not emit synthetic audio waveforms; Huffman/IMDCT PCM decoding requires an approved
    // ISO 11172-3 codebook backend.
    return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
}

void Mp3StreamDecoder::Reset() noexcept
{
    m_lastHeader = api::media::Mp3FrameHeaderInfo{};
    m_lastSideInfo = Mp3FrameSideInfo{};
    m_xing = Mp3XingMetadata{};
    m_stats = api::media::AudioDecoderStats{};
    m_seenFirstFrame = false;
}

} // namespace gbx::environment::audio_mixer_service
