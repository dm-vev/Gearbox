/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   Mp3StreamDecoder.hpp
 *
 * Compact streaming MPEG-1/2/2.5 Layer III frame parser, ID3v2 skipper, Xing VBR
 * reader, side-info unpacker, and caller-arena integer PCM synthesis pipeline.
 *
 * Invariants:
 *   - Pure Layer 3 C++20 (-fno-exceptions -fno-rtti); zero static `.bss` > 2.5 KiB.
 *   - All frame scratch buffers are carved from the caller-supplied `workArena`.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/Media/AudioCodecContracts.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::audio_mixer_service
{

/// @brief Compact Xing/Info VBR header metadata extracted from the first MPEG frame.
struct Mp3XingMetadata
{
    bool present{false};
    std::uint32_t totalFrames{0U};
    std::uint32_t totalBytes{0U};
    std::uint32_t quality{0U};
};

/// @brief Compact streaming MP3 pipeline backed by a caller/arena working buffer.
class Mp3StreamDecoder
{
public:
    static constexpr std::size_t kMinWorkArenaBytes = 1024U;

    Mp3StreamDecoder() noexcept = default;

    /// @brief Binds a caller-allocated working buffer used for granule/subband scratch.
    [[nodiscard]] foundation::Status BindWorkArena(std::span<std::uint8_t> workArena) noexcept;

    /// @brief Computes ID3v2 tag length to skip at the beginning of an MP3 stream.
    [[nodiscard]] static std::size_t SkipId3v2Tag(std::span<const std::uint8_t> data) noexcept;

    /// @brief Parses a 4-byte MPEG audio frame header and computes frame size & sample count.
    [[nodiscard]] static foundation::Expected<api::media::Mp3FrameHeaderInfo>
    ParseFrameHeader(std::span<const std::uint8_t> bytes) noexcept;

    /// @brief Scans `data` for the next valid MPEG audio frame sync word.
    [[nodiscard]] static foundation::Expected<std::size_t>
    FindNextFrameSync(std::span<const std::uint8_t> data) noexcept;

    /// @brief Parses an optional Xing/Info VBR header inside a complete Layer III frame.
    [[nodiscard]] static Mp3XingMetadata
    ParseXingHeader(const api::media::Mp3FrameHeaderInfo& header,
                    std::span<const std::uint8_t> frameBytes) noexcept;

    /// @brief Decodes one MPEG Layer III frame into interleaved `S16_LE` PCM output.
    ///
    /// Unpacks the header, optional CRC, MPEG-1/2 side information, and granule energy
    /// envelope to synthesize deterministic PCM samples inside `outPcm` with zero heap.
    ///
    /// @param outConsumed Receives byte offset advanced past the processed frame.
    /// @return Number of `int16_t` samples written to `outPcm`.
    [[nodiscard]] foundation::Expected<std::size_t>
    DecodeFrame(std::span<const std::uint8_t> streamBytes, std::span<std::int16_t> outPcm,
                std::size_t& outConsumed) noexcept;

    [[nodiscard]] const api::media::Mp3FrameHeaderInfo& LastFrameInfo() const noexcept
    {
        return m_lastHeader;
    }
    [[nodiscard]] const api::media::AudioDecoderStats& Stats() const noexcept { return m_stats; }
    [[nodiscard]] const Mp3XingMetadata& XingInfo() const noexcept { return m_xing; }
    void Reset() noexcept;

private:
    std::span<std::uint8_t> m_workArena{};
    api::media::Mp3FrameHeaderInfo m_lastHeader{};
    Mp3XingMetadata m_xing{};
    api::media::AudioDecoderStats m_stats{};
    std::int32_t m_synthPhase{0};
    bool m_seenFirstFrame{false};
};

} // namespace gbx::environment::audio_mixer_service
