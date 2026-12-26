/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Controllers
 * Module: GbxHardwareControllers
 * File:   UbloxGnssController.hpp
 *
 * u-blox M8/M10 serial GNSS controller implementing NMEA-0183 and UBX binary
 * framing, Fletcher-8 checksums, power-save modes, and 1PPS GPIO edge
 * timestamping. Zero heap allocation; snapshots guarded by SequenceLock.
 */
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Hardware/Abstract/Buses.hpp"
#include "gbx/Hardware/Abstract/GnssReceiver.hpp"

namespace gbx::hardware::controllers
{

/// @brief Fletcher-8 checksum pair appended to every UBX binary frame.
struct UbxFrameChecksum
{
    std::uint8_t ck_a{0};
    std::uint8_t ck_b{0};
};

/// @brief u-blox M8/M10 NMEA-0183 + UBX binary serial GNSS controller.
class UbloxGnssController final : public abstract::IGnssReceiver
{
public:
    static constexpr std::uint8_t kUbxSyncChar1 = 0xB5U;
    static constexpr std::uint8_t kUbxSyncChar2 = 0x62U;
    static constexpr std::size_t kParserBufferBytes = 256;

    UbloxGnssController(abstract::IUartChannel& uart, abstract::IGpioPin* power_gate_pin = nullptr,
                        abstract::IGpioPin* pps_input_pin = nullptr) noexcept
        : uart_(uart)
        , power_gate_pin_(power_gate_pin)
        , pps_input_pin_(pps_input_pin)
    {
    }

    // Fletcher-8 checksum computed over `[msg_class, msg_id, len_lo, len_hi, payload...]`.
    [[nodiscard]] static constexpr UbxFrameChecksum
    compute_ubx_checksum(std::uint8_t message_class, std::uint8_t message_id,
                         std::span<const std::uint8_t> payload) noexcept
    {
        std::uint8_t ck_a = 0;
        std::uint8_t ck_b = 0;
        const auto accumulate = [&](std::uint8_t byte_val) noexcept
        {
            ck_a = static_cast<std::uint8_t>(ck_a + byte_val);
            ck_b = static_cast<std::uint8_t>(ck_b + ck_a);
        };
        accumulate(message_class);
        accumulate(message_id);
        accumulate(static_cast<std::uint8_t>(payload.size() & 0xFFU));
        accumulate(static_cast<std::uint8_t>((payload.size() >> 8U) & 0xFFU));
        for (const std::uint8_t byte_val : payload)
        {
            accumulate(byte_val);
        }
        return UbxFrameChecksum{ck_a, ck_b};
    }

    [[nodiscard]] std::string_view component_name() const noexcept override
    {
        return "u-blox M8/M10 Serial GNSS Receiver";
    }
    [[nodiscard]] foundation::Status initialize() noexcept override;
    [[nodiscard]] foundation::Status
    set_power_state(abstract::HardwarePowerState target_state) noexcept override;
    [[nodiscard]] abstract::HardwarePowerState power_state() const noexcept override
    {
        return power_state_;
    }

    [[nodiscard]] foundation::Status
    configure_receiver(const abstract::GnssReceiverConfiguration& config) noexcept override;
    [[nodiscard]] foundation::Status
    restart(abstract::GnssRestartMode restart_mode) noexcept override;
    [[nodiscard]] foundation::Status
    set_power_save_profile(abstract::GnssPowerSaveProfile profile) noexcept override;
    [[nodiscard]] abstract::GnssPowerSaveProfile power_save_profile() const noexcept override
    {
        return power_save_profile_;
    }

    [[nodiscard]] foundation::Expected<std::size_t> pump_serial_stream() noexcept override;
    [[nodiscard]] foundation::Status
    poll_latest_fix(abstract::GnssRawFix& out_fix) noexcept override;
    [[nodiscard]] foundation::Status
    latest_pps_pulse(abstract::GnssPpsPulseSnapshot& out_pps) const noexcept override;

    // Sends a framed UBX binary command `[0xB5, 0x62, class, id, len_le16, payload, ck_a, ck_b]`.
    [[nodiscard]] foundation::Status
    send_ubx_command(std::uint8_t message_class, std::uint8_t message_id,
                     std::span<const std::uint8_t> payload) noexcept;

    // Records a 1PPS rising edge captured at `monotonic_ns` from GPIO ISR or host timer.
    void record_pps_rising_edge(std::uint64_t monotonic_ns) noexcept;

private:
    static void on_pps_gpio_edge(void* raw_self, bool pin_high) noexcept;

    abstract::IUartChannel& uart_;
    abstract::IGpioPin* power_gate_pin_{nullptr};
    abstract::IGpioPin* pps_input_pin_{nullptr};
    mutable foundation::SequenceLock snapshot_lock_{};
    abstract::GnssReceiverConfiguration active_config_{};
    abstract::GnssRawFix latest_fix_{};
    abstract::GnssPpsPulseSnapshot latest_pps_{};
    abstract::HardwarePowerState power_state_{abstract::HardwarePowerState::PoweredOff};
    abstract::GnssPowerSaveProfile power_save_profile_{
        abstract::GnssPowerSaveProfile::ContinuousFullPerformance};
    std::array<std::uint8_t, kParserBufferBytes> frame_accumulator_{};
    std::size_t frame_accumulator_length_{0};
    std::atomic<std::uint64_t> pps_edge_counter_{0};
};

} // namespace gbx::hardware::controllers
