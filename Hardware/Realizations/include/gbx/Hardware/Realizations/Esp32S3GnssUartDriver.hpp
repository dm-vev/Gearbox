/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3GnssUartDriver.hpp
 *
 * Bare-metal ESP32-S3 UART1 GNSS driver (RX GPIO 44 alongside TX GPIO 43 @ 9600/38400 baud)
 * with ring-buffered NMEA-0183 ($GNGGA/$GNRMC/$GNGSA/$GPGSV) and UBX-NAV-PVT binary parsing.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero FreeRTOS, zero heap.
 *   - Never touches GPIOs 26..37 (reserved for Octal Flash/PSRAM).
 *   - Zero OS or application domain concepts inside Layer 1 Hardware.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/GnssReceiver.hpp"

namespace gbx::hardware::realizations
{

/// @brief UART1 pin and baud configuration for the u-blox GNSS receiver.
struct Esp32S3GnssUartConfig
{
    static constexpr std::uint32_t kUart1Base = 0x60010000U;
    static constexpr std::uint32_t kSystemPeripClkEn0Reg = 0x600C0018U;
    static constexpr std::uint32_t kSystemPeripRstEn0Reg = 0x600C0020U;
    static constexpr std::uint32_t kSystemUart1ClkRstBit = 1U << 5U;
    static constexpr std::uint32_t kGpioFuncInSelBase = 0x60004154U;
    static constexpr std::uint32_t kGpioFuncOutSelBase = 0x60004554U;
    static constexpr std::uint32_t kGpioInSelMatrixEnable = 1U << 7U;
    static constexpr std::uint32_t kSigUart1RxdIn = 15U;
    static constexpr std::uint32_t kSigUart1TxdOut = 15U;

    std::uint8_t rxGpio{44U};      ///< UART1 RX connected to GNSS TX (GPIO 44).
    std::uint8_t txGpio{43U};      ///< UART1 TX connected to GNSS RX (GPIO 43).
    std::uint32_t baudRate{9600U}; ///< Supported baud rates: 9600 or 38400 bps.

    [[nodiscard]] constexpr bool IsValid() const noexcept
    {
        const bool rxOk = rxGpio <= 48U && (rxGpio < 26U || rxGpio > 37U);
        const bool txOk = txGpio <= 48U && (txGpio < 26U || txGpio > 37U);
        return rxOk && txOk && rxGpio != txGpio && (baudRate == 9600U || baudRate == 38400U);
    }
};

/// @brief Compact single-satellite skyview entry populated from NMEA GSV sentences.
struct GnssSatelliteEntry
{
    std::uint8_t prn{0U};       ///< Satellite PRN / SV identifier.
    std::uint8_t elevation{0U}; ///< Elevation angle in degrees (`0..90`).
    std::uint16_t azimuth{0U};  ///< Azimuth angle in degrees (`0..359`).
    std::uint8_t snrDbHz{0U};   ///< Carrier-to-noise ratio in dB-Hz.
    bool valid{false};          ///< True when populated from a verified GSV sentence.
};

/// @brief Streaming parser telemetry counters for diagnostics.
struct GnssParserStats
{
    std::uint32_t nmeaValidCount{0U};
    std::uint32_t nmeaChecksumErrors{0U};
    std::uint32_t ubxNavPvtCount{0U};
    std::uint32_t ubxChecksumErrors{0U};
    std::uint32_t ringOverflows{0U};
};

/// @brief Pure-protocol NMEA-0183 + UBX-NAV-PVT incremental state machine (zero heap).
class GnssProtocolParser
{
public:
    static constexpr std::size_t kMaxNmeaLength = 128U;
    static constexpr std::size_t kMaxUbxPayload = 100U;
    static constexpr std::size_t kMaxSatellites = 16U;

    /// @brief Feeds one byte through the dual NMEA/UBX parser state machine.
    /// @return True when a complete checksum-verified sentence/packet updated `outFix`.
    bool FeedByte(std::uint8_t byte, abstract::GnssRawFix& outFix) noexcept;

    /// @brief Resets transient parser state without clearing accumulated stats.
    void ResetState() noexcept;

    void BeginBatch() noexcept { m_positionUpdated = m_timeUpdated = false; }
    void LostBytes() noexcept
    {
        ++m_stats.ringOverflows;
        ResetState();
    }
    [[nodiscard]] bool PositionUpdated() const noexcept { return m_positionUpdated; }
    [[nodiscard]] bool TimeUpdated() const noexcept { return m_timeUpdated; }

    /// @brief Returns parsed GSV satellite list snapshot.
    [[nodiscard]] std::span<const GnssSatelliteEntry> Satellites() const noexcept
    {
        return std::span<const GnssSatelliteEntry>{m_sats.data(), m_satCount};
    }

    /// @brief Returns parser diagnostic counters.
    [[nodiscard]] const GnssParserStats& Stats() const noexcept { return m_stats; }

    /// @brief Computes exact Unix epoch seconds from UTC calendar date and time (Hinnant
    /// algorithm).
    [[nodiscard]] static std::int64_t CalendarToUnixSeconds(std::uint16_t year, std::uint8_t month,
                                                            std::uint8_t day, std::uint8_t hour,
                                                            std::uint8_t minute,
                                                            std::uint8_t second) noexcept;

    /// @brief Validates an NMEA-0183 sentence XOR checksum (`$...*HH`).
    [[nodiscard]] static bool VerifyNmeaChecksum(std::string_view sentence) noexcept;

    /// @brief Computes 2-byte UBX Fletcher-8 checksum over `[class, id, lenL, lenH, payload...]`.
    static void ComputeUbxChecksum(std::span<const std::uint8_t> data, std::uint8_t& outA,
                                   std::uint8_t& outB) noexcept;

private:
    enum class ParseState : std::uint8_t
    {
        Idle = 0U,
        NmeaBody = 1U,
        UbxSync2 = 2U,
        UbxHeader = 3U,
        UbxPayload = 4U,
        UbxCkA = 5U,
        UbxCkB = 6U,
    };

    bool FeedUbxByte(std::uint8_t byte, abstract::GnssRawFix& outFix) noexcept;
    bool DispatchNmeaSentence(abstract::GnssRawFix& outFix) noexcept;
    bool ParseGga(std::string_view body, abstract::GnssRawFix& outFix) noexcept;
    bool ParseRmc(std::string_view body, abstract::GnssRawFix& outFix) noexcept;
    bool ParseGsa(std::string_view body, abstract::GnssRawFix& outFix) noexcept;
    bool ParseGsv(std::string_view body, abstract::GnssRawFix& outFix) noexcept;
    bool DispatchUbxNavPvt(abstract::GnssRawFix& outFix) noexcept;

    bool m_positionUpdated{}, m_timeUpdated{};
    ParseState m_state{ParseState::Idle};
    std::array<char, kMaxNmeaLength> m_nmeaBuf{};
    std::size_t m_nmeaLen{0U};
    std::array<std::uint8_t, 4U> m_ubxHdr{};
    std::size_t m_ubxHdrLen{0U};
    std::array<std::uint8_t, kMaxUbxPayload> m_ubxPayload{};
    std::uint16_t m_ubxExpectedLen{0U};
    std::uint16_t m_ubxPayloadLen{0U};
    std::uint8_t m_ubxCkA{0U};
    std::uint8_t m_ubxCkB{0U};
    std::uint8_t m_ubxRxCkA{0U};
    std::array<GnssSatelliteEntry, kMaxSatellites> m_sats{};
    std::size_t m_satCount{0U};
    GnssParserStats m_stats{};
};

/// @brief ESP32-S3 UART1 GNSS receiver driver implementing `abstract::IGnssReceiver`.
class Esp32S3GnssUartDriver final : public abstract::IGnssReceiver
{
public:
    static constexpr std::size_t kRxRingBytes = 256U;

    Esp32S3GnssUartDriver() noexcept = default;

    /// @brief Applies pin/baud settings before `initialize()`.
    [[nodiscard]] foundation::Status SetUartConfig(const Esp32S3GnssUartConfig& config) noexcept;

    [[nodiscard]] std::string_view component_name() const noexcept override
    {
        return "esp32s3.uart1.gnss";
    }
    [[nodiscard]] foundation::Status initialize() noexcept override;
    [[nodiscard]] foundation::Status Shutdown() noexcept;
    [[nodiscard]] foundation::Status
    set_power_state(abstract::HardwarePowerState targetState) noexcept override;
    [[nodiscard]] abstract::HardwarePowerState power_state() const noexcept override;
    [[nodiscard]] abstract::HardwareHealthReport health_report() const noexcept override;

    [[nodiscard]] foundation::Status
    configure_receiver(const abstract::GnssReceiverConfiguration& config) noexcept override;
    [[nodiscard]] foundation::Status
    restart(abstract::GnssRestartMode restartMode) noexcept override;
    [[nodiscard]] foundation::Status
    set_power_save_profile(abstract::GnssPowerSaveProfile profile) noexcept override;
    [[nodiscard]] abstract::GnssPowerSaveProfile power_save_profile() const noexcept override
    {
        return m_powerProfile;
    }

    [[nodiscard]] foundation::Expected<std::size_t> pump_serial_stream() noexcept override;
    [[nodiscard]] foundation::Status
    poll_latest_fix(abstract::GnssRawFix& outFix) noexcept override;
    [[nodiscard]] foundation::Status
    latest_pps_pulse(abstract::GnssPpsPulseSnapshot& outPps) const noexcept override;

    /// @brief Enqueues raw UART bytes into the internal RX ring (ISR or host test feed).
    void EnqueueRxBytes(std::span<const std::uint8_t> bytes) noexcept;

    /// @brief Builds a UBX-RXM-PMREQ software backup command frame into `outFrame`.
    [[nodiscard]] static std::size_t
    BuildUbxBackupCommand(std::uint32_t durationMs, std::span<std::uint8_t, 16U> outFrame) noexcept;

    /// @brief Builds a UBX-CFG-RST command frame for hot/warm/cold restart into `outFrame`.
    [[nodiscard]] static std::size_t
    BuildUbxRestartCommand(abstract::GnssRestartMode mode,
                           std::span<std::uint8_t, 12U> outFrame) noexcept;

    /// @brief Read-only access to the latest GSV satellite snapshot.
    [[nodiscard]] std::span<const GnssSatelliteEntry> Satellites() const noexcept
    {
        return m_parser.Satellites();
    }

    /// @brief Read-only access to NMEA/UBX parser diagnostic counters.
    [[nodiscard]] const GnssParserStats& ParserStats() const noexcept { return m_parser.Stats(); }

    [[nodiscard]] bool PositionUpdated() const noexcept { return m_parser.PositionUpdated(); }
    [[nodiscard]] bool TimeUpdated() const noexcept { return m_parser.TimeUpdated(); }

    /// @brief Returns configured UART1 RX/TX pins and baud rate.
    [[nodiscard]] const Esp32S3GnssUartConfig& UartConfig() const noexcept { return m_uartConfig; }

private:
    void ResetStream() noexcept;
    [[nodiscard]] foundation::Status ConfigureUart1Hardware() noexcept;
    [[nodiscard]] foundation::Status WriteUart1Tx(std::span<const std::uint8_t> frame) noexcept;
    void DrainHardwareRxFifo() noexcept;

    Esp32S3GnssUartConfig m_uartConfig{};
    abstract::GnssReceiverConfiguration m_rxConfig{};
    abstract::GnssPowerSaveProfile m_powerProfile{
        abstract::GnssPowerSaveProfile::ContinuousFullPerformance};
    abstract::HardwarePowerState m_powerState{abstract::HardwarePowerState::PoweredOff};
    abstract::GnssRawFix m_latestFix{};
    GnssProtocolParser m_parser{};
    std::array<std::uint8_t, kRxRingBytes> m_rxRing{};
    std::uint16_t m_rxHead{0U};
    std::uint16_t m_rxTail{0U};
    std::uint16_t m_rxCount{0U};
    bool m_initialized{false};
};

static_assert(Esp32S3GnssUartConfig{}.IsValid(),
              "Default T-Deck Plus GNSS UART1 config must be valid");

} // namespace gbx::hardware::realizations
