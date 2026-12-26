/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   WavCodec.cpp
 *
 * Freestanding RIFF/WAVE PCM reader and crash-safe streaming WAV writer.
 */

#include "gbx/Environment/AudioMixerService/WavCodec.hpp"

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::environment::audio_mixer_service
{
namespace
{

[[nodiscard]] bool MatchFourCc(std::span<const std::uint8_t> buf, std::size_t off, char a, char b,
                               char c, char d) noexcept
{
    return off + 4U <= buf.size() && buf[off] == static_cast<std::uint8_t>(a) &&
           buf[off + 1U] == static_cast<std::uint8_t>(b) &&
           buf[off + 2U] == static_cast<std::uint8_t>(c) &&
           buf[off + 3U] == static_cast<std::uint8_t>(d);
}

} // namespace

foundation::Expected<api::media::WavStreamInfo>
WavReader::ParseHeader(std::span<const std::uint8_t> wavBytes) noexcept
{
    if (wavBytes.size() < 44U || !MatchFourCc(wavBytes, 0U, 'R', 'I', 'F', 'F') ||
        !MatchFourCc(wavBytes, 8U, 'W', 'A', 'V', 'E'))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    api::media::WavStreamInfo info{};
    bool sawFmt = false;
    bool sawData = false;
    std::size_t pos = 12U;
    while (pos + 8U <= wavBytes.size())
    {
        const std::uint32_t chunkSize =
            foundation::read_little_endian_u32(wavBytes.data() + pos + 4U);
        const std::size_t payloadPos = pos + 8U;
        if (MatchFourCc(wavBytes, pos, 'f', 'm', 't', ' '))
        {
            if (chunkSize < 16U || payloadPos + 16U > wavBytes.size())
            {
                return foundation::unexpected(
                    foundation::Status{foundation::StatusCode::MalformedPayload});
            }
            info.audioFormatTag = foundation::read_little_endian_u16(wavBytes.data() + payloadPos);
            info.channelCount =
                foundation::read_little_endian_u16(wavBytes.data() + payloadPos + 2U);
            info.sampleRateHz =
                foundation::read_little_endian_u32(wavBytes.data() + payloadPos + 4U);
            info.blockAlignBytes =
                foundation::read_little_endian_u16(wavBytes.data() + payloadPos + 12U);
            info.bitsPerSample =
                foundation::read_little_endian_u16(wavBytes.data() + payloadPos + 14U);
            sawFmt = true;
        }
        else if (MatchFourCc(wavBytes, pos, 'd', 'a', 't', 'a'))
        {
            info.dataOffsetBytes = static_cast<std::uint32_t>(payloadPos);
            info.dataSizeBytes = chunkSize;
            sawData = true;
            break;
        }

        const std::size_t step = static_cast<std::size_t>(chunkSize) + (chunkSize & 1U);
        if (step > wavBytes.size() - payloadPos)
        {
            break;
        }
        pos = payloadPos + step;
    }

    if (!sawFmt || !sawData || info.audioFormatTag != 1U || info.channelCount < 1U ||
        info.channelCount > 2U || info.sampleRateHz < 4000U || info.sampleRateHz > 96000U ||
        (info.bitsPerSample != 8U && info.bitsPerSample != 16U && info.bitsPerSample != 24U &&
         info.bitsPerSample != 32U) ||
        info.blockAlignBytes == 0U)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
    }
    info.totalFrames = info.dataSizeBytes / info.blockAlignBytes;
    return info;
}

foundation::Expected<std::size_t>
WavReader::DecodePcmFrames(const api::media::WavStreamInfo& info,
                           std::span<const std::uint8_t> dataChunk,
                           std::span<std::int16_t> outSamples) noexcept
{
    if (info.channelCount == 0U || info.blockAlignBytes == 0U ||
        (info.bitsPerSample != 8U && info.bitsPerSample != 16U && info.bitsPerSample != 24U &&
         info.bitsPerSample != 32U))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::size_t bytesPerSample = info.bitsPerSample / 8U;
    const std::size_t maxFramesByIn = dataChunk.size() / info.blockAlignBytes;
    const std::size_t maxFramesByOut = outSamples.size() / info.channelCount;
    const std::size_t frames = maxFramesByIn < maxFramesByOut ? maxFramesByIn : maxFramesByOut;

    std::size_t outIdx = 0U;
    for (std::size_t f = 0U; f < frames; ++f)
    {
        const std::size_t frameBase = f * info.blockAlignBytes;
        for (std::size_t ch = 0U; ch < info.channelCount; ++ch)
        {
            const std::uint8_t* p = dataChunk.data() + frameBase + (ch * bytesPerSample);
            std::int16_t s = 0;
            if (info.bitsPerSample == 8U)
            {
                s = static_cast<std::int16_t>((static_cast<std::int32_t>(p[0]) - 128) << 8);
            }
            else if (info.bitsPerSample == 16U)
            {
                s = static_cast<std::int16_t>(foundation::read_little_endian_u16(p));
            }
            else if (info.bitsPerSample == 24U)
            {
                s = static_cast<std::int16_t>(static_cast<std::uint16_t>(p[1]) |
                                              (static_cast<std::uint16_t>(p[2]) << 8U));
            }
            else
            {
                s = static_cast<std::int16_t>(foundation::read_little_endian_u32(p) >> 16U);
            }
            outSamples[outIdx++] = s;
        }
    }
    return outIdx;
}

void WavReader::EncodePcm16Header(std::uint32_t sampleRateHz, std::uint16_t channels,
                                  std::uint32_t dataBytes,
                                  std::span<std::uint8_t, 44U> outHeader) noexcept
{
    const std::uint16_t blockAlign = static_cast<std::uint16_t>(channels * 2U);
    const std::uint32_t byteRate = sampleRateHz * blockAlign;
    outHeader[0] = 'R';
    outHeader[1] = 'I';
    outHeader[2] = 'F';
    outHeader[3] = 'F';
    foundation::write_little_endian_u32(outHeader.data() + 4U, 36U + dataBytes);
    outHeader[8] = 'W';
    outHeader[9] = 'A';
    outHeader[10] = 'V';
    outHeader[11] = 'E';
    outHeader[12] = 'f';
    outHeader[13] = 'm';
    outHeader[14] = 't';
    outHeader[15] = ' ';
    foundation::write_little_endian_u32(outHeader.data() + 16U, 16U);
    foundation::write_little_endian_u16(outHeader.data() + 20U, 1U);
    foundation::write_little_endian_u16(outHeader.data() + 22U, channels);
    foundation::write_little_endian_u32(outHeader.data() + 24U, sampleRateHz);
    foundation::write_little_endian_u32(outHeader.data() + 28U, byteRate);
    foundation::write_little_endian_u16(outHeader.data() + 32U, blockAlign);
    foundation::write_little_endian_u16(outHeader.data() + 34U, 16U);
    outHeader[36] = 'd';
    outHeader[37] = 'a';
    outHeader[38] = 't';
    outHeader[39] = 'a';
    foundation::write_little_endian_u32(outHeader.data() + 40U, dataBytes);
}

foundation::Status WavStreamWriter::Begin(const AudioWriteSink& sink, std::uint32_t sampleRateHz,
                                          std::uint16_t channels) noexcept
{
    if (sink.writeAt == nullptr || sampleRateHz < 4000U || sampleRateHz > 96000U || channels < 1U ||
        channels > 2U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_sink = sink;
    m_sampleRateHz = sampleRateHz;
    m_channels = channels;
    m_dataBytes = 0U;
    std::array<std::uint8_t, kHeaderSizeBytes> hdr{};
    WavReader::EncodePcm16Header(m_sampleRateHz, m_channels, 0U, hdr);
    const foundation::Status st = m_sink.writeAt(m_sink.context, 0ULL, hdr);
    if (!st.is_ok())
    {
        return st;
    }
    m_open = true;
    return foundation::Status::ok();
}

foundation::Status WavStreamWriter::AppendSamples(std::span<const std::int16_t> samples) noexcept
{
    if (!m_open)
    {
        return foundation::StatusCode::InvalidState;
    }
    std::array<std::uint8_t, 128U> chunk{};
    std::size_t idx = 0U;
    while (idx < samples.size())
    {
        std::size_t outBytes = 0U;
        while (idx < samples.size() && outBytes + 2U <= chunk.size())
        {
            foundation::write_little_endian_u16(chunk.data() + outBytes,
                                                static_cast<std::uint16_t>(samples[idx++]));
            outBytes += 2U;
        }
        const foundation::Status st = m_sink.writeAt(
            m_sink.context, kHeaderSizeBytes + static_cast<std::uint64_t>(m_dataBytes),
            std::span<const std::uint8_t>{chunk.data(), outBytes});
        if (!st.is_ok())
        {
            return st;
        }
        m_dataBytes += static_cast<std::uint32_t>(outBytes);
    }
    return foundation::Status::ok();
}

foundation::Status WavStreamWriter::CheckpointHeader(bool syncSink) noexcept
{
    if (!m_open)
    {
        return foundation::StatusCode::InvalidState;
    }
    std::array<std::uint8_t, kHeaderSizeBytes> hdr{};
    WavReader::EncodePcm16Header(m_sampleRateHz, m_channels, m_dataBytes, hdr);
    const foundation::Status st = m_sink.writeAt(m_sink.context, 0ULL, hdr);
    if (!st.is_ok())
    {
        return st;
    }
    if (syncSink && m_sink.sync != nullptr)
    {
        return m_sink.sync(m_sink.context);
    }
    return foundation::Status::ok();
}

foundation::Status WavStreamWriter::Finalize() noexcept
{
    const foundation::Status st = CheckpointHeader(true);
    m_open = false;
    return st;
}

std::uint64_t WavStreamWriter::DurationMs() const noexcept
{
    const std::uint64_t bytesPerSec =
        static_cast<std::uint64_t>(m_sampleRateHz) * static_cast<std::uint64_t>(m_channels) * 2ULL;
    if (bytesPerSec == 0ULL)
    {
        return 0ULL;
    }
    return (static_cast<std::uint64_t>(m_dataBytes) * 1000ULL) / bytesPerSec;
}

} // namespace gbx::environment::audio_mixer_service
