/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Abstract
 * Module: GbxHardwareAbstract
 * File:   AudioInputDevice.hpp
 *
 * Abstract PCM audio capture interface with programmable gain, automatic level
 * control (ALC), and overrun telemetry. Zero dynamic allocation; non-ISR context.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/AudioStreamFormat.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract
{

/// @brief Automatic level control and noise-gate configuration for capture paths.
struct MicrophoneAlcConfiguration
{
    bool enabled{false};
    std::int8_t target_level_dbfs{-12};
    std::int8_t min_gain_db{0};
    std::int8_t max_gain_db{24};
    bool noise_gate_enabled{true};
    std::int8_t noise_gate_threshold_dbfs{-65};
};

/// @brief Snapshot counters for audio capture health monitoring.
struct AudioInputStatistics
{
    std::uint64_t frames_captured{0};
    std::uint32_t dma_overrun_count{0};
    std::uint16_t peak_amplitude_permille{0};
};

/// @brief Abstract hardware contract for microphone and line-in PCM capture devices.
class IAudioInputDevice : public IHardwareComponent
{
public:
    [[nodiscard]] HardwareClass hardware_class() const noexcept final
    {
        return HardwareClass::AudioInput;
    }

    /// @brief Applies sample rate, channel count, and bit depth to the capture path.
    [[nodiscard]] virtual foundation::Status
    configure_stream(const PcmStreamFormat& format) noexcept = 0;

    /// @brief Sets analog or digital input gain in decibels.
    [[nodiscard]] virtual foundation::Status
    set_microphone_gain_db(std::int8_t gain_db) noexcept = 0;

    /// @brief Returns the currently configured microphone gain in decibels.
    [[nodiscard]] virtual std::int8_t microphone_gain_db() const noexcept = 0;

    /// @brief Configures automatic level control and noise gate parameters.
    [[nodiscard]] virtual foundation::Status
    configure_alc(const MicrophoneAlcConfiguration& alc_config) noexcept = 0;

    /// @brief Reads captured 16-bit PCM samples into out_samples and returns sample count read.
    [[nodiscard]] virtual foundation::Expected<std::size_t>
    read_samples(std::span<std::int16_t> out_samples) noexcept = 0;

    /// @brief Returns capture counters and peak amplitude telemetry.
    [[nodiscard]] virtual AudioInputStatistics input_statistics() const noexcept = 0;
};

} // namespace gbx::hardware::abstract
