/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostAudioBridge.hpp
 *
 * Full-duplex SDL2 audio bridge connecting `Esp32S3I2sAudioOutput` (TX playback
 * for mixer, WAV/FLAC/MP3, emulators) and `Esp32S3I2sAudioInput` (RX microphone
 * capture for `/sd/recordings/` WAV) with graceful fallback in headless CI.
 */

#pragma once

#include <cstdint>
#include <span>

#include "gbx/Hardware/Realizations/Esp32S3I2sAudioDriver.hpp"

namespace gbx::simulator
{

/// @brief Bridges bare-metal I2S TX/RX PCM streams to SDL2 speaker & mic devices.
class HostAudioBridge
{
public:
    static constexpr std::uint32_t kPlaybackRateHz = 44100U;
    static constexpr std::uint32_t kCaptureRateHz = 16000U;
    static constexpr std::uint32_t kMaxQueuedBytes = 16000U;

    HostAudioBridge() noexcept = default;
    ~HostAudioBridge() noexcept;
    HostAudioBridge(const HostAudioBridge&) = delete;
    HostAudioBridge& operator=(const HostAudioBridge&) = delete;

    void Attach(hardware::realizations::Esp32S3I2sAudioOutput& out,
                hardware::realizations::Esp32S3I2sAudioInput* in) noexcept;
    void Detach() noexcept;

    [[nodiscard]] bool OpenSdlAudio() noexcept;
    void CloseSdlAudio() noexcept;
    void PumpCapture(bool recordingActive) noexcept;

    [[nodiscard]] bool IsSinkAttached() const noexcept { return m_sinkAttached; }
    [[nodiscard]] bool IsPlaybackOpen() const noexcept { return m_playbackDev != 0U; }
    [[nodiscard]] bool IsCaptureOpen() const noexcept { return m_captureDev != 0U; }
    [[nodiscard]] std::uint64_t TxSamplesForwarded() const noexcept { return m_txSamplesForwarded; }
    [[nodiscard]] std::uint64_t RxSamplesCaptured() const noexcept { return m_rxSamplesCaptured; }

private:
    static void OnHostPcmTx(void* ctx, std::span<const std::int16_t> samples,
                            std::uint32_t sampleRateHz, std::uint8_t channels) noexcept;
    void HandleTxSamples(std::span<const std::int16_t> samples, std::uint32_t sampleRateHz,
                         std::uint8_t channels) noexcept;

    hardware::realizations::Esp32S3I2sAudioOutput* m_audioOut{nullptr};
    hardware::realizations::Esp32S3I2sAudioInput* m_audioIn{nullptr};
    std::uint32_t m_playbackDev{0U};
    std::uint32_t m_captureDev{0U};
    bool m_sdlAudioInit{false};
    bool m_sinkAttached{false};
    bool m_captureRunning{false};
    std::uint64_t m_txSamplesForwarded{0ULL};
    std::uint64_t m_rxSamplesCaptured{0ULL};
};

} // namespace gbx::simulator
