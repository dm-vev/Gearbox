/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMedia
 * File:   AudioCodecContracts.hpp
 *
 * Shared freestanding data contracts for streaming WAV, MP3, and FLAC codecs,
 * synthesized alert-tone melodies, and voice-recorder telemetry.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-width POD structs suitable for zero-heap stack and arena transfer.
 */

#pragma once

#include <cstddef>
#include <cstdint>

namespace gbx::api::media
{

/// @brief Extended codec identifiers covering lossless FLAC alongside core media formats.
enum class ExtendedAudioCodec : std::uint8_t
{
    Unknown = 0U,
    PcmWav = 1U,
    Mp3Layer3 = 2U,
    FlacLossless = 3U,
    OpusOgg = 4U,
};

/// @brief Decoded RIFF/WAVE stream header metadata.
struct WavStreamInfo
{
    std::uint32_t sampleRateHz{0U};    ///< Playback sample rate in Hz (e.g., 16000, 44100, 48000).
    std::uint32_t dataOffsetBytes{0U}; ///< Byte offset where raw PCM sample data begins.
    std::uint32_t dataSizeBytes{0U};   ///< Total payload byte length of the `data` chunk.
    std::uint16_t audioFormatTag{0U};  ///< RIFF wave format tag (1 = linear PCM).
    std::uint16_t channelCount{0U};    ///< Number of interleaved channels (1 = mono, 2 = stereo).
    std::uint16_t bitsPerSample{0U};   ///< Bit depth per sample (8, 16, 24, or 32).
    std::uint16_t blockAlignBytes{0U}; ///< Bytes per interleaved multi-channel sample frame.
    std::uint64_t totalFrames{0ULL};   ///< Total sample frames across the `data` chunk.
};

/// @brief Parsed MPEG audio frame header summary for streaming MP3 playback.
struct Mp3FrameHeaderInfo
{
    std::uint32_t sampleRateHz{0U};    ///< Frame sampling frequency in Hz.
    std::uint32_t bitrateBps{0U};      ///< Frame nominal bitrate in bits/second.
    std::uint16_t frameSizeBytes{0U};  ///< Complete frame size in bytes including header.
    std::uint16_t samplesPerFrame{0U}; ///< PCM samples per channel yielded by this frame.
    std::uint8_t mpegVersion{0U};      ///< 1 = MPEG-1, 2 = MPEG-2, 25 = MPEG-2.5.
    std::uint8_t layer{0U};            ///< Audio layer (1, 2, or 3).
    std::uint8_t channels{0U};         ///< 1 = mono, 2 = stereo/joint/dual-channel.
    std::uint8_t channelMode{0U};      ///< Raw 2-bit MPEG channel mode discriminant.
    bool crcProtected{false};          ///< True when 16-bit CRC follows the 4-byte header.
    bool paddingBytePresent{false};    ///< True when a padding slot is present in this frame.
};

/// @brief Parsed FLAC `STREAMINFO` metadata block summary.
struct FlacStreamInfo
{
    std::uint32_t sampleRateHz{0U};   ///< Stream sample rate in Hz.
    std::uint32_t maxBlockSize{0U};   ///< Maximum decoded samples per channel per frame.
    std::uint32_t minBlockSize{0U};   ///< Minimum decoded samples per channel per frame.
    std::uint32_t maxFrameSize{0U};   ///< Maximum encoded frame bytes (0 = unknown).
    std::uint32_t minFrameSize{0U};   ///< Minimum encoded frame bytes (0 = unknown).
    std::uint64_t totalSamples{0ULL}; ///< Total inter-channel sample frames (0 = unknown).
    std::uint8_t channels{0U};        ///< Channel count (1..8).
    std::uint8_t bitsPerSample{0U};   ///< Bits per sample (4..32).
};

/// @brief Diagnostic counters tracked across a streaming audio decoder lifetime.
struct AudioDecoderStats
{
    std::uint64_t framesDecoded{0ULL};   ///< Successfully decoded frames/packets.
    std::uint64_t samplesProduced{0ULL}; ///< Total PCM sample frames emitted.
    std::uint32_t syncLosses{0U};        ///< Number of resynchronization events on bad bytes.
    std::uint32_t crcOrFormatErrors{0U}; ///< Rejected frames due to CRC or syntax mismatch.
};

/// @brief Single tone note entry in a compact synthesized melody sequence.
struct RingtonePatternNote
{
    std::uint16_t frequencyHz{0U}; ///< Fundamental pitch in Hz (0 = musical rest/silence).
    std::uint16_t durationMs{0U};  ///< Note duration in milliseconds.
    std::uint8_t velocity{200U};   ///< Amplitude scale (0..255).
};

/// @brief Preset alert melody identifiers mapped to device sound profiles.
enum class AlertMelodyId : std::uint8_t
{
    Silent = 0U,
    ClassicRing = 1U,
    MessageChime = 2U,
    AlarmPulse = 3U,
    KeyClick = 4U,
};

} // namespace gbx::api::media
