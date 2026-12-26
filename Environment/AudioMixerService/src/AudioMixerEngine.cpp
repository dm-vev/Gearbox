/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   AudioMixerEngine.cpp
 *
 * Implementation of the 4-stream saturating PCM mixer, integer gain scaling,
 * and automatic alert-triggered ducking. Zero heap allocation.
 */
#include "gbx/Environment/AudioMixerService/AudioMixerEngine.hpp"

namespace gbx::environment::audio_mixer_service
{

foundation::Status AudioMixerEngine::ConfigureStream(std::size_t index, StreamRole role,
                                                     std::uint16_t gainPermille) noexcept
{
    if (index >= kStreamCount || !IsValidRole(role) || gainPermille > kMaxGainPermille)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    MixerStreamState& stream = m_streams[index];
    stream.role = role;
    stream.gainPermille = gainPermille;
    return foundation::Status::ok();
}

foundation::Status AudioMixerEngine::SetStreamGainPermille(std::size_t index,
                                                           std::uint16_t gainPermille) noexcept
{
    if (index >= kStreamCount || gainPermille > kMaxGainPermille)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_streams[index].gainPermille = gainPermille;
    return foundation::Status::ok();
}

foundation::Status AudioMixerEngine::SetStreamGainDb(std::size_t index, std::int32_t db) noexcept
{
    return SetStreamGainPermille(index, DbToPermille(db));
}

foundation::Status AudioMixerEngine::SetStreamMuted(std::size_t index, bool muted) noexcept
{
    if (index >= kStreamCount)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_streams[index].muted = muted;
    return foundation::Status::ok();
}

foundation::Status AudioMixerEngine::SetStreamActive(std::size_t index, bool active) noexcept
{
    if (index >= kStreamCount)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_streams[index].active = active;
    return foundation::Status::ok();
}

foundation::Status AudioMixerEngine::SetMasterGainPermille(std::uint16_t gainPermille) noexcept
{
    if (gainPermille > kMaxGainPermille)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_masterGainPermille = gainPermille;
    return foundation::Status::ok();
}

foundation::Status AudioMixerEngine::SetMasterGainDb(std::int32_t db) noexcept
{
    return SetMasterGainPermille(DbToPermille(db));
}

foundation::Status AudioMixerEngine::SetAlertDuckPermille(std::uint16_t duckPermille) noexcept
{
    if (duckPermille > kUnityGainPermille)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_alertDuckPermille = duckPermille;
    return foundation::Status::ok();
}

bool AudioMixerEngine::IsDuckingActive() const noexcept
{
    if (m_manualDucking)
    {
        return true;
    }
    for (const MixerStreamState& stream : m_streams)
    {
        if (stream.role == StreamRole::Alert && stream.active && !stream.muted)
        {
            return true;
        }
    }
    return false;
}

std::uint16_t AudioMixerEngine::EffectiveStreamGainPermille(std::size_t index) const noexcept
{
    if (index >= kStreamCount || m_masterMuted)
    {
        return 0U;
    }
    const MixerStreamState& stream = m_streams[index];
    if (!stream.active || stream.muted)
    {
        return 0U;
    }
    // Compute in uint64_t to avoid overflow before clamping back to kMaxGainPermille.
    std::uint64_t gain = (static_cast<std::uint64_t>(stream.gainPermille) *
                          static_cast<std::uint64_t>(m_masterGainPermille)) /
                         1000ULL;
    // Alert streams bypass ducking so critical audio remains intelligible.
    if (stream.role != StreamRole::Alert && IsDuckingActive())
    {
        gain = (gain * static_cast<std::uint64_t>(m_alertDuckPermille)) / 1000ULL;
    }
    if (gain > kMaxGainPermille)
    {
        return kMaxGainPermille;
    }
    return static_cast<std::uint16_t>(gain);
}

foundation::Expected<std::size_t>
AudioMixerEngine::MixFrames(const std::array<std::span<const std::int16_t>, kStreamCount>& inputs,
                            std::span<std::int16_t> output) noexcept
{
    if (output.empty())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }

    std::array<std::int32_t, kStreamCount> effectiveGains{};
    for (std::size_t s = 0U; s < kStreamCount; ++s)
    {
        effectiveGains[s] = static_cast<std::int32_t>(EffectiveStreamGainPermille(s));
    }

    for (std::size_t i = 0U; i < output.size(); ++i)
    {
        std::int32_t acc = 0;
        for (std::size_t s = 0U; s < kStreamCount; ++s)
        {
            if (effectiveGains[s] == 0 || i >= inputs[s].size())
            {
                continue;
            }
            const std::int32_t scaled =
                (static_cast<std::int32_t>(inputs[s][i]) * effectiveGains[s]) / 1000;
            acc += scaled;
        }
        if (acc > 32767 || acc < -32768)
        {
            m_clippedSampleCount += 1ULL;
        }
        output[i] = SaturateS16(acc);
    }

    m_mixedSampleCount += static_cast<std::uint64_t>(output.size());
    return output.size();
}

void AudioMixerEngine::ResetCounters() noexcept
{
    m_mixedSampleCount = 0ULL;
    m_clippedSampleCount = 0ULL;
}

} // namespace gbx::environment::audio_mixer_service
