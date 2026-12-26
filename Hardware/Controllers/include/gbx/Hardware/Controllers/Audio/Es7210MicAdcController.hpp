/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Controllers
 * Module: GbxHardwareControllers
 * File:   Es7210MicAdcController.hpp
 *
 * Everest Semiconductor ES7210 multi-channel audio ADC controller driven over
 * I2C control and I2S audio transport. Supports programmable PGA gain, ALC,
 * noise gate, channel muting, and silicon ID probing. Zero heap allocation.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Hardware/Abstract/AudioInputDevice.hpp"
#include "gbx/Hardware/Abstract/Buses.hpp"

namespace gbx::hardware::controllers
{

/// @brief Register map for the Everest ES7210 4-channel audio ADC (default 7-bit 0x40).
struct Es7210Registers
{
    static constexpr std::uint8_t kDefaultI2cAddress7Bit = 0x40U;

    static constexpr std::uint8_t kResetControl = 0x00U;
    static constexpr std::uint8_t kClockOffControl = 0x01U;
    static constexpr std::uint8_t kMainClockControl = 0x02U;
    static constexpr std::uint8_t kMasterClockControl = 0x03U;
    static constexpr std::uint8_t kLrckDividerHigh = 0x04U;
    static constexpr std::uint8_t kLrckDividerLow = 0x05U;
    static constexpr std::uint8_t kPowerDownControl = 0x06U;
    static constexpr std::uint8_t kOversamplingRatio = 0x07U;
    static constexpr std::uint8_t kModeConfiguration = 0x08U;
    static constexpr std::uint8_t kTimeControl0 = 0x09U;
    static constexpr std::uint8_t kTimeControl1 = 0x0AU;
    static constexpr std::uint8_t kSdpInterface1 = 0x11U;
    static constexpr std::uint8_t kSdpInterface2 = 0x12U;
    static constexpr std::uint8_t kAdcAutomuteNoiseGate = 0x13U;
    static constexpr std::uint8_t kAdc34MuteRange = 0x14U;
    static constexpr std::uint8_t kAdc12MuteRange = 0x15U;
    static constexpr std::uint8_t kAnalogSystemPower = 0x40U;
    static constexpr std::uint8_t kMicBias12 = 0x41U;
    static constexpr std::uint8_t kMicBias34 = 0x42U;
    static constexpr std::uint8_t kMic1Gain = 0x43U; // 0..14 => 0 dB .. +37.5 dB + bit4 PGA enable
    static constexpr std::uint8_t kMic2Gain = 0x44U;
    static constexpr std::uint8_t kMic3Gain = 0x45U;
    static constexpr std::uint8_t kMic4Gain = 0x46U;
    static constexpr std::uint8_t kMicPowerEnable = 0x4BU;
    static constexpr std::uint8_t kChipIdHigh = 0xFDU; // Expected 0x72
    static constexpr std::uint8_t kChipIdLow = 0xFEU;  // Expected 0x10
};

/// @brief Board wiring options controlling active microphones, bias voltage, and TDM mode.
struct Es7210BoardWiringConfig
{
    std::uint8_t enabled_microphone_mask{0x03U}; // Bit0=MIC1, Bit1=MIC2 (dual mics on T-Deck)
    std::uint8_t mic_bias_register_code{0x77U};  // 2.87V low-noise MICBIAS
    bool use_tdm_for_multi_mic{false};
    std::int8_t initial_gain_db{24};
};

/// @brief Everest ES7210 multi-channel audio ADC controller over I2C + I2S.
class Es7210MicAdcController final : public abstract::IAudioInputDevice
{
public:
    Es7210MicAdcController(
        abstract::II2cDeviceChannel& control_i2c, abstract::II2sBus& audio_i2s,
        const Es7210BoardWiringConfig& wiring = Es7210BoardWiringConfig{}) noexcept
        : control_i2c_(control_i2c)
        , audio_i2s_(audio_i2s)
        , wiring_(wiring)
        , gain_db_(wiring.initial_gain_db)
    {
    }

    [[nodiscard]] std::string_view component_name() const noexcept override
    {
        return "Everest ES7210 Dual/Quad Microphone ADC";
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
    [[nodiscard]] foundation::Status set_microphone_gain_db(std::int8_t gain_db) noexcept override;
    [[nodiscard]] std::int8_t microphone_gain_db() const noexcept override { return gain_db_; }
    [[nodiscard]] foundation::Status
    configure_alc(const abstract::MicrophoneAlcConfiguration& alc_config) noexcept override;

    [[nodiscard]] foundation::Expected<std::size_t>
    read_samples(std::span<std::int16_t> out_samples) noexcept override;
    [[nodiscard]] abstract::AudioInputStatistics input_statistics() const noexcept override;

    [[nodiscard]] foundation::Status set_channel_mute_mask(std::uint8_t mute_mask) noexcept;
    [[nodiscard]] foundation::Expected<std::uint16_t> read_silicon_chip_id() noexcept;

private:
    [[nodiscard]] static constexpr std::uint8_t encode_pga_gain_code(std::int8_t gain_db) noexcept
    {
        if (gain_db <= 0)
        {
            return 0U;
        }
        if (gain_db >= 37)
        {
            return 14U;
        }
        return static_cast<std::uint8_t>(gain_db / 3);
    }

    abstract::II2cDeviceChannel& control_i2c_;
    abstract::II2sBus& audio_i2s_;
    Es7210BoardWiringConfig wiring_{};
    abstract::PcmStreamFormat active_format_{16'000U, 1, 16};
    abstract::MicrophoneAlcConfiguration alc_config_{};
    abstract::AudioInputStatistics stats_{};
    abstract::HardwarePowerState power_state_{abstract::HardwarePowerState::PoweredOff};
    std::int8_t gain_db_{24};
    std::uint8_t channel_mute_mask_{0};
};

} // namespace gbx::hardware::controllers
