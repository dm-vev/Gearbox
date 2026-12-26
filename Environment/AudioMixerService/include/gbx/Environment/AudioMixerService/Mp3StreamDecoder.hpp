/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   Mp3StreamDecoder.hpp
 *
 * Streaming MPEG-1/2/2.5 Layer III container parser, ID3v2 skipper, Xing VBR
 * reader, and side-information unpacker backed by a caller-supplied work arena.
 *
 * Invariants:
 *   - Pure Layer 3 C++20 (-fno-exceptions -fno-rtti); zero static `.bss` > 2.5 KiB.
 *   - Zero heap allocation; never emits synthetic audio/noise for compressed frames.
 *   - Returns `StatusCode::NotSupported` for full Huffman-coded Layer III PCM decode
 *     until an approved ISO 11172-3 Huffman codebook backend is linked.
 */

#pragma once

#include <array>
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

/// @brief Unpacked ISO 11172-3 Layer III side-information granule descriptor.
struct Mp3GranuleSideInfo
{
    std::uint16_t part23Length{0U};
    std::uint16_t bigValues{0U};
    std::uint8_t globalGain{0U};
    std::uint8_t scalefacCompress{0U};
    bool windowSwitching{false};
    std::uint8_t blockType{0U};
    bool mixedBlock{false};
    std::array<std::uint8_t, 3U> tableSelect{};
    std::uint8_t region0Count{0U};
    std::uint8_t region1Count{0U};
    bool preflag{false};
    bool scalefacScale{false};
    bool count1TableSelect{false};
};

/// @brief Decoded frame-level MPEG-1 Layer III side information.
struct Mp3FrameSideInfo
{
    std::uint16_t mainDataBegin{0U};
    std::uint8_t granuleCount{0U};
    std::array<std::uint8_t, 2U> scfsi{};
    std::array<std::array<Mp3GranuleSideInfo, 2U>, 2U> granules{};
};

/// @brief Compact streaming MP3 frame/metadata decoder backed by caller memory.
class Mp3StreamDecoder
{
public:
    static constexpr std::size_t kMinWorkArenaBytes = 1024U;

    Mp3StreamDecoder() noexcept = default;

    /// @brief Binds a caller-allocated working buffer used for bitstream parsing.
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

    /// @brief Unpacks MPEG-1/2 Layer III side-information bytes from a synced frame.
    [[nodiscard]] static foundation::Expected<Mp3FrameSideInfo>
    ParseSideInfo(const api::media::Mp3FrameHeaderInfo& header,
                  std::span<const std::uint8_t> frameBytes) noexcept;

    /// @brief Synchronizes, parses header + Xing + side-info, and advances `outConsumed`.
    ///
    /// Does NOT synthesize fake audio waveforms: returns `StatusCode::NotSupported` for
    /// Huffman-compressed Layer III PCM decode until an approved codebook backend is attached.
    [[nodiscard]] foundation::Expected<std::size_t>
    DecodeFrame(std::span<const std::uint8_t> streamBytes, std::span<std::int16_t> outPcm,
                std::size_t& outConsumed) noexcept;

    [[nodiscard]] const api::media::Mp3FrameHeaderInfo& LastFrameInfo() const noexcept
    {
        return m_lastHeader;
    }
    [[nodiscard]] const Mp3FrameSideInfo& LastSideInfo() const noexcept { return m_lastSideInfo; }
    [[nodiscard]] const api::media::AudioDecoderStats& Stats() const noexcept { return m_stats; }
    [[nodiscard]] const Mp3XingMetadata& XingInfo() const noexcept { return m_xing; }
    void Reset() noexcept;

private:
    std::span<std::uint8_t> m_workArena{};
    api::media::Mp3FrameHeaderInfo m_lastHeader{};
    Mp3FrameSideInfo m_lastSideInfo{};
    Mp3XingMetadata m_xing{};
    api::media::AudioDecoderStats m_stats{};
    bool m_seenFirstFrame{false};
};

} // namespace gbx::environment::audio_mixer_service
