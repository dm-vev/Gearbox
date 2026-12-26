/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   VoiceRecorderEngine.hpp
 *
 * Streaming WAV voice recorder targeting `/sd/media/recordings/` files with live
 * peak/RMS VU metering, simple noise-gate detection, clipping tracking, and
 * periodic crash-safe RIFF header checkpointing.
 *
 * Invariants:
 *   - Pure Layer 3 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Zero heap allocation; bounded path buffer for active recording file.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Environment/AudioMixerService/WavCodec.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::audio_mixer_service
{

/// @brief Live VU meter and recording progress telemetry snapshot.
struct RecorderTelemetry
{
    bool recording{false};
    bool clippingDetected{false};
    bool noiseGateOpen{false};
    std::uint16_t peakPermille{0U};
    std::uint16_t rmsPermille{0U};
    std::uint32_t dataBytesWritten{0U};
    std::uint64_t durationMs{0ULL};
    std::uint32_t checkpointsIssued{0U};
};

/// @brief Portable WAV dictaphone recording controller backed by `AudioWriteSink`.
class VoiceRecorderEngine
{
public:
    static constexpr std::string_view kDefaultRecordingsDir = "/sd/media/recordings";
    static constexpr std::uint32_t kDefaultCheckpointBytes = 32768U;

    VoiceRecorderEngine() noexcept = default;

    /// @brief Begins recording a PCM16 WAV stream to `relativeOrAbsPath` via `sink`.
    [[nodiscard]] foundation::Status
    StartRecording(std::string_view filePath, const AudioWriteSink& sink,
                   std::uint32_t sampleRateHz = 16000U, std::uint16_t channels = 1U,
                   std::uint32_t checkpointEveryBytes = kDefaultCheckpointBytes) noexcept;

    /// @brief Ingests captured S16_LE frames, updates VU meters, and checkpoints periodically.
    [[nodiscard]] foundation::Status IngestSamples(std::span<const std::int16_t> samples) noexcept;

    /// @brief Finalizes the WAV RIFF/data headers, syncs storage, and returns final telemetry.
    [[nodiscard]] foundation::Expected<RecorderTelemetry> FinalizeRecording() noexcept;

    /// @brief Configures the amplitude threshold (`0..1000` permille) for opening the noise gate.
    void SetNoiseGateThresholdPermille(std::uint16_t thresholdPermille) noexcept;

    [[nodiscard]] bool IsRecording() const noexcept { return m_writer.IsOpen(); }
    [[nodiscard]] std::string_view ActivePath() const noexcept { return m_activePath.view(); }
    [[nodiscard]] RecorderTelemetry Telemetry() const noexcept;

private:
    WavStreamWriter m_writer{};
    foundation::StaticString<96U> m_activePath{};
    std::uint32_t m_checkpointInterval{kDefaultCheckpointBytes};
    std::uint32_t m_bytesSinceCheckpoint{0U};
    std::uint32_t m_checkpointsIssued{0U};
    std::uint16_t m_noiseGateThreshold{25U};
    std::uint16_t m_peakPermille{0U};
    std::uint16_t m_rmsPermille{0U};
    bool m_noiseGateOpen{false};
    bool m_clippingDetected{false};
};

} // namespace gbx::environment::audio_mixer_service
