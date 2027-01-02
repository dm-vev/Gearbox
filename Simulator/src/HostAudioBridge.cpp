/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostAudioBridge.cpp
 *
 * SDL2 full-duplex PCM output (with stereo downmix & linear resampling to
 * 44.1 kHz mono S16) and paused-until-record microphone capture.
 */

#include "gbx/Simulator/HostAudioBridge.hpp"

#include <array>
#include <cstddef>
#include <cstdio>

#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
#include <SDL2/SDL.h>
#endif

namespace gbx::simulator
{
namespace
{

std::size_t ConvertToMono44k(std::span<const std::int16_t> input, std::uint32_t sampleRateHz,
                             std::uint8_t channels, std::span<std::int16_t> output) noexcept
{
    if (input.empty() || output.empty())
    {
        return 0U;
    }
    const std::size_t ch = (channels == 2U) ? 2U : 1U;
    const std::size_t inFrames = input.size() / ch;
    if (inFrames == 0U)
    {
        return 0U;
    }
    const std::uint32_t srcRate = (sampleRateHz >= 8000U) ? sampleRateHz : 44100U;
    std::size_t outCount = 0U;
    if (srcRate == HostAudioBridge::kPlaybackRateHz)
    {
        for (std::size_t i = 0U; i < inFrames && outCount < output.size(); ++i)
        {
            const std::int32_t s = (ch == 2U) ? ((static_cast<std::int32_t>(input[i * 2U]) +
                                                  static_cast<std::int32_t>(input[(i * 2U) + 1U])) /
                                                 2)
                                              : static_cast<std::int32_t>(input[i]);
            output[outCount++] = static_cast<std::int16_t>(s);
        }
        return outCount;
    }
    const std::uint64_t expectedOut =
        (static_cast<std::uint64_t>(inFrames) * HostAudioBridge::kPlaybackRateHz) / srcRate;
    const std::size_t target =
        (expectedOut < output.size()) ? static_cast<std::size_t>(expectedOut) : output.size();
    for (std::size_t o = 0U; o < target; ++o)
    {
        const std::uint64_t posQ16 =
            ((static_cast<std::uint64_t>(o) * srcRate) << 16U) / HostAudioBridge::kPlaybackRateHz;
        const std::size_t idx = static_cast<std::size_t>(posQ16 >> 16U);
        const std::size_t i0 = (idx < inFrames) ? idx : (inFrames - 1U);
        const std::size_t i1 = ((i0 + 1U) < inFrames) ? (i0 + 1U) : i0;
        const std::int32_t s0 = (ch == 2U) ? ((static_cast<std::int32_t>(input[i0 * 2U]) +
                                               static_cast<std::int32_t>(input[(i0 * 2U) + 1U])) /
                                              2)
                                           : static_cast<std::int32_t>(input[i0]);
        const std::int32_t s1 = (ch == 2U) ? ((static_cast<std::int32_t>(input[i1 * 2U]) +
                                               static_cast<std::int32_t>(input[(i1 * 2U) + 1U])) /
                                              2)
                                           : static_cast<std::int32_t>(input[i1]);
        const std::int32_t frac = static_cast<std::int32_t>(posQ16 & 0xFFFFU);
        output[outCount++] = static_cast<std::int16_t>(s0 + (((s1 - s0) * frac) >> 16U));
    }
    return outCount;
}

} // namespace

HostAudioBridge::~HostAudioBridge() noexcept
{
    Detach();
}

void HostAudioBridge::Attach(hardware::realizations::Esp32S3I2sAudioOutput& out,
                             hardware::realizations::Esp32S3I2sAudioInput* in) noexcept
{
    if (m_audioOut != nullptr && m_audioOut != &out)
    {
        m_audioOut->AttachHostTxSink(nullptr, nullptr);
    }
    m_audioOut = &out;
    m_audioIn = in;
    m_audioOut->AttachHostTxSink(&HostAudioBridge::OnHostPcmTx, this);
    m_sinkAttached = true;
}

void HostAudioBridge::Detach() noexcept
{
    CloseSdlAudio();
    if (m_audioOut != nullptr)
    {
        m_audioOut->AttachHostTxSink(nullptr, nullptr);
        m_audioOut = nullptr;
    }
    m_audioIn = nullptr;
    m_sinkAttached = false;
}

bool HostAudioBridge::OpenSdlAudio() noexcept
{
#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
    if (m_playbackDev != 0U)
    {
        return true;
    }
    if (!m_sdlAudioInit)
    {
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
        {
            (void)std::fprintf(stderr, "gbx_sim: SDL audio unavailable (%s)\n", SDL_GetError());
            return false;
        }
        m_sdlAudioInit = true;
    }
    SDL_AudioSpec desired{};
    SDL_AudioSpec obtained{};
    desired.freq = static_cast<int>(kPlaybackRateHz);
    desired.format = AUDIO_S16LSB;
    desired.channels = 1U;
    desired.samples = 1024U;
    m_playbackDev = SDL_OpenAudioDevice(nullptr, 0, &desired, &obtained, 0);
    if (m_playbackDev == 0U)
    {
        (void)std::fprintf(stderr, "gbx_sim: speaker device unavailable (%s)\n", SDL_GetError());
        return false;
    }
    SDL_PauseAudioDevice(m_playbackDev, 0);

    SDL_AudioSpec capDesired{};
    SDL_AudioSpec capObtained{};
    capDesired.freq = static_cast<int>(kCaptureRateHz);
    capDesired.format = AUDIO_S16LSB;
    capDesired.channels = 1U;
    capDesired.samples = 512U;
    m_captureDev = SDL_OpenAudioDevice(nullptr, 1, &capDesired, &capObtained, 0);
    if (m_captureDev != 0U)
    {
        SDL_PauseAudioDevice(m_captureDev, 1);
    }
    m_captureRunning = false;
    return true;
#else
    return false;
#endif
}

void HostAudioBridge::CloseSdlAudio() noexcept
{
#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
    if (m_captureDev != 0U)
    {
        SDL_CloseAudioDevice(m_captureDev);
        m_captureDev = 0U;
    }
    if (m_playbackDev != 0U)
    {
        SDL_CloseAudioDevice(m_playbackDev);
        m_playbackDev = 0U;
    }
    if (m_sdlAudioInit)
    {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        m_sdlAudioInit = false;
    }
    m_captureRunning = false;
#endif
}

void HostAudioBridge::PumpCapture(bool recordingActive) noexcept
{
#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
    if (m_captureDev == 0U || m_audioIn == nullptr)
    {
        return;
    }
    if (recordingActive != m_captureRunning)
    {
        SDL_PauseAudioDevice(m_captureDev, recordingActive ? 0 : 1);
        m_captureRunning = recordingActive;
    }
    if (!recordingActive)
    {
        return;
    }
    std::array<std::int16_t, 512U> capBuf{};
    const std::uint32_t bytes =
        SDL_DequeueAudio(m_captureDev, capBuf.data(),
                         static_cast<std::uint32_t>(capBuf.size() * sizeof(std::int16_t)));
    const std::size_t count = bytes / sizeof(std::int16_t);
    if (count > 0U)
    {
        (void)m_audioIn->PushRxDmaSamples(std::span<const std::int16_t>{capBuf.data(), count});
        m_rxSamplesCaptured += count;
    }
#else
    (void)recordingActive;
#endif
}

void HostAudioBridge::OnHostPcmTx(void* ctx, std::span<const std::int16_t> samples,
                                  std::uint32_t sampleRateHz, std::uint8_t channels) noexcept
{
    auto* self = static_cast<HostAudioBridge*>(ctx);
    if (self != nullptr)
    {
        self->HandleTxSamples(samples, sampleRateHz, channels);
    }
}

void HostAudioBridge::HandleTxSamples(std::span<const std::int16_t> samples,
                                      std::uint32_t sampleRateHz, std::uint8_t channels) noexcept
{
    m_txSamplesForwarded += samples.size();
#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
    if (m_playbackDev == 0U || samples.empty())
    {
        return;
    }
    if (SDL_GetQueuedAudioSize(m_playbackDev) >= kMaxQueuedBytes)
    {
        return;
    }
    std::array<std::int16_t, 1024U> outBuf{};
    const std::size_t count = ConvertToMono44k(samples, sampleRateHz, channels, outBuf);
    if (count > 0U)
    {
        (void)SDL_QueueAudio(m_playbackDev, outBuf.data(),
                             static_cast<std::uint32_t>(count * sizeof(std::int16_t)));
    }
#else
    (void)sampleRateHz;
    (void)channels;
#endif
}

} // namespace gbx::simulator
