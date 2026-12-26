/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   FlacDecoder.hpp
 *
 * Compact freestanding lossless FLAC frame decoder (`STREAMINFO`, `CONSTANT`,
 * `VERBATIM`, `FIXED` order 0..4, quantized `LPC` order 1..12, Rice/Golomb residuals,
 * stereo decorrelation, and frame CRC-16 verification) backed by caller-supplied
 * working memory.
 *
 * Invariants:
 *   - Pure Layer 3 C++20 (-fno-exceptions -fno-rtti); zero static `.bss` > 2.5 KiB.
 *   - Zero heap allocation; channel decode buffers live strictly inside `workArena`.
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

/// @brief Streaming FLAC lossless decoder using caller/arena-supplied working buffers.
class FlacDecoder
{
public:
    static constexpr std::size_t kMinWorkArenaBytes = 1024U;
    static constexpr std::uint8_t kMaxChannels = 2U;

    FlacDecoder() noexcept = default;

    /// @brief Binds a caller-allocated working span for per-channel int32 scratch samples.
    [[nodiscard]] foundation::Status BindWorkArena(std::span<std::uint8_t> workArena) noexcept;

    /// @brief Parses `fLaC` magic and metadata blocks, returning stream offset of first frame.
    [[nodiscard]] foundation::Expected<std::size_t>
    ParseStreamHeader(std::span<const std::uint8_t> data) noexcept;

    /// @brief Decodes one FLAC audio frame starting at `frameBytes[0]` into interleaved `S16_LE`.
    /// @param outConsumed Receives exact byte count consumed including CRC-16 trailer.
    /// @return Number of interleaved `int16_t` samples written into `outPcm`.
    [[nodiscard]] foundation::Expected<std::size_t>
    DecodeFrame(std::span<const std::uint8_t> frameBytes, std::span<std::int16_t> outPcm,
                std::size_t& outConsumed) noexcept;

    /// @brief Computes standard FLAC frame CRC-16 (polynomial `0x8005`).
    [[nodiscard]] static std::uint16_t ComputeCrc16(std::span<const std::uint8_t> bytes) noexcept;

    /// @brief Computes standard FLAC header CRC-8 (polynomial `0x07`).
    [[nodiscard]] static std::uint8_t ComputeCrc8(std::span<const std::uint8_t> bytes) noexcept;

    [[nodiscard]] const api::media::FlacStreamInfo& StreamInfo() const noexcept { return m_info; }
    [[nodiscard]] const api::media::AudioDecoderStats& Stats() const noexcept { return m_stats; }
    [[nodiscard]] std::size_t MaxBlockSamples() const noexcept { return m_maxScratchSamples; }

private:
    std::span<std::int32_t> m_chanScratch[kMaxChannels]{};
    std::size_t m_maxScratchSamples{0U};
    api::media::FlacStreamInfo m_info{};
    api::media::AudioDecoderStats m_stats{};
    bool m_headerParsed{false};
};

} // namespace gbx::environment::audio_mixer_service
