/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Abstract
 * Module: GbxHardwareAbstract
 * File:   LoraTransceiver.hpp
 *
 * Abstract sub-GHz LoRa transceiver contract supporting modulation control,
 * CSMA/CA channel activity detection, RX duty-cycle windowing, PA/OCP safety
 * limits, DIO IRQ routing, and exact integer airtime calculation. Zero heap
 * allocation; IRQ callbacks may fire in interrupt context.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract
{

enum class LoraIrqFlag : std::uint32_t
{
    None = 0U,
    TxDone = 1U << 0,
    RxDone = 1U << 1,
    PreambleDetected = 1U << 2,
    SyncWordValid = 1U << 3,
    HeaderValid = 1U << 4,
    HeaderError = 1U << 5,
    CrcError = 1U << 6,
    CadDone = 1U << 7,
    CadDetected = 1U << 8,
    Timeout = 1U << 9,
    LrFhssHop = 1U << 10,
};
using LoraIrqMask = foundation::Flags<LoraIrqFlag>;

inline constexpr LoraIrqMask kAllLoraIrqFlags{0x07FFU};

enum class LoraRegulatorMode : std::uint8_t
{
    LdoLinearOnly = 0,
    DcDcBuckConverter = 1,
};

enum class LoraCadSymbols : std::uint8_t
{
    Symbols1 = 1,
    Symbols2 = 2,
    Symbols4 = 4,
    Symbols8 = 8,
    Symbols16 = 16,
};

enum class LoraCadExitMode : std::uint8_t
{
    StandbyAfterCad = 0,
    ReceiveIfActivityDetected = 1, // Hardware zero-gap CAD -> RX transition for CSMA/CA
};

// Channel Activity Detection parameters for CSMA/CA collision avoidance on sub-GHz channels.
struct LoraCadParams
{
    LoraCadSymbols symbol_count{LoraCadSymbols::Symbols2};
    std::uint8_t detect_peak{23};
    std::uint8_t detect_min{10};
    LoraCadExitMode exit_mode{LoraCadExitMode::StandbyAfterCad};
    std::uint32_t follow_up_rx_timeout_microseconds{0};
};

// Exact hardware RX duty-cycle windowing (radio sleeps between preamble search windows).
struct LoraRxDutyCycleWindow
{
    std::uint32_t rx_listen_microseconds{5'000U};
    std::uint32_t sleep_interval_microseconds{25'000U};
};

// Power Amplifier & Over-Current Protection tuning (e.g. SX1262 +22 dBm PA with 140 mA OCP).
struct LoraPowerAmplifierConfig
{
    std::uint8_t pa_duty_cycle{0x04};
    std::uint8_t pa_hp_max{0x07};
    std::uint16_t ramp_time_microseconds{200};
    std::uint16_t over_current_protection_milliamps{140};
};

struct LoraModulationParameters
{
    std::uint32_t frequency_hz{869'525'000U};
    std::uint32_t bandwidth_hz{250'000U};
    std::uint8_t spreading_factor{11};
    std::uint8_t coding_rate_denominator{5}; // 5 => 4/5 .. 8 => 4/8
    std::uint16_t sync_word{0x1424U};
    std::uint16_t preamble_symbols{16};
    std::int8_t tx_power_dbm{14};
    bool crc_enabled{true};
    bool invert_iq{false};
    bool auto_low_data_rate_optimize{true};
    bool force_low_data_rate_optimize{false};
    bool implicit_header{false};
    std::uint8_t implicit_payload_length{0};
    bool rx_boosted_gain{true};
};

struct LoraReceivedPacketStatus
{
    std::int16_t rssi_dbm{0};
    std::int8_t snr_quarter_db{0};
    bool crc_error{false};
    std::int16_t signal_rssi_dbm{0};
    bool header_error{false};
    std::int32_t frequency_error_hz{0};
    std::uint64_t rx_done_monotonic_ns{0};
};

struct LoraTransceiverCapabilities
{
    std::uint32_t min_frequency_hz{150'000'000U};
    std::uint32_t max_frequency_hz{960'000'000U};
    std::int8_t min_tx_power_dbm{-9};
    std::int8_t max_tx_power_dbm{22};
    bool has_tcxo_reference{true};
    bool supports_dcdc_regulator{true};
    bool supports_rx_boosted_lna{true};
    bool supports_hardware_cad_to_rx{true};
};

using LoraDioIrqCallback = void (*)(void* context, LoraIrqMask pending_flags) noexcept;

/// @brief Exact integer LoRa packet airtime calculator in microseconds (zero floating point).
[[nodiscard]] constexpr std::uint64_t
calculate_lora_airtime_microseconds(const LoraModulationParameters& params,
                                    std::size_t payload_bytes) noexcept
{
    if (params.bandwidth_hz == 0U || params.spreading_factor < 5U || params.spreading_factor > 12U)
    {
        return 0ULL;
    }
    const std::uint64_t sf = params.spreading_factor;
    const std::uint64_t cr =
        (params.coding_rate_denominator >= 5U && params.coding_rate_denominator <= 8U)
            ? params.coding_rate_denominator
            : 5U;
    const std::uint64_t t_sym_ns = ((1ULL << sf) * 1'000'000'000ULL) / params.bandwidth_hz;
    const bool ldro = params.auto_low_data_rate_optimize ? (t_sym_ns >= 16'384'000ULL)
                                                         : params.force_low_data_rate_optimize;

    const std::uint64_t preamble_quarter_symbols =
        (4ULL * static_cast<std::uint64_t>(params.preamble_symbols)) +
        ((sf <= 6ULL) ? 25ULL : 17ULL);
    const std::uint64_t t_preamble_ns = (preamble_quarter_symbols * t_sym_ns) / 4ULL;

    const std::int64_t pl_bits = 8LL * static_cast<std::int64_t>(payload_bytes);
    const std::int64_t sf_term = 4LL * static_cast<std::int64_t>(sf);
    const std::int64_t overhead_bits = (sf <= 6ULL) ? 8LL : 28LL;
    const std::int64_t crc_bits = params.crc_enabled ? 16LL : 0LL;
    const std::int64_t header_bits = params.implicit_header ? 20LL : 0LL;
    const std::int64_t numerator = pl_bits - sf_term + overhead_bits + crc_bits - header_bits;

    const std::int64_t effective_sf = (sf <= 6ULL)
                                          ? static_cast<std::int64_t>(sf)
                                          : static_cast<std::int64_t>(sf - (ldro ? 2ULL : 0ULL));
    const std::int64_t denominator = 4LL * effective_sf;

    std::uint64_t payload_symbols = 8ULL;
    if (numerator > 0 && denominator > 0)
    {
        const std::uint64_t blocks =
            static_cast<std::uint64_t>((numerator + denominator - 1LL) / denominator);
        payload_symbols += blocks * cr;
    }

    const std::uint64_t total_ns = t_preamble_ns + (payload_symbols * t_sym_ns);
    return (total_ns + 500ULL) / 1'000ULL;
}

/// @brief Abstract hardware contract for sub-GHz LoRa packet transceivers.
class ILoraTransceiver : public IHardwareComponent
{
public:
    [[nodiscard]] HardwareClass hardware_class() const noexcept final
    {
        return HardwareClass::LoraTransceiver;
    }

    [[nodiscard]] virtual LoraTransceiverCapabilities capabilities() const noexcept = 0;

    [[nodiscard]] virtual foundation::Status enter_standby() noexcept = 0;
    [[nodiscard]] virtual foundation::Status enter_frequency_synthesis() noexcept = 0;

    [[nodiscard]] virtual foundation::Status
    configure_modulation(const LoraModulationParameters& params) noexcept = 0;
    [[nodiscard]] virtual foundation::Status
    configure_regulator_mode(LoraRegulatorMode regulator_mode) noexcept = 0;
    [[nodiscard]] virtual foundation::Status
    configure_power_amplifier(const LoraPowerAmplifierConfig& pa_config) noexcept = 0;
    [[nodiscard]] virtual foundation::Status set_rx_boosted_gain(bool boosted_enabled) noexcept = 0;

    // Receive modes: continuous, exact microsecond window, and hardware sleep-interleaved duty
    // cycle.
    [[nodiscard]] virtual foundation::Status start_receive(bool low_power_duty_cycle) noexcept = 0;
    [[nodiscard]] virtual foundation::Status
    start_receive_window(std::uint32_t timeout_microseconds) noexcept = 0;
    [[nodiscard]] virtual foundation::Status
    start_receive_duty_cycle(const LoraRxDutyCycleWindow& window) noexcept = 0;

    // Channel Activity Detection (CSMA/CA before transmission).
    [[nodiscard]] virtual foundation::Status
    start_cad(const LoraCadParams& cad_params) noexcept = 0;

    // Blocking and non-blocking DIO1-driven frame transmission.
    [[nodiscard]] virtual foundation::Status
    transmit_frame(std::span<const std::uint8_t> payload) noexcept = 0;
    [[nodiscard]] virtual foundation::Status
    transmit_frame_async(std::span<const std::uint8_t> payload,
                         std::uint32_t tx_timeout_microseconds) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    read_received_frame(std::span<std::uint8_t> out_buffer,
                        LoraReceivedPacketStatus& out_status) noexcept = 0;

    // Hardware DIO1 / IRQ status & dispatch routing.
    [[nodiscard]] virtual foundation::Expected<LoraIrqMask>
    read_and_clear_irq_flags(LoraIrqMask flags_to_clear = kAllLoraIrqFlags) noexcept = 0;
    [[nodiscard]] virtual foundation::Status
    configure_irq_mask(LoraIrqMask enabled_flags, LoraDioIrqCallback callback = nullptr,
                       void* callback_context = nullptr) noexcept = 0;

    // RF telemetry & airtime budget calculation (for EU868 1%/10% duty-cycle enforcement).
    [[nodiscard]] virtual std::int16_t instantaneous_rssi_dbm() noexcept = 0;
    [[nodiscard]] virtual std::int32_t estimated_frequency_error_hz() noexcept = 0;
    [[nodiscard]] virtual std::uint64_t
    compute_airtime_microseconds(std::size_t payload_bytes) const noexcept = 0;

    // RF diagnostics / antenna tuning test modes.
    [[nodiscard]] virtual foundation::Status
    start_continuous_wave_test(std::uint32_t frequency_hz, std::int8_t tx_power_dbm) noexcept = 0;
    [[nodiscard]] virtual foundation::Status start_infinite_preamble_test() noexcept = 0;
};

} // namespace gbx::hardware::abstract
