/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Controllers
 * Module: GbxHardwareControllers
 * File:   I2sAudioAmpController.hpp
 *
 * Class-D I2S DAC and speaker amplifier controller (MAX98357A / NS4168) with
 * Q15 fixed-point attenuation, soft clipping protection, pop-suppression fade
 * ramping, and DMA zero-ring flush. Fixed scratch buffer; zero heap allocation.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Hardware/Abstract/AudioOutputDevice.hpp"
#include "gbx/Hardware/Abstract/Buses.hpp"

namespace gbx::hardware::controllers
{

/// @brief Configuration for volume, pop-suppression ramp, enable polarity, and mono upmix.
struct I2sAudioAmpConfig
{
    std::uint16_t initial_volume_permille{650};
    std::uint16_t pop_suppression_ramp_frames{128};
    bool sd_enable_pin_active_high{true};
    bool upmix_mono_to_stereo_i2s{true};
};

/// @brief Class-D I2S speaker amplifier controller with fixed-point volume and fade ramping.
class I2sAudioAmpController final : public abstract::IAudioOutputDevice
{
public:
    static constexpr std::size_t kScratchFrameCapacity = 256;

    I2sAudioAmpController(abstract::II2sBus& i2s_bus,
                          abstract::IGpioPin* amplifier_enable_pin = nullptr,
                          const I2sAudioAmpConfig& config = I2sAudioAmpConfig{}) noexcept
        : i2s_bus_(i2s_bus)
        , amplifier_enable_pin_(amplifier_enable_pin)
        , config_(config)
        , volume_permille_(config.initial_volume_permille)
    {
    }

    [[nodiscard]] std::string_view component_name() const noexcept override
    {
        return "Class-D I2S Speaker Amplifier (MAX98357A/NS4168)";
    }
    [[nodiscard]] foundation::Status initialize() noexcept override;
    [[nodiscard]] foundation::Status
    set_power_state(abstract::HardwarePowerState target_state) noexcept override;
    [[nodiscard]] abstract::HardwarePowerState power_state() const noexcept override
    {
        return power_state_;
    }

    [[nodiscard]] foundation::Status
    configure_stream(const abstract::PcmStreamFormat& format) noexcept override;
    [[nodiscard]] foundation::Status set_volume_permille(std::uint16_t permille) noexcept override;
    [[nodiscard]] std::uint16_t volume_permille() const noexcept override
    {
        return volume_permille_;
    }

    [[nodiscard]] foundation::Status
    set_amplifier_muted(bool muted, bool ramp_for_pop_suppression = true) noexcept override;
    [[nodiscard]] bool is_amplifier_muted() const noexcept override { return muted_; }

    [[nodiscard]] foundation::Expected<std::size_t>
    write_samples(std::span<const std::int16_t> samples) noexcept override;
    [[nodiscard]] foundation::Status drain_playback(foundation::Duration timeout) noexcept override;

    [[nodiscard]] abstract::AudioOutputStatistics output_statistics() const noexcept override;
    void reset_underrun_counter() noexcept override;

private:
    abstract::II2sBus& i2s_bus_;
    abstract::IGpioPin* amplifier_enable_pin_{nullptr};
    I2sAudioAmpConfig config_{};
    abstract::PcmStreamFormat active_format_{22'050U, 1, 16};
    abstract::AudioOutputStatistics stats_{};
    abstract::HardwarePowerState power_state_{abstract::HardwarePowerState::PoweredOff};
    std::uint16_t volume_permille_{650};
    std::uint16_t current_envelope_q15_{0};
    std::uint16_t target_envelope_q15_{0};
    bool muted_{true};
    std::array<std::int16_t, kScratchFrameCapacity * 2> scaling_scratch_{};
};

} // namespace gbx::hardware::controllers
