/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Abstract
 * Module: GbxHardwareAbstract
 * File:   AudioOutputDevice.hpp
 *
 * Abstract PCM audio playback interface supporting volume attenuation, pop-free
 * amplifier muting, drain synchronization, and underrun telemetry. Zero heap
 * allocation; callable from non-ISR contexts only.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Hardware/Abstract/AudioStreamFormat.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract
{

/// @brief Playback health and latency telemetry counters.
struct AudioOutputStatistics
{
    std::uint64_t frames_rendered{0};
    std::uint32_t dma_underrun_count{0};
    std::uint32_t limiter_clip_events{0};
    std::uint16_t buffered_latency_ms{0};
};

/// @brief Abstract hardware contract for DAC and speaker amplifier playback devices.
class IAudioOutputDevice : public IHardwareComponent
{
public:
    [[nodiscard]] HardwareClass hardware_class() const noexcept final
    {
        return HardwareClass::AudioOutput;
    }

    /// @brief Applies sample rate, channel count, and bit depth to the playback path.
    [[nodiscard]] virtual foundation::Status
    configure_stream(const PcmStreamFormat& format) noexcept = 0;

    /// @brief Sets output volume in parts per thousand (0 = silent, 1000 = full scale).
    [[nodiscard]] virtual foundation::Status
    set_volume_permille(std::uint16_t permille) noexcept = 0;

    /// @brief Returns the active output volume in parts per thousand.
    [[nodiscard]] virtual std::uint16_t volume_permille() const noexcept = 0;

    /// @brief Mutes or unmutes the output amplifier, optionally ramping to suppress pops.
    [[nodiscard]] virtual foundation::Status
    set_amplifier_muted(bool muted, bool ramp_for_pop_suppression = true) noexcept = 0;

    /// @brief Returns true when the output amplifier is currently muted.
    [[nodiscard]] virtual bool is_amplifier_muted() const noexcept = 0;

    /// @brief Enqueues 16-bit PCM samples for playback and returns the sample count accepted.
    [[nodiscard]] virtual foundation::Expected<std::size_t>
    write_samples(std::span<const std::int16_t> samples) noexcept = 0;

    /// @brief Waits until buffered audio finishes draining or timeout expires.
    [[nodiscard]] virtual foundation::Status
    drain_playback(foundation::Duration timeout) noexcept = 0;

    /// @brief Returns playback frame, underrun, clipping, and latency counters.
    [[nodiscard]] virtual AudioOutputStatistics output_statistics() const noexcept = 0;

    /// @brief Resets the accumulated DMA underrun counter to zero.
    virtual void reset_underrun_counter() noexcept = 0;
};

} // namespace gbx::hardware::abstract
