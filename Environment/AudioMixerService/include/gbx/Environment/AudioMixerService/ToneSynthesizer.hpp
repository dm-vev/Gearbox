/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   ToneSynthesizer.hpp
 *
 * Nokia-profile ringtone, notification chime, alarm pulse, and key-click integer
 * DDS synthesizer using a 16-entry quarter-wave sine LUT and click-free ADSR envelope.
 *
 * Invariants:
 *   - Pure Layer 3 C++20 (-fno-exceptions -fno-rtti); zero floating point or heap.
 *   - Tiny `.rodata` footprint (< 256 bytes total for LUT + preset melodies).
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/Media/AudioCodecContracts.hpp"

namespace gbx::environment::audio_mixer_service
{

/// @brief Integer phase-accumulator ringtone and alert tone generator.
class ToneSynthesizer
{
public:
    explicit ToneSynthesizer(std::uint32_t sampleRateHz = 16000U) noexcept;

    /// @brief Selects a built-in Nokia-profile alert melody and resets playback position.
    void StartMelody(api::media::AlertMelodyId melody) noexcept;

    /// @brief Plays a custom caller-supplied sequence of notes (non-owning view).
    void StartCustomSequence(std::span<const api::media::RingtonePatternNote> notes) noexcept;

    /// @brief Stops playback immediately and clears oscillator phase.
    void Stop() noexcept;

    /// @brief Synthesizes up to `outSamples.size()` mono `S16_LE` samples.
    /// @return Number of samples generated (less than buffer size once melody completes).
    [[nodiscard]] std::size_t RenderSamples(std::span<std::int16_t> outSamples) noexcept;

    [[nodiscard]] bool IsPlaying() const noexcept { return m_playing; }
    [[nodiscard]] api::media::AlertMelodyId ActiveMelody() const noexcept { return m_melody; }
    [[nodiscard]] std::uint32_t SampleRateHz() const noexcept { return m_sampleRateHz; }

    /// @brief Evaluates the integer sine approximation (`-32767..32767`) for 16-bit phase.
    [[nodiscard]] static std::int16_t SineFromPhase16(std::uint16_t phase) noexcept;

private:
    std::uint32_t m_sampleRateHz{16000U};
    std::span<const api::media::RingtonePatternNote> m_notes{};
    api::media::AlertMelodyId m_melody{api::media::AlertMelodyId::Silent};
    std::size_t m_noteIndex{0U};
    std::uint32_t m_noteSamplePos{0U};
    std::uint32_t m_noteSampleLen{0U};
    std::uint32_t m_phaseAcc{0U};
    bool m_playing{false};
};

} // namespace gbx::environment::audio_mixer_service
