/*
 * Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
 * Layer: Layer 4 — World1 Applications | Module: Emulators
 * File: EmulatorAudio.cpp
 */
#include "gbx/Applications/Emulators/GameBoyVm.hpp"
#include "gbx/Applications/Emulators/NesVm.hpp"
namespace gbx::apps::emulators
{
using foundation::Status;
using u8 = std::uint8_t;
using u32 = std::uint32_t;
Status GameBoyVm::SynthesizeAudioFrame(u32 sampleRateHz) noexcept
{
    const auto vol = static_cast<std::int16_t>((m_io[0x12U] >> 4U) & 0x0FU);
    if (m_audioSink == nullptr || sampleRateHz == 0U || (m_io[0x26U] & 0x80U) == 0U ||
        !m_ch1Active || vol == 0)
    {
        return Status::ok();
    }
    static constexpr std::array<u8, 4U> kDuty{{1U, 2U, 4U, 6U}};
    const u32 reg = (static_cast<u32>(m_io[0x14U] & 0x07U) << 8U) | m_io[0x13U];
    const u32 freq = 131072U / (2048U - reg), duty = kDuty[(m_io[0x11U] >> 6U) & 3U];
    const u32 rawP = sampleRateHz / (freq > 0U ? freq : 1U), period = (rawP >= 2U) ? rawP : 2U;
    const auto amp = static_cast<std::int16_t>(vol * 512);
    std::array<std::int16_t, 256U> pcm{};
    for (auto& s : pcm)
    {
        s = (((m_audioPhase++ % period) * 8U) < (duty * period)) ? amp
                                                                 : static_cast<std::int16_t>(-amp);
    }
    return m_audioSink->SubmitPcmSamples(pcm, sampleRateHz);
}
Status NesVm::SynthesizeAudioFrame(u32 sampleRateHz) noexcept
{
    if (m_audioSink == nullptr || sampleRateHz == 0U || (m_apuStatus & 0x03U) == 0U)
    {
        return Status::ok();
    }
    static constexpr std::array<u8, 4U> kDuty{{1U, 2U, 4U, 6U}};
    std::array<std::int16_t, 256U> pcm{};
    bool active = false;
    for (std::size_t ch = 0U; ch < 2U; ++ch)
    {
        const u8 vol = static_cast<u8>(m_apuPulse[ch * 4U] & 0x0FU);
        if ((m_apuStatus & (1U << ch)) == 0U || vol == 0U)
        {
            continue;
        }
        active = true;
        const u32 timer =
            m_apuPulse[ch * 4U + 2U] | (static_cast<u32>(m_apuPulse[ch * 4U + 3U] & 0x07U) << 8U);
        const u32 freq = 1789773U / (16U * (timer + 1U));
        const u32 rawP = sampleRateHz / (freq > 0U ? freq : 1U), period = (rawP >= 2U) ? rawP : 2U;
        const u32 duty = kDuty[(m_apuPulse[ch * 4U] >> 6U) & 3U];
        const auto amp = static_cast<std::int16_t>(vol * 256);
        for (auto& s : pcm)
        {
            const bool hi = ((m_apuPhase[ch]++ % period) * 8U) < (duty * period);
            s = static_cast<std::int16_t>(s + (hi ? amp : static_cast<std::int16_t>(-amp)));
        }
    }
    return active ? m_audioSink->SubmitPcmSamples(pcm, sampleRateHz) : Status::ok();
}

} // namespace gbx::apps::emulators
