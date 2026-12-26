/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   ToneSynthesizer.cpp
 *
 * Integer DDS ringtone, notification chime, and alarm synthesizer with a tiny
 * quarter-wave sine LUT and click-free linear attack/release envelope.
 */

#include "gbx/Environment/AudioMixerService/ToneSynthesizer.hpp"

#include <array>

namespace gbx::environment::audio_mixer_service
{
namespace
{

// 17-point quarter-wave sine LUT (0..pi/2 mapped to 0..32767) — 34 bytes in .rodata.
constexpr std::array<std::int16_t, 17U> kQuarterSineLut = {
    0,     3212,  6393,  9512,  12539, 15446, 18204, 20787, 23170,
    25330, 27245, 28898, 30273, 31357, 32138, 32610, 32767,
};

constexpr std::array<api::media::RingtonePatternNote, 6U> kClassicRing = {{
    {1319U, 120U, 210U},
    {1175U, 120U, 210U},
    {740U, 240U, 200U},
    {831U, 240U, 200U},
    {1109U, 120U, 220U},
    {988U, 240U, 210U},
}};

constexpr std::array<api::media::RingtonePatternNote, 3U> kMessageChime = {{
    {880U, 90U, 190U},
    {0U, 40U, 0U},
    {1319U, 140U, 200U},
}};

constexpr std::array<api::media::RingtonePatternNote, 4U> kAlarmPulse = {{
    {1047U, 160U, 240U},
    {0U, 80U, 0U},
    {1047U, 160U, 240U},
    {0U, 80U, 0U},
}};

constexpr std::array<api::media::RingtonePatternNote, 1U> kKeyClick = {{
    {1600U, 12U, 120U},
}};

} // namespace

ToneSynthesizer::ToneSynthesizer(std::uint32_t sampleRateHz) noexcept
    : m_sampleRateHz(sampleRateHz < 4000U ? 16000U : sampleRateHz)
{
}

std::int16_t ToneSynthesizer::SineFromPhase16(std::uint16_t phase) noexcept
{
    const std::uint16_t quadrant = phase >> 14U;
    const std::uint16_t within = phase & 0x3FFFU;
    const std::uint16_t pos = (quadrant == 1U || quadrant == 3U) ? (0x4000U - within) : within;
    const std::size_t idx = pos >> 10U;
    const std::int32_t frac = pos & 0x03FFU;
    const std::int32_t a = kQuarterSineLut[idx < 16U ? idx : 16U];
    const std::int32_t b = kQuarterSineLut[idx < 16U ? (idx + 1U) : 16U];
    const std::int32_t val = a + (((b - a) * frac) >> 10);
    return static_cast<std::int16_t>((quadrant >= 2U) ? -val : val);
}

void ToneSynthesizer::StartMelody(api::media::AlertMelodyId melody) noexcept
{
    m_melody = melody;
    m_noteIndex = 0U;
    m_noteSamplePos = 0U;
    m_phaseAcc = 0U;
    switch (melody)
    {
    case api::media::AlertMelodyId::ClassicRing:
        m_notes = kClassicRing;
        m_playing = true;
        break;
    case api::media::AlertMelodyId::MessageChime:
        m_notes = kMessageChime;
        m_playing = true;
        break;
    case api::media::AlertMelodyId::AlarmPulse:
        m_notes = kAlarmPulse;
        m_playing = true;
        break;
    case api::media::AlertMelodyId::KeyClick:
        m_notes = kKeyClick;
        m_playing = true;
        break;
    case api::media::AlertMelodyId::Silent:
        m_notes = {};
        m_playing = false;
        break;
    }
    m_noteSampleLen =
        (m_playing && !m_notes.empty()) ? ((m_sampleRateHz * m_notes[0].durationMs) / 1000U) : 0U;
}

void ToneSynthesizer::StartCustomSequence(
    std::span<const api::media::RingtonePatternNote> notes) noexcept
{
    m_melody = api::media::AlertMelodyId::ClassicRing;
    m_notes = notes;
    m_noteIndex = 0U;
    m_noteSamplePos = 0U;
    m_phaseAcc = 0U;
    m_playing = !notes.empty();
    m_noteSampleLen = m_playing ? ((m_sampleRateHz * notes[0].durationMs) / 1000U) : 0U;
}

void ToneSynthesizer::Stop() noexcept
{
    m_playing = false;
    m_phaseAcc = 0U;
    m_noteIndex = 0U;
    m_noteSamplePos = 0U;
}

std::size_t ToneSynthesizer::RenderSamples(std::span<std::int16_t> outSamples) noexcept
{
    std::size_t generated = 0U;
    while (m_playing && generated < outSamples.size())
    {
        if (m_noteIndex >= m_notes.size())
        {
            m_playing = false;
            break;
        }
        const auto& note = m_notes[m_noteIndex];
        if (m_noteSampleLen == 0U || m_noteSamplePos >= m_noteSampleLen)
        {
            m_noteIndex += 1U;
            m_noteSamplePos = 0U;
            m_noteSampleLen = (m_noteIndex < m_notes.size())
                                  ? ((m_sampleRateHz * m_notes[m_noteIndex].durationMs) / 1000U)
                                  : 0U;
            continue;
        }

        if (note.frequencyHz == 0U || note.velocity == 0U)
        {
            outSamples[generated++] = 0;
        }
        else
        {
            const std::uint32_t step = static_cast<std::uint32_t>(
                (static_cast<std::uint64_t>(note.frequencyHz) * 65536ULL) / m_sampleRateHz);
            const std::int32_t raw = SineFromPhase16(static_cast<std::uint16_t>(m_phaseAcc));
            m_phaseAcc = (m_phaseAcc + step) & 0xFFFFU;
            const std::uint32_t fadeLen = (m_sampleRateHz / 200U) < (m_noteSampleLen / 4U)
                                              ? (m_sampleRateHz / 200U)
                                              : (m_noteSampleLen / 4U);
            std::int32_t env = 256;
            if (fadeLen > 0U && m_noteSamplePos < fadeLen)
            {
                env = static_cast<std::int32_t>((m_noteSamplePos * 256U) / fadeLen);
            }
            else if (fadeLen > 0U && (m_noteSampleLen - m_noteSamplePos) < fadeLen)
            {
                env = static_cast<std::int32_t>(((m_noteSampleLen - m_noteSamplePos) * 256U) /
                                                fadeLen);
            }
            const std::int32_t scaled = (raw * note.velocity * env) / (255 * 256);
            outSamples[generated++] = static_cast<std::int16_t>(scaled);
        }
        m_noteSamplePos += 1U;
    }
    return generated;
}

} // namespace gbx::environment::audio_mixer_service
