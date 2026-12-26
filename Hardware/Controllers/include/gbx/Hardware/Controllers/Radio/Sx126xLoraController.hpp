/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Controllers
 * Module: GbxHardwareControllers
 * File:   Sx126xLoraController.hpp
 *
 * Semtech SX1261/SX1262/SX1268 SPI opcode state machine implementing silicon
 * errata workarounds, CAD/CAD_RX, duty-cycle RX, PA/OCP limits, boosted LNA
 * gain, and DIO1 edge-interrupt latching. Zero heap allocation; ISR-safe latch.
 */
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/Buses.hpp"
#include "gbx/Hardware/Abstract/LoraTransceiver.hpp"

namespace gbx::hardware::controllers
{

/// @brief Semtech SX1261 / SX1262 / SX1268 SPI command opcodes.
enum class Sx126xOpcode : std::uint8_t
{
    ResetStats = 0x00,
    ClearIrqStatus = 0x02,
    ClearDeviceErrors = 0x07,
    SetDioIrqParams = 0x08,
    WriteRegister = 0x0D,
    WriteBuffer = 0x0E,
    GetStats = 0x10,
    GetPacketType = 0x11,
    GetIrqStatus = 0x12,
    GetRxBufferStatus = 0x13,
    GetPacketStatus = 0x14,
    GetRssiInst = 0x15,
    GetDeviceErrors = 0x17,
    ReadRegister = 0x1D,
    ReadBuffer = 0x1E,
    SetStandby = 0x80,
    SetRx = 0x82,
    SetTx = 0x83,
    SetSleep = 0x84,
    SetRfFrequency = 0x86,
    SetCadParams = 0x88,
    Calibrate = 0x89,
    SetPacketType = 0x8A,
    SetModulationParams = 0x8B,
    SetPacketParams = 0x8C,
    SetTxParams = 0x8E,
    SetBufferBaseAddress = 0x8F,
    SetRxTxFallbackMode = 0x93,
    SetRxDutyCycle = 0x94,
    SetPaConfig = 0x95,
    SetRegulatorMode = 0x96,
    SetDio3AsTcxoCtrl = 0x97,
    CalibrateImage = 0x98,
    SetDio2AsRfSwitchCtrl = 0x9D,
    StopTimerOnPreamble = 0x9F,
    SetLoraSymbNumTimeout = 0xA0,
    GetStatus = 0xC0,
    SetFs = 0xC1,
    SetCad = 0xC5,
    SetTxContinuousWave = 0xD1,
    SetTxInfinitePreamble = 0xD2,
};

// Semtech SX126x internal configuration & errata registers.
struct Sx126xRegisters
{
    static constexpr std::uint16_t kIqPolaritySetup = 0x0736U; // Datasheet Errata 15.4
    static constexpr std::uint16_t kLoraSyncWordMsb = 0x0740U;
    static constexpr std::uint16_t kLoraSyncWordLsb = 0x0741U;
    static constexpr std::uint16_t kFrequencyErrorMsb = 0x076BU; // 20-bit signed FEI
    static constexpr std::uint16_t kTxModulation = 0x0889U;      // Datasheet Errata 15.1 (500 kHz)
    static constexpr std::uint16_t kRxGain = 0x08ACU;            // 0x96 = Boosted, 0x94 = Saving
    static constexpr std::uint16_t kTxClampConfig = 0x08D8U;     // Datasheet Errata 15.2 PA clamp
    static constexpr std::uint16_t kOcpConfiguration = 0x08E7U;  // In 2.5 mA steps (0x38 = 140 mA)
    static constexpr std::uint16_t kXtaTrim = 0x0911U;
    static constexpr std::uint16_t kXtbTrim = 0x0912U;
};

enum class Sx126xOperatingState : std::uint8_t
{
    PoweredDown = 0,
    SleepCold = 1,
    SleepWarmConfigRetained = 2,
    StandbyRc13MHz = 3,
    StandbyXosc32MHz = 4,
    FrequencySynthesisPllLocked = 5,
    ReceivingContinuousOrWindow = 6,
    ReceivingDutyCycle = 7,
    ChannelActivityDetection = 8,
    Transmitting = 9,
    ContinuousWaveTest = 10,
};

struct Sx126xRfFrontendConfig
{
    bool has_dio3_tcxo{true};
    std::uint8_t dio3_tcxo_voltage_code{0x02U}; // 0x02 = 1.8V TCXO
    bool use_dio2_as_rf_switch{true};
    bool use_dcdc_regulator{true};
    bool high_power_pa_sx1262{true}; // SX1262 (+22 dBm) vs SX1261 (+15 dBm)
    std::uint32_t tcxo_startup_microseconds{5'000U};
    std::uint16_t default_ocp_milliamps{140U};
    bool default_rx_boosted_gain{true};
};

/// @brief Semtech SX1261/SX1262 SPI transceiver controller with errata workarounds.
class Sx126xLoraController
{
public:
    static constexpr std::uint32_t kCrystalFrequencyHz = 32'000'000U;
    static constexpr std::size_t kMaxLoraPayloadBytes = 255;

    Sx126xLoraController(abstract::ISpiDeviceChannel& spi, abstract::IGpioPin& reset_pin,
                         abstract::IGpioPin& busy_pin, const Sx126xRfFrontendConfig& frontend,
                         abstract::IGpioPin* dio1_irq_pin = nullptr) noexcept
        : spi_(spi)
        , reset_pin_(reset_pin)
        , busy_pin_(busy_pin)
        , dio1_irq_pin_(dio1_irq_pin)
        , frontend_(frontend)
        , rx_boosted_enabled_(frontend.default_rx_boosted_gain)
    {
    }

    [[nodiscard]] foundation::Status reset_and_calibrate() noexcept;
    [[nodiscard]] foundation::Status calibrate_image_rejection(std::uint32_t frequency_hz) noexcept;

    // Power & synthesizer modes (Sleep, Standby RC/XOSC, Frequency Synthesis <40us turnaround).
    [[nodiscard]] foundation::Status set_standby(bool use_xosc_tcxo = false) noexcept;
    [[nodiscard]] foundation::Status set_frequency_synthesis() noexcept;
    [[nodiscard]] foundation::Status set_sleep(bool warm_start_retain_config) noexcept;

    // Regulator, PA/OCP, RX LNA gain, and complete LoRa modulation/packet configuration.
    [[nodiscard]] foundation::Status
    configure_regulator_mode(abstract::LoraRegulatorMode mode) noexcept;
    [[nodiscard]] foundation::Status
    configure_power_amplifier(const abstract::LoraPowerAmplifierConfig& pa_config,
                              std::int8_t target_tx_power_dbm) noexcept;
    [[nodiscard]] foundation::Status set_rx_boosted_gain(bool boosted_enabled) noexcept;
    [[nodiscard]] foundation::Status
    apply_lora_modulation(const abstract::LoraModulationParameters& params) noexcept;

    // Receive, Exact Window Receive, Hardware Sleep Duty Cycle, and CSMA/CA CAD operations.
    [[nodiscard]] foundation::Status start_rx(bool duty_cycle) noexcept;
    [[nodiscard]] foundation::Status start_rx_window(std::uint32_t timeout_microseconds) noexcept;
    [[nodiscard]] foundation::Status
    start_rx_duty_cycle(const abstract::LoraRxDutyCycleWindow& window) noexcept;
    [[nodiscard]] foundation::Status start_cad(const abstract::LoraCadParams& cad_params) noexcept;

    // Synchronous and DIO1-driven asynchronous transmission.
    [[nodiscard]] foundation::Status transmit(std::span<const std::uint8_t> payload) noexcept;
    [[nodiscard]] foundation::Status transmit_async(std::span<const std::uint8_t> payload,
                                                    std::uint32_t tx_timeout_microseconds) noexcept;

    // FIFO readout + RSSI / Signal-RSSI / quarter-dB SNR / FEI Hz status extraction.
    [[nodiscard]] foundation::Expected<std::size_t>
    read_rx_buffer(std::span<std::uint8_t> dst,
                   abstract::LoraReceivedPacketStatus& out_status) noexcept;

    // DIO1 IRQ routing, ISR edge notification, and SPI IRQ status register clearing.
    [[nodiscard]] foundation::Status
    configure_dio1_irq(abstract::LoraIrqMask enabled_flags,
                       abstract::LoraDioIrqCallback callback = nullptr,
                       void* callback_context = nullptr) noexcept;
    [[nodiscard]] foundation::Expected<abstract::LoraIrqMask> read_and_clear_irq_flags(
        abstract::LoraIrqMask flags_to_clear = abstract::kAllLoraIrqFlags) noexcept;
    [[nodiscard]] bool has_unserviced_dio1_edge() const noexcept
    {
        return dio1_edge_latched_.load(std::memory_order_acquire);
    }

    // Telemetry & RF diagnostic modes.
    [[nodiscard]] std::int16_t read_instant_rssi_dbm() noexcept;
    [[nodiscard]] std::int32_t read_frequency_error_hz() noexcept;
    [[nodiscard]] foundation::Expected<std::uint16_t> read_and_clear_device_errors() noexcept;
    [[nodiscard]] foundation::Status start_continuous_wave(std::uint32_t frequency_hz,
                                                           std::int8_t tx_power_dbm) noexcept;
    [[nodiscard]] foundation::Status start_infinite_preamble() noexcept;

    [[nodiscard]] Sx126xOperatingState operating_state() const noexcept { return state_; }
    [[nodiscard]] const abstract::LoraModulationParameters& active_modulation() const noexcept
    {
        return active_modulation_;
    }

private:
    static void on_dio1_rising_edge(void* raw_self, bool pin_high) noexcept;
    [[nodiscard]] static constexpr std::uint32_t
    microseconds_to_rtc_steps(std::uint32_t microseconds) noexcept
    {
        // 1 SX126x RTC step = 15.625 us = 125 / 8 us.
        return static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(microseconds) * 8ULL + 124ULL) / 125ULL);
    }

    abstract::ISpiDeviceChannel& spi_;
    abstract::IGpioPin& reset_pin_;
    abstract::IGpioPin& busy_pin_;
    abstract::IGpioPin* dio1_irq_pin_{nullptr};
    Sx126xRfFrontendConfig frontend_{};
    abstract::LoraModulationParameters active_modulation_{};
    Sx126xOperatingState state_{Sx126xOperatingState::PoweredDown};
    abstract::LoraIrqMask configured_irq_mask_{};
    abstract::LoraDioIrqCallback irq_callback_{nullptr};
    void* irq_callback_context_{nullptr};
    std::atomic<bool> dio1_edge_latched_{false};
    std::uint32_t last_calibrated_band_mhz_{0};
    bool rx_boosted_enabled_{true};
};

} // namespace gbx::hardware::controllers
