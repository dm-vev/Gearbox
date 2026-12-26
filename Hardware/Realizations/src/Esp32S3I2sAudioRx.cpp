/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3I2sAudioRx.cpp
 *
 * ESP32-S3 I2S1/ES7210 GDMA RX microphone capture implementation using a 2 x 2 KiB
 * caller-supplied internal DRAM ping-pong descriptor ring.
 */

#include "gbx/Hardware/Realizations/Esp32S3I2sAudioDriver.hpp"

#include <cstring>

namespace gbx::hardware::realizations
{
namespace
{

constexpr std::uint32_t kI2sRxConfOffset = 0x20U;
constexpr std::uint32_t kI2sRxConf1Offset = 0x28U;
constexpr std::uint32_t kI2sRxClkmConfOffset = 0x30U;
constexpr std::uint32_t kI2sRxClkmDivOffset = 0x38U;
constexpr std::uint32_t kGdmaChStride = 0xC0U;
constexpr std::uint32_t kGdmaInConf0Offset = 0x00U;
constexpr std::uint32_t kGdmaInLinkOffset = 0x20U;
constexpr std::uint32_t kGdmaInPeriSelOffset = 0x54U;

#if defined(GEARBOX_TARGET_ESP32S3)
inline void MmioWrite(std::uint32_t addr, std::uint32_t val) noexcept
{
    *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr)) = val;
}
[[nodiscard]] inline std::uint32_t MmioRead(std::uint32_t addr) noexcept
{
    return *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr));
}
#endif

[[nodiscard]] std::uint16_t SampleAbs(std::int16_t sample) noexcept
{
    const std::int32_t v = static_cast<std::int32_t>(sample);
    return static_cast<std::uint16_t>(v < 0 ? -v : v);
}

} // namespace

foundation::Status Esp32S3I2sAudioInput::BindRxDmaArena(std::span<std::uint8_t> dmaArenaBytes,
                                                        const Esp32S3I2sConfig& config) noexcept
{
    if (!config.ArePinsValid() || dmaArenaBytes.size() < Esp32S3I2sConfig::kTotalDmaArenaBytes ||
        ((reinterpret_cast<std::uintptr_t>(dmaArenaBytes.data()) & 0x0FU) != 0U))
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_config = config;
    m_rxArena = dmaArenaBytes.first(Esp32S3I2sConfig::kTotalDmaArenaBytes);
    std::memset(m_rxArena.data(), 0, m_rxArena.size());
    m_rxRingHead = 0U;
    m_rxRingTail = 0U;
    m_rxRingCount = 0U;
    BuildRxDescriptorRing();
    return foundation::Status::ok();
}

void Esp32S3I2sAudioInput::BuildRxDescriptorRing() noexcept
{
    const auto d0 = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&m_rxDesc[0]));
    const auto d1 = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&m_rxDesc[1]));
    const auto b0 = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(m_rxArena.data()));
    const auto b1 = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(
        m_rxArena.data() + Esp32S3I2sConfig::kPingPongBufferBytes));
    m_rxDesc[0].bufferAddr = b0;
    m_rxDesc[0].nextAddr = d1;
    m_rxDesc[0].ConfigureTransfer(Esp32S3I2sConfig::kPingPongBufferBytes, 0U, false, true);
    m_rxDesc[1].bufferAddr = b1;
    m_rxDesc[1].nextAddr = d0;
    m_rxDesc[1].ConfigureTransfer(Esp32S3I2sConfig::kPingPongBufferBytes, 0U, false, true);
}

void Esp32S3I2sAudioInput::ConfigureI2s1Hardware() noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    MmioWrite(Esp32S3I2sConfig::kSystemPeripClkEn0Reg,
              MmioRead(Esp32S3I2sConfig::kSystemPeripClkEn0Reg) | Esp32S3I2sConfig::kI2s1ClkRstBit);
    MmioWrite(Esp32S3I2sConfig::kSystemPeripClkEn1Reg,
              MmioRead(Esp32S3I2sConfig::kSystemPeripClkEn1Reg) | Esp32S3I2sConfig::kGdmaClkRstBit);
    MmioWrite(Esp32S3I2sConfig::kGpioFuncOutSelBase + (m_config.rxMclkGpio * 4U),
              Esp32S3I2sConfig::kSigI2s1MclkOut);
    MmioWrite(Esp32S3I2sConfig::kGpioFuncOutSelBase + (m_config.rxSckGpio * 4U),
              Esp32S3I2sConfig::kSigI2s1BckOut);
    MmioWrite(Esp32S3I2sConfig::kGpioFuncOutSelBase + (m_config.rxWsGpio * 4U),
              Esp32S3I2sConfig::kSigI2s1WsOut);
    MmioWrite(Esp32S3I2sConfig::kGpioFuncInSelBase + (Esp32S3I2sConfig::kSigI2s1SdIn * 4U),
              (1U << 6U) | m_config.rxDinGpio);
    MmioWrite(Esp32S3I2sConfig::kI2s1Base + kI2sRxClkmConfOffset, (1U << 29U) | (2U << 27U) | 10U);
    MmioWrite(Esp32S3I2sConfig::kI2s1Base + kI2sRxClkmDivOffset, 0U);
    MmioWrite(Esp32S3I2sConfig::kI2s1Base + kI2sRxConf1Offset, (15U << 13U) | (7U << 6U));
    MmioWrite(Esp32S3I2sConfig::kI2s1Base + kI2sRxConfOffset, (1U << 27U) | (1U << 11U));

    const std::uint32_t chBase =
        Esp32S3I2sConfig::kGdmaBase +
        (static_cast<std::uint32_t>(m_config.rxGdmaChannel) * kGdmaChStride);
    MmioWrite(chBase + kGdmaInConf0Offset, 0x01U);
    MmioWrite(chBase + kGdmaInConf0Offset, 0x00U);
    MmioWrite(chBase + kGdmaInPeriSelOffset, Esp32S3I2sConfig::kGdmaPeriI2s1);
    const auto descAddr =
        static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&m_rxDesc[0]));
    MmioWrite(chBase + kGdmaInLinkOffset, (descAddr & 0x000FFFFFU) | (1U << 22U));
#endif
}

foundation::Status Esp32S3I2sAudioInput::initialize() noexcept
{
    if (!m_config.ArePinsValid() || m_rxArena.size() < Esp32S3I2sConfig::kTotalDmaArenaBytes)
    {
        return foundation::StatusCode::InvalidState;
    }
    BuildRxDescriptorRing();
    ConfigureI2s1Hardware();
    m_powerState = abstract::HardwarePowerState::Active;
    m_initialized = true;
    return foundation::Status::ok();
}

foundation::Status Esp32S3I2sAudioInput::Shutdown() noexcept
{
    m_initialized = false;
    m_powerState = abstract::HardwarePowerState::PoweredOff;
    return foundation::Status::ok();
}

foundation::Status
Esp32S3I2sAudioInput::set_power_state(abstract::HardwarePowerState targetState) noexcept
{
    if (!m_initialized && targetState == abstract::HardwarePowerState::Active)
    {
        return foundation::StatusCode::InvalidState;
    }
    m_powerState = targetState;
    return foundation::Status::ok();
}

abstract::HardwarePowerState Esp32S3I2sAudioInput::power_state() const noexcept
{
    return m_powerState;
}

abstract::HardwareHealthReport Esp32S3I2sAudioInput::health_report() const noexcept
{
    abstract::HardwareHealthReport rep{};
    rep.operational = m_initialized && VerifyRxDescriptorRing();
    return rep;
}

foundation::Status
Esp32S3I2sAudioInput::configure_stream(const abstract::PcmStreamFormat& format) noexcept
{
    if (format.sample_rate_hz < 8000U || format.sample_rate_hz > 96000U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_format = format;
    if (m_initialized)
    {
        ConfigureI2s1Hardware();
    }
    return foundation::Status::ok();
}

foundation::Status Esp32S3I2sAudioInput::set_microphone_gain_db(std::int8_t gainDb) noexcept
{
    if (gainDb < -12 || gainDb > 36)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_gainDb = gainDb;
    return foundation::Status::ok();
}

foundation::Status
Esp32S3I2sAudioInput::configure_alc(const abstract::MicrophoneAlcConfiguration& alcConfig) noexcept
{
    m_alc = alcConfig;
    return foundation::Status::ok();
}

foundation::Status
Esp32S3I2sAudioInput::PushRxDmaSamples(std::span<const std::int16_t> samples) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    const std::size_t cap = m_rxArena.size();
    std::uint16_t peak = m_stats.peak_amplitude_permille;
    for (const std::int16_t raw : samples)
    {
        if (m_rxRingCount + 2U > cap)
        {
            m_stats.dma_overrun_count += 1U;
            return foundation::StatusCode::BufferTooSmall;
        }
        const auto u = static_cast<std::uint16_t>(raw);
        m_rxArena[m_rxRingHead] = static_cast<std::uint8_t>(u & 0xFFU);
        m_rxRingHead = (m_rxRingHead + 1U) % cap;
        m_rxArena[m_rxRingHead] = static_cast<std::uint8_t>((u >> 8U) & 0xFFU);
        m_rxRingHead = (m_rxRingHead + 1U) % cap;
        m_rxRingCount += 2U;
        const auto p = static_cast<std::uint16_t>(
            (static_cast<std::uint32_t>(SampleAbs(raw)) * 1000U) / 32768U);
        if (p > peak)
        {
            peak = p;
        }
    }
    m_stats.peak_amplitude_permille = peak;
    m_stats.frames_captured += samples.size();
    return foundation::Status::ok();
}

foundation::Expected<std::size_t>
Esp32S3I2sAudioInput::read_samples(std::span<std::int16_t> outSamples) noexcept
{
    if (!m_initialized)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    std::size_t readCount = 0U;
    const std::size_t cap = m_rxArena.size();
    while (readCount < outSamples.size() && m_rxRingCount >= 2U)
    {
        const std::uint16_t lo = m_rxArena[m_rxRingTail];
        m_rxRingTail = (m_rxRingTail + 1U) % cap;
        const std::uint16_t hi = m_rxArena[m_rxRingTail];
        m_rxRingTail = (m_rxRingTail + 1U) % cap;
        m_rxRingCount -= 2U;
        outSamples[readCount++] = static_cast<std::int16_t>(lo | (hi << 8U));
    }
    return readCount;
}

abstract::AudioInputStatistics Esp32S3I2sAudioInput::input_statistics() const noexcept
{
    return m_stats;
}

bool Esp32S3I2sAudioInput::VerifyRxDescriptorRing() const noexcept
{
    if (m_rxArena.size() < Esp32S3I2sConfig::kTotalDmaArenaBytes)
    {
        return false;
    }
    const auto d0 = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&m_rxDesc[0]));
    const auto d1 = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&m_rxDesc[1]));
    const auto b0 = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(m_rxArena.data()));
    const auto b1 = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(
        m_rxArena.data() + Esp32S3I2sConfig::kPingPongBufferBytes));
    return m_rxDesc[0].bufferAddr == b0 && m_rxDesc[1].bufferAddr == b1 &&
           m_rxDesc[0].nextAddr == d1 && m_rxDesc[1].nextAddr == d0 &&
           m_rxDesc[0].SizeBytes() == Esp32S3I2sConfig::kPingPongBufferBytes &&
           m_rxDesc[1].SizeBytes() == Esp32S3I2sConfig::kPingPongBufferBytes;
}

} // namespace gbx::hardware::realizations
