/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckAudioProbe.hpp
 *
 * Bounded VFS metadata reader and frame-aligned playback positions.
 */
#pragma once

#include "TDeckRadioAudioPump.hpp"
#include "gbx/Applications/MediaPlayer/MediaLiveAudioBinding.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include <algorithm>
#include <cstring>

namespace gbx::system_image::detail
{
class AudioProbe
{
    using Mp3 = environment::audio_mixer_service::Mp3StreamDecoder;
    using Flac = environment::audio_mixer_service::FlacDecoder;
    using Bytes = std::span<const std::uint8_t>;

public:
    AudioProbe(TDeckStorageClock& sc, kernel::virtual_file_system::VfsDescriptor fd,
               std::uint64_t size, std::span<std::uint8_t> buffer) noexcept
        : m_sc(sc)
        , m_fd(fd)
        , m_size(size)
        , m_buffer(buffer)
    {
    }

    bool Parse(ActiveAudioCodec codec, std::uint32_t positionMs, Flac& flac, bool listing) noexcept
    {
        const auto head = At(0U, 10U);
        if (head.empty())
        {
            return false;
        }
        if (codec == ActiveAudioCodec::Mp3)
        {
            return ParseMp3(head, positionMs, listing);
        }
        if (codec == ActiveAudioCodec::Flac)
        {
            return ParseFlac(head, positionMs, flac);
        }
        const auto info = environment::audio_mixer_service::WavReader::ParseHeader(head);
        if (codec != ActiveAudioCodec::Wav || !info.has_value() ||
            info->blockAlignBytes != info->channelCount * (info->bitsPerSample / 8U))
        {
            return false;
        }
        wav = *info;
        rate = wav.sampleRateHz;
        channels = wav.channelCount;
        frames = std::min(wav.totalFrames, (m_size - wav.dataOffsetBytes) / wav.blockAlignBytes);
        end = wav.dataOffsetBytes + frames * wav.blockAlignBytes;
        offset = wav.dataOffsetBytes + std::min(frames, Target(positionMs)) * wav.blockAlignBytes;
        return frames > 0U;
    }

    [[nodiscard]] std::uint32_t DurationMs() const noexcept
    {
        if (!rate || !frames || frames > UINT64_MAX / 1000U)
        {
            return 0U;
        }
        return static_cast<std::uint32_t>(
            std::clamp<std::uint64_t>(frames * 1000U / rate, 1U, UINT32_MAX));
    }
    using File = apps::media_player::MediaLibraryFile;
    void ReadTags(ActiveAudioCodec codec, File& file) noexcept;
    api::media::WavStreamInfo wav{};
    std::uint32_t rate{};
    std::size_t channels{};
    std::uint64_t offset{}, end{}, frames{}, discard{};

private:
    void ReadId3(File& file) noexcept;
    void ReadInfo(File& file) noexcept;
    void ReadComments(File& file, std::uint64_t start, std::uint64_t limit) noexcept;
    [[nodiscard]] std::uint64_t Target(std::uint32_t ms) const noexcept
    {
        return static_cast<std::uint64_t>(ms) * rate / 1000U;
    }

    Bytes At(std::uint64_t pos, std::size_t needed) noexcept
    {
        if (pos >= m_size || needed > m_size - pos)
        {
            return {};
        }
        if (pos < m_base || pos - m_base > m_used || m_used - (pos - m_base) < needed)
        {
            const auto n = m_sc.Vfs().Read(m_fd, VfsStorageFileAdapter::SystemCaller().processId,
                                           pos, m_buffer);
            m_base = pos;
            m_used = n.has_value() ? *n : 0U;
            if (m_used < needed)
            {
                return {};
            }
        }
        return m_buffer.first(m_used).subspan(static_cast<std::size_t>(pos - m_base));
    }

    bool ParseMp3(Bytes head, std::uint32_t ms, bool listing) noexcept
    {
        std::uint64_t cursor = Mp3::SkipId3v2Tag(head);
        const auto start = At(cursor, 4U);
        const auto first = Mp3::ParseFrameHeader(start);
        if (!first.has_value())
        {
            return false;
        }
        rate = first->sampleRateHz;
        channels = first->channels;
        end = m_size;
        if (m_size >= 128U)
        {
            const auto tail = At(m_size - 128U, 3U);
            if (!tail.empty() && std::memcmp(tail.data(), "TAG", 3U) == 0)
                end -= 128U;
        }
        const auto frame = At(cursor, first->frameSizeBytes);
        if (frame.empty() || cursor + first->frameSizeBytes > end)
            return false;
        const auto tag = Mp3::ParseXingHeader(*first, frame.first(first->frameSizeBytes));
        if (tag.totalFrames)
        {
            frames = static_cast<std::uint64_t>(tag.totalFrames) * first->samplesPerFrame;
            if (listing || Target(ms) >= frames)
            {
                offset = end;
                return true;
            }
        }
        const auto target = Target(ms);
        // Keep earlier validated frame boundaries to prime the Layer III bit reservoir.
        std::array<std::uint64_t, 12U> history{};
        std::uint64_t index = 0U;
        while (cursor < end)
        {
            const auto data = At(cursor, 4U);
            const auto h = Mp3::ParseFrameHeader(data);
            if (!h.has_value() || h->sampleRateHz != rate || h->channels != channels ||
                h->frameSizeBytes > end - cursor || h->samplesPerFrame != first->samplesPerFrame)
            {
                return false;
            }
            history[index % history.size()] = cursor;
            if (!listing && index == target / first->samplesPerFrame)
            {
                const auto begin = index - std::min<std::uint64_t>(index, history.size() - 1U);
                offset = history[begin % history.size()];
                discard = target - begin * first->samplesPerFrame;
                return true;
            }
            cursor += h->frameSizeBytes;
            ++index;
        }
        frames = index * first->samplesPerFrame;
        offset = end = cursor;
        return index != 0U;
    }

    bool ParseFlac(Bytes head, std::uint32_t ms, Flac& flac) noexcept
    {
        if (head.size() < 42U ||
            (foundation::read_big_endian_u32(head.data() + 4U) & 0x7FFFFFFFU) != 34U ||
            !flac.ParseStreamHeader(head.first(42U)).has_value())
        {
            return false;
        }
        const auto& info = flac.StreamInfo();
        rate = info.sampleRateHz;
        frames = info.totalSamples;
        channels = info.channels;
        if (!rate || info.bitsPerSample < 4U || info.bitsPerSample > 32U || !info.minBlockSize ||
            info.minBlockSize > info.maxBlockSize)
        {
            return false;
        }
        end = m_size;
        discard = Target(ms);
        std::uint64_t cursor = 4U, bestSample = 0U, bestOffset = 0U;
        for (unsigned block = 0; block < 128U; ++block)
        {
            const auto meta = At(cursor, 4U);
            if (meta.empty())
            {
                return false;
            }
            const auto type = meta[0];
            const auto size = foundation::read_big_endian_u32(meta.data()) & 0xFFFFFFU;
            cursor += 4U;
            if (size > m_size - cursor)
            {
                return false;
            }
            if ((type & 127U) == 3U && discard && size % 18U == 0U)
            {
                for (std::uint32_t i = 0U; i < size; i += 18U)
                {
                    const auto point = At(cursor + i, 18U);
                    if (point.empty())
                    {
                        return false;
                    }
                    const auto sample = foundation::read_big_endian_u64(point.data());
                    if (sample > bestSample && sample <= discard &&
                        foundation::read_big_endian_u16(point.data() + 16U))
                    {
                        bestSample = sample;
                        bestOffset = foundation::read_big_endian_u64(point.data() + 8U);
                    }
                }
            }
            cursor += size;
            if (type & 128U)
            {
                offset = cursor;
                if (frames && discard >= frames)
                {
                    offset = end;
                }
                else if (bestOffset && bestOffset < m_size - cursor)
                {
                    const auto candidate = At(cursor + bestOffset, 8U);
                    if (!candidate.empty() && candidate[0] == 255U && (candidate[1] & 254U) == 248U)
                    {
                        offset += bestOffset;
                        discard -= bestSample;
                    }
                }
                return cursor < m_size;
            }
        }
        return false;
    }

    TDeckStorageClock& m_sc;
    kernel::virtual_file_system::VfsDescriptor m_fd;
    std::uint64_t m_size, m_base{};
    std::span<std::uint8_t> m_buffer;
    std::size_t m_used{};
};
} // namespace gbx::system_image::detail
