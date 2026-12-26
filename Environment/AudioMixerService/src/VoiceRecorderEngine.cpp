/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   VoiceRecorderEngine.cpp
 *
 * Streaming WAV voice recorder engine targeting `/sd/media/recordings/` files with
 * integer VU peak/RMS calculation, noise-gate flag, and periodic RIFF checkpointing.
 */

#include "gbx/Environment/AudioMixerService/VoiceRecorderEngine.hpp"

namespace gbx::environment::audio_mixer_service
{
namespace
{

[[nodiscard]] std::uint32_t IntegerSqrt(std::uint64_t val) noexcept
{
    std::uint64_t op = val;
    std::uint64_t res = 0ULL;
    std::uint64_t one = 1ULL << 62U;
    while (one > op)
    {
        one >>= 2U;
    }
    while (one != 0ULL)
    {
        if (op >= res + one)
        {
            op -= res + one;
            res = (res >> 1U) + one;
        }
        else
        {
            res >>= 1U;
        }
        one >>= 2U;
    }
    return static_cast<std::uint32_t>(res);
}

} // namespace

foundation::Status VoiceRecorderEngine::StartRecording(std::string_view filePath,
                                                       const AudioWriteSink& sink,
                                                       std::uint32_t sampleRateHz,
                                                       std::uint16_t channels,
                                                       std::uint32_t checkpointEveryBytes) noexcept
{
    if (m_writer.IsOpen())
    {
        return foundation::StatusCode::AlreadyExists;
    }
    if (filePath.empty())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const foundation::Status st = m_writer.Begin(sink, sampleRateHz, channels);
    if (!st.is_ok())
    {
        return st;
    }
    m_activePath.clear();
    (void)m_activePath.assign(filePath);
    m_checkpointInterval = checkpointEveryBytes;
    m_bytesSinceCheckpoint = 0U;
    m_checkpointsIssued = 0U;
    m_peakPermille = 0U;
    m_rmsPermille = 0U;
    m_noiseGateOpen = false;
    m_clippingDetected = false;
    return foundation::Status::ok();
}

foundation::Status
VoiceRecorderEngine::IngestSamples(std::span<const std::int16_t> samples) noexcept
{
    if (!m_writer.IsOpen())
    {
        return foundation::StatusCode::InvalidState;
    }
    if (samples.empty())
    {
        return foundation::Status::ok();
    }

    std::uint32_t maxAbs = 0U;
    std::uint64_t sumSq = 0ULL;
    for (const std::int16_t s : samples)
    {
        const std::int32_t v = static_cast<std::int32_t>(s);
        const auto mag = static_cast<std::uint32_t>(v < 0 ? -v : v);
        if (mag > maxAbs)
        {
            maxAbs = mag;
        }
        if (mag >= 32700U)
        {
            m_clippingDetected = true;
        }
        sumSq += static_cast<std::uint64_t>(mag) * static_cast<std::uint64_t>(mag);
    }
    const std::uint32_t rms = IntegerSqrt(sumSq / samples.size());
    m_peakPermille = static_cast<std::uint16_t>((maxAbs * 1000U) / 32768U);
    m_rmsPermille = static_cast<std::uint16_t>((rms * 1000U) / 32768U);
    m_noiseGateOpen = m_peakPermille >= m_noiseGateThreshold;

    const foundation::Status st = m_writer.AppendSamples(samples);
    if (!st.is_ok())
    {
        return st;
    }
    m_bytesSinceCheckpoint += static_cast<std::uint32_t>(samples.size() * 2U);
    if (m_checkpointInterval > 0U && m_bytesSinceCheckpoint >= m_checkpointInterval)
    {
        const foundation::Status cpSt = m_writer.CheckpointHeader(true);
        if (!cpSt.is_ok())
        {
            return cpSt;
        }
        m_bytesSinceCheckpoint = 0U;
        m_checkpointsIssued += 1U;
    }
    return foundation::Status::ok();
}

foundation::Expected<RecorderTelemetry> VoiceRecorderEngine::FinalizeRecording() noexcept
{
    if (!m_writer.IsOpen())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    const RecorderTelemetry snap = Telemetry();
    const foundation::Status st = m_writer.Finalize();
    if (!st.is_ok())
    {
        return foundation::unexpected(st);
    }
    RecorderTelemetry out = snap;
    out.recording = false;
    return out;
}

void VoiceRecorderEngine::SetNoiseGateThresholdPermille(std::uint16_t thresholdPermille) noexcept
{
    m_noiseGateThreshold = thresholdPermille > 1000U ? 1000U : thresholdPermille;
}

RecorderTelemetry VoiceRecorderEngine::Telemetry() const noexcept
{
    RecorderTelemetry out{};
    out.recording = m_writer.IsOpen();
    out.clippingDetected = m_clippingDetected;
    out.noiseGateOpen = m_noiseGateOpen;
    out.peakPermille = m_peakPermille;
    out.rmsPermille = m_rmsPermille;
    out.dataBytesWritten = m_writer.DataBytesWritten();
    out.durationMs = m_writer.DurationMs();
    out.checkpointsIssued = m_checkpointsIssued;
    return out;
}

} // namespace gbx::environment::audio_mixer_service
