/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   WavCodec.hpp
 *
 * Freestanding RIFF/WAVE linear PCM reader and streaming writer supporting
 * U8, S16_LE, and S24_32LE containers with arbitrary chunk skipping.
 *
 * Invariants:
 *   - Pure Layer 3 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Zero heap allocation; streaming writer patches RIFF/data headers via sink seek.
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

/// @brief Portable write/seek/sync sink used by `WavStreamWriter` (Host or SD FAT32).
struct AudioWriteSink
{
    void* context{nullptr};
    foundation::Status (*writeAt)(void* ctx, std::uint64_t offset,
                                  std::span<const std::uint8_t> data) noexcept {nullptr};
    foundation::Status (*sync)(void* ctx) noexcept {nullptr};
};

/// @brief Stateless RIFF/WAVE linear PCM parser and S16_LE frame decoder.
class WavReader
{
public:
    WavReader() = delete;

    /// @brief Parses a complete or leading RIFF/WAVE buffer and extracts PCM metadata.
    [[nodiscard]] static foundation::Expected<api::media::WavStreamInfo>
    ParseHeader(std::span<const std::uint8_t> wavBytes) noexcept;

    /// @brief Decodes raw interleaved PCM bytes into signed 16-bit samples (`S16_LE`).
    /// @return Number of `int16_t` samples written to `outSamples`.
    [[nodiscard]] static foundation::Expected<std::size_t>
    DecodePcmFrames(const api::media::WavStreamInfo& info, std::span<const std::uint8_t> dataChunk,
                    std::span<std::int16_t> outSamples) noexcept;

    /// @brief Encodes a 44-byte canonical RIFF/WAVE PCM16 header into `outHeader`.
    static void EncodePcm16Header(std::uint32_t sampleRateHz, std::uint16_t channels,
                                  std::uint32_t dataBytes,
                                  std::span<std::uint8_t, 44U> outHeader) noexcept;
};

/// @brief Streaming RIFF/WAVE PCM16 writer supporting crash-safe periodic header patching.
class WavStreamWriter
{
public:
    static constexpr std::size_t kHeaderSizeBytes = 44U;

    WavStreamWriter() noexcept = default;

    /// @brief Opens a new WAV stream on `sink` and emits a placeholder 44-byte header.
    [[nodiscard]] foundation::Status Begin(const AudioWriteSink& sink, std::uint32_t sampleRateHz,
                                           std::uint16_t channels) noexcept;

    /// @brief Appends signed 16-bit PCM samples to the active `data` chunk.
    [[nodiscard]] foundation::Status AppendSamples(std::span<const std::int16_t> samples) noexcept;

    /// @brief Patches exact `RIFF` and `data` byte sizes at offset 0 and optionally syncs.
    [[nodiscard]] foundation::Status CheckpointHeader(bool syncSink) noexcept;

    /// @brief Patches final RIFF/data headers, flushes sink, and closes the stream.
    [[nodiscard]] foundation::Status Finalize() noexcept;

    [[nodiscard]] bool IsOpen() const noexcept { return m_open; }
    [[nodiscard]] std::uint32_t DataBytesWritten() const noexcept { return m_dataBytes; }
    [[nodiscard]] std::uint32_t SampleRateHz() const noexcept { return m_sampleRateHz; }
    [[nodiscard]] std::uint16_t Channels() const noexcept { return m_channels; }
    [[nodiscard]] std::uint64_t DurationMs() const noexcept;

private:
    AudioWriteSink m_sink{};
    std::uint32_t m_sampleRateHz{16000U};
    std::uint16_t m_channels{1U};
    std::uint32_t m_dataBytes{0U};
    bool m_open{false};
};

} // namespace gbx::environment::audio_mixer_service
