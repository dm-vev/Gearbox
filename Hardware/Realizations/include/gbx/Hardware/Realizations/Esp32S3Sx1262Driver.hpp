/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Sx1262Driver.hpp
 *
 * Low-level SX1262 sub-GHz LoRa SPI command-frame codec and transceiver FSM
 * over an abstract `ISx1262Bus` transport. Bounded BUSY polling; zero heap.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::hardware::realizations
{

enum class Sx1262Opcode : std::uint8_t
{
    ClearIrqStatus = 0x02U,
    SetDioIrqParams = 0x08U,
    WriteRegister = 0x0DU,
    WriteBuffer = 0x0EU,
    GetIrqStatus = 0x12U,
    GetRxBufferStatus = 0x13U,
    GetPacketStatus = 0x14U,
    ReadBuffer = 0x1EU,
    SetStandby = 0x80U,
    SetRx = 0x82U,
    SetTx = 0x83U,
    SetSleep = 0x84U,
    SetRfFrequency = 0x86U,
    SetCadParams = 0x88U,
    SetPacketType = 0x8AU,
    SetModulationParams = 0x8BU,
    SetPacketParams = 0x8CU,
    SetTxParams = 0x8EU,
    SetBufferBaseAddress = 0x8FU,
    SetFallbackMode = 0x93U,
    SetRxDutyCycle = 0x94U,
    SetPaConfig = 0x95U,
    SetRegulatorMode = 0x96U,
    SetCad = 0xC5U,
};

enum class Sx1262RadioState : std::uint8_t
{
    Uninitialized = 0U,
    Sleep = 1U,
    StandbyRc = 2U,
    StandbyXosc = 3U,
    Tx = 4U,
    Rx = 5U,
    Fault = 6U,
    DutyCycle = 7U,
    Cad = 8U,
};

enum class Sx1262PacketType : std::uint8_t
{
    Gfsk = 0x00U,
    LoRa = 0x01U,
};

enum class Sx1262StandbyMode : std::uint8_t
{
    Rc = 0x00U,
    Xosc = 0x01U,
};

enum class Sx1262Bandwidth : std::uint8_t
{
    Bw7k8 = 0x00U,
    Bw10k4 = 0x08U,
    Bw15k6 = 0x01U,
    Bw20k8 = 0x09U,
    Bw31k25 = 0x02U,
    Bw41k7 = 0x0AU,
    Bw62k5 = 0x03U,
    Bw125k = 0x04U,
    Bw250k = 0x05U,
    Bw500k = 0x06U,
};

enum class Sx1262CodingRate : std::uint8_t
{
    Cr4_5 = 0x01U,
    Cr4_6 = 0x02U,
    Cr4_7 = 0x03U,
    Cr4_8 = 0x04U,
};

enum class Sx1262RampTime : std::uint8_t
{
    Ramp10us = 0x00U,
    Ramp20us = 0x01U,
    Ramp40us = 0x02U,
    Ramp80us = 0x03U,
    Ramp200us = 0x04U,
    Ramp800us = 0x05U,
    Ramp1700us = 0x06U,
    Ramp3400us = 0x07U,
};

struct Sx1262PaConfig
{
    std::uint8_t paDutyCycle{0x04U};
    std::uint8_t hpMax{0x07U};
    std::uint8_t deviceSel{0x00U};
    std::uint8_t paLut{0x01U};
};

struct Sx1262ModulationConfig
{
    std::uint8_t spreadingFactor{7U};
    Sx1262Bandwidth bandwidth{Sx1262Bandwidth::Bw125k};
    Sx1262CodingRate codingRate{Sx1262CodingRate::Cr4_5};
    bool lowDataRateOptimize{false};
};

struct Sx1262PacketConfig
{
    std::uint16_t preambleLength{8U};
    bool implicitHeader{false};
    std::uint8_t payloadLength{0U};
    bool crcEnabled{true};
    bool invertIq{false};
};

struct Sx1262RxBufferStatus
{
    std::uint8_t payloadLength{0U};
    std::uint8_t startPointer{0U};
};

struct Sx1262PacketStatus
{
    std::int16_t rssiPktDbm{0};
    std::int8_t snrQuarterDb{0};
    std::int16_t signalRssiDbm{0};
};

// Abstract SPI + pin transport boundary for the SX1262 transceiver driver.
class ISx1262Bus
{
public:
    virtual ~ISx1262Bus() = default;

    [[nodiscard]] virtual foundation::Status Transfer(std::span<const std::uint8_t> txData,
                                                      std::span<std::uint8_t> rxData) noexcept = 0;
    [[nodiscard]] virtual bool ReadBusy() const noexcept = 0;
    [[nodiscard]] virtual bool ReadDio1() const noexcept = 0;
    virtual void SetReset(bool asserted) noexcept = 0;
    virtual void DelayUs(std::uint32_t microseconds) noexcept = 0;
};

// Layer 1 SX1262 SPI command frame codec with transceiver FSM tracking.
class Esp32S3Sx1262Driver
{
public:
    static constexpr std::uint32_t kXtalFrequencyHz = 32'000'000U;
    static constexpr std::uint32_t kMinFrequencyHz = 150'000'000U;
    static constexpr std::uint32_t kMaxFrequencyHz = 960'000'000U;
    static constexpr std::int8_t kMinTxPowerDbm = -9;
    static constexpr std::int8_t kMaxTxPowerDbm = 22;
    static constexpr std::uint32_t kMaxTimeoutSteps = 0x00FFFFFFU;
    static constexpr std::size_t kMaxPayloadBytes = 255U;
    static constexpr std::uint32_t kDefaultBusyTimeoutPolls = 2'000U;
    static constexpr std::uint32_t kBusyPollDelayUs = 10U;

    explicit Esp32S3Sx1262Driver(
        ISx1262Bus& bus, std::uint32_t busyTimeoutPolls = kDefaultBusyTimeoutPolls) noexcept;

    [[nodiscard]] static constexpr std::uint32_t
    ComputeRfFrequencyRegister(std::uint32_t frequencyHz) noexcept
    {
        return static_cast<std::uint32_t>((static_cast<std::uint64_t>(frequencyHz) << 25U) /
                                          static_cast<std::uint64_t>(kXtalFrequencyHz));
    }

    [[nodiscard]] static constexpr std::int16_t DecodeRssiDbm(std::uint8_t rawRssi) noexcept
    {
        return static_cast<std::int16_t>(-static_cast<std::int16_t>(rawRssi >> 1U));
    }

    [[nodiscard]] static constexpr std::int8_t DecodeSnrQuarterDb(std::uint8_t rawSnr) noexcept
    {
        return static_cast<std::int8_t>(rawSnr);
    }

    [[nodiscard]] Sx1262RadioState State() const noexcept { return m_state; }
    [[nodiscard]] bool ReadDio1() const noexcept { return m_bus.ReadDio1(); }

    [[nodiscard]] foundation::Status HardwareReset() noexcept;
    [[nodiscard]] foundation::Status SetSleep(std::uint8_t sleepConfig) noexcept;
    [[nodiscard]] foundation::Status SetStandby(Sx1262StandbyMode mode) noexcept;
    [[nodiscard]] foundation::Status SetPacketType(Sx1262PacketType packetType) noexcept;
    [[nodiscard]] foundation::Status SetRfFrequency(std::uint32_t frequencyHz) noexcept;
    [[nodiscard]] foundation::Status SetPaConfig(const Sx1262PaConfig& config) noexcept;
    [[nodiscard]] foundation::Status SetTxParams(std::int8_t powerDbm,
                                                 Sx1262RampTime rampTime) noexcept;
    [[nodiscard]] foundation::Status SetBufferBaseAddress(std::uint8_t txBaseAddress,
                                                          std::uint8_t rxBaseAddress) noexcept;
    [[nodiscard]] foundation::Status
    SetModulationParams(const Sx1262ModulationConfig& config) noexcept;
    [[nodiscard]] foundation::Status SetPacketParams(const Sx1262PacketConfig& config) noexcept;
    [[nodiscard]] foundation::Status SetDioIrqParams(std::uint16_t irqMask, std::uint16_t dio1Mask,
                                                     std::uint16_t dio2Mask,
                                                     std::uint16_t dio3Mask) noexcept;
    [[nodiscard]] foundation::Expected<std::uint16_t> GetIrqStatus() noexcept;
    [[nodiscard]] foundation::Status ClearIrqStatus(std::uint16_t irqMask) noexcept;
    [[nodiscard]] foundation::Status WriteBuffer(std::uint8_t offset,
                                                 std::span<const std::uint8_t> payload) noexcept;
    [[nodiscard]] foundation::Status ReadBuffer(std::uint8_t offset,
                                                std::span<std::uint8_t> outPayload) noexcept;
    [[nodiscard]] foundation::Expected<Sx1262RxBufferStatus> GetRxBufferStatus() noexcept;
    [[nodiscard]] foundation::Expected<Sx1262PacketStatus> GetPacketStatus() noexcept;
    [[nodiscard]] foundation::Status SetTx(std::uint32_t timeoutSteps) noexcept;
    [[nodiscard]] foundation::Status SetRx(std::uint32_t timeoutSteps) noexcept;
    [[nodiscard]] foundation::Status SetRegulatorMode(bool useDcDc) noexcept;
    [[nodiscard]] foundation::Status SetRxDutyCycle(std::uint32_t rxSteps,
                                                    std::uint32_t sleepSteps) noexcept;
    [[nodiscard]] foundation::Status SetCadParams(std::uint8_t symbolNum, std::uint8_t detPeak,
                                                  std::uint8_t detMin, std::uint8_t exitMode,
                                                  std::uint32_t timeoutSteps) noexcept;
    [[nodiscard]] foundation::Status SetCad() noexcept;
    [[nodiscard]] foundation::Status SetRxGain(bool boosted) noexcept;
    [[nodiscard]] foundation::Status SetFallbackMode(std::uint8_t mode) noexcept;
    [[nodiscard]] foundation::Status SetTxPowerAdaptive(std::int8_t lastPeerSnrQdb,
                                                        std::int8_t maxAllowedDbm,
                                                        Sx1262RampTime rampTime) noexcept;

private:
    [[nodiscard]] foundation::Status WaitWhileBusy() noexcept;
    [[nodiscard]] foundation::Status ExecuteCommand(std::span<const std::uint8_t> txData,
                                                    std::span<std::uint8_t> rxData) noexcept;
    [[nodiscard]] foundation::Status WriteCommand(std::span<const std::uint8_t> txData) noexcept;
    [[nodiscard]] foundation::Status WriteModeCommand(Sx1262Opcode opcode,
                                                      std::uint32_t timeoutSteps,
                                                      Sx1262RadioState nextState) noexcept;

    ISx1262Bus& m_bus;
    std::uint32_t m_busyTimeoutPolls{kDefaultBusyTimeoutPolls};
    Sx1262RadioState m_state{Sx1262RadioState::Uninitialized};
};

} // namespace gbx::hardware::realizations
