/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Sx1262Transceiver.hpp
 *
 * SPI2-arbitrated SX1262 transceiver controller with DIO1 IRQ, CAD, and RX duty-cycle.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Controllers/SpiArbiterQueue.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Sx1262Driver.hpp"

namespace gbx::hardware::realizations
{

// SX1262 hardware IRQ bit definitions (datasheet section 13.3.1).
struct Sx1262IrqBits
{
    static constexpr std::uint16_t kTxDone = 1U << 0U;
    static constexpr std::uint16_t kRxDone = 1U << 1U;
    static constexpr std::uint16_t kPreambleDetected = 1U << 2U;
    static constexpr std::uint16_t kSyncWordValid = 1U << 3U;
    static constexpr std::uint16_t kHeaderValid = 1U << 4U;
    static constexpr std::uint16_t kHeaderError = 1U << 5U;
    static constexpr std::uint16_t kCrcError = 1U << 6U;
    static constexpr std::uint16_t kCadDone = 1U << 7U;
    static constexpr std::uint16_t kCadDetected = 1U << 8U;
    static constexpr std::uint16_t kTimeout = 1U << 9U;
    static constexpr std::uint16_t kAll = 0x03FFU;
};

struct Sx1262RfProfile
{
    std::uint32_t frequencyHz{869'525'000U};
    Sx1262Bandwidth bandwidth{Sx1262Bandwidth::Bw250k};
    std::uint8_t spreadingFactor{11U};
    Sx1262CodingRate codingRate{Sx1262CodingRate::Cr4_5};
    std::uint16_t syncWord{0x2B24U};
    std::uint16_t preambleLength{16U};
    std::int8_t txPowerDbm{14};
    bool lowDataRateOptimize{false};
    bool crcEnabled{true};
    bool invertIq{false};
    bool boostedRxGain{true};
    bool useDcDcRegulator{true};
    bool useDio2RfSwitch{true};
    bool useDio3Tcxo{false};
};

struct Sx1262IrqEvent
{
    std::uint16_t rawIrqFlags{0U};
    bool txDone{false};
    bool rxDone{false};
    bool cadDone{false};
    bool cadDetected{false};
    bool crcError{false};
    bool headerError{false};
    bool timeout{false};
    std::size_t rxBytes{0U};
    Sx1262PacketStatus packetStatus{};
};

// Coordinates every SX1262 SPI transfer through the shared SPI2 priority arbiter
// so display, storage, and radio transactions never contend on chip select.
class Sx1262ArbitratedBus final : public ISx1262Bus
{
public:
    static constexpr std::uint8_t kDefaultRadioCsGpio = 9U;
    static constexpr std::uint32_t kDefaultRadioSpiHz = 8'000'000U;

    Sx1262ArbitratedBus(ISx1262Bus& physicalBus, controllers::SpiArbiterQueue& arbiter,
                        std::uint8_t clientSlot) noexcept;

    [[nodiscard]] static foundation::Expected<std::uint8_t>
    RegisterRadioClient(controllers::SpiArbiterQueue& arbiter,
                        std::uint8_t csGpio = kDefaultRadioCsGpio,
                        std::uint32_t clockHz = kDefaultRadioSpiHz) noexcept;

    [[nodiscard]] foundation::Status Transfer(std::span<const std::uint8_t> txData,
                                              std::span<std::uint8_t> rxData) noexcept override;
    [[nodiscard]] bool ReadBusy() const noexcept override { return m_physicalBus.ReadBusy(); }
    [[nodiscard]] bool ReadDio1() const noexcept override { return m_physicalBus.ReadDio1(); }
    void SetReset(bool asserted) noexcept override { m_physicalBus.SetReset(asserted); }
    void DelayUs(std::uint32_t microseconds) noexcept override
    {
        m_physicalBus.DelayUs(microseconds);
    }

    [[nodiscard]] std::uint64_t ArbitratedTransfers() const noexcept
    {
        return m_arbitratedTransfers;
    }
    [[nodiscard]] std::uint32_t ArbiterContentions() const noexcept { return m_contentions; }

private:
    ISx1262Bus& m_physicalBus;
    controllers::SpiArbiterQueue& m_arbiter;
    std::uint8_t m_clientSlot{controllers::SpiArbiterQueue::kInvalidSlot};
    std::uint64_t m_arbitratedTransfers{0ULL};
    std::uint32_t m_contentions{0U};
};

// High-level Layer 1 SX1262 transceiver controller providing SPI2-arbitrated TX/RX,
// DIO1 interrupt dispatch, hardware CAD, RX duty-cycle, and live RF profile switching.
class Esp32S3Sx1262Transceiver
{
public:
    static constexpr std::uint16_t kRegLoRaSyncWordMsb = 0x0740U;
    static constexpr std::uint8_t kDefaultTxBase = 0x00U;
    static constexpr std::uint8_t kDefaultRxBase = 0x80U;
    static constexpr std::uint32_t kRxContinuousTimeout = 0x00FFFFFFU;

    explicit Esp32S3Sx1262Transceiver(
        ISx1262Bus& bus,
        std::uint32_t busyTimeoutPolls = Esp32S3Sx1262Driver::kDefaultBusyTimeoutPolls) noexcept;

    [[nodiscard]] foundation::Status Initialize(const Sx1262RfProfile& profile) noexcept;
    [[nodiscard]] foundation::Status ApplyRfProfile(const Sx1262RfProfile& profile) noexcept;
    [[nodiscard]] foundation::Status Standby() noexcept;
    [[nodiscard]] foundation::Status StartRxContinuous() noexcept
    {
        return StartRxContinuous(m_profile.boostedRxGain);
    }
    [[nodiscard]] foundation::Status StartRxContinuous(bool boosted) noexcept;
    [[nodiscard]] foundation::Status StartRxDutyCycle(std::uint32_t rxSteps,
                                                      std::uint32_t sleepSteps) noexcept;
    [[nodiscard]] foundation::Status StartCad(std::uint8_t symbolNum = 2U,
                                              std::uint8_t detPeak = 23U,
                                              std::uint8_t detMin = 10U) noexcept;
    [[nodiscard]] foundation::Status
    TransmitFrame(std::span<const std::uint8_t> payload,
                  std::uint32_t txTimeoutSteps = 0x010000U) noexcept;
    [[nodiscard]] foundation::Expected<Sx1262IrqEvent>
    PollDio1Irq(std::span<std::uint8_t> rxPayloadBuffer, bool forceReadIrq = false) noexcept;

    [[nodiscard]] foundation::Status EnterSleep(bool warmStart = true) noexcept;
    [[nodiscard]] Sx1262RadioState State() const noexcept { return m_driver.State(); }
    [[nodiscard]] const Sx1262RfProfile& ActiveProfile() const noexcept { return m_profile; }
    [[nodiscard]] std::uint32_t ProfileSwitchCount() const noexcept { return m_profileSwitches; }
    [[nodiscard]] std::uint64_t TxCount() const noexcept { return m_txCount; }
    [[nodiscard]] std::uint64_t RxCount() const noexcept { return m_rxCount; }
    [[nodiscard]] std::uint64_t CadBusyCount() const noexcept { return m_cadBusyCount; }

private:
    static constexpr std::uint8_t kOpcodeClearDeviceErrors = 0x07U;
    static constexpr std::uint8_t kOpcodeCalibrate = 0x89U;
    static constexpr std::uint8_t kOpcodeSetDio3TcxoCtrl = 0x97U;
    static constexpr std::uint8_t kOpcodeCalibrateImage = 0x98U;
    static constexpr std::uint8_t kOpcodeSetDio2RfSwitchCtrl = 0x9DU;

    [[nodiscard]] foundation::Status PrepareReceive() noexcept;
    [[nodiscard]] foundation::Status WaitWhileBusy() noexcept;
    [[nodiscard]] foundation::Status SendRawCommand(std::span<const std::uint8_t> cmd) noexcept;
    [[nodiscard]] foundation::Status WriteSyncWord(std::uint16_t syncWord) noexcept;
    [[nodiscard]] foundation::Status CalibrateImageForBand(std::uint32_t frequencyHz) noexcept;
    [[nodiscard]] foundation::Status
    ConfigureBoardControls(const Sx1262RfProfile& profile) noexcept;

    ISx1262Bus& m_bus;
    Esp32S3Sx1262Driver m_driver;
    std::uint32_t m_busyTimeoutPolls{Esp32S3Sx1262Driver::kDefaultBusyTimeoutPolls};
    Sx1262RfProfile m_profile{};
    std::uint32_t m_profileSwitches{0U};
    std::uint64_t m_txCount{0ULL};
    std::uint64_t m_rxCount{0ULL};
    std::uint64_t m_cadBusyCount{0ULL};
    bool m_initialized{false};
    bool m_coldSleep{};
};

} // namespace gbx::hardware::realizations
