/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3I2sAudioDriver.cpp
 *
 * ESP32-S3 I2S0 GDMA TX (MAX98357A speaker amp) audio driver implementation with
 * 2 x 2 KiB internal DMA ping-pong descriptors, pop-suppression ramp, and silence fill.
 */

#include "gbx/Hardware/Realizations/Esp32S3I2sAudioDriver.hpp"

#include <cstring>

namespace gbx::hardware::realizations
{
namespace
{

constexpr std::uint16_t kRampStepPermille = 50U;
constexpr std::uint32_t kI2sTxConfOffset = 0x24U;
constexpr std::uint32_t kI2sTxConf1Offset = 0x2CU;
constexpr std::uint32_t kI2sTxClkmConfOffset = 0x34U;
constexpr std::uint32_t kI2sTxClkmDivOffset = 0x3CU;
constexpr std::uint32_t kGdmaChStride = 0xC0U;
constexpr std::uint32_t kGdmaOutConf0Offset = 0x60U;
constexpr std::uint32_t kGdmaOutLinkOffset = 0x80U;
constexpr std::uint32_t kGdmaOutPeriSelOffset = 0xB4U;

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

[[nodiscard]] bool
VerifyDescRing(const std::array<I2sDmaDescriptor, Esp32S3I2sConfig::kPingPongCount>& desc,
               std::span<const std::uint8_t> arena) noexcept
{
    if (arena.size() < Esp32S3I2sConfig::kTotalDmaArenaBytes)
    {
        return false;
    }
    const auto d0 = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&desc[0]));
    const auto d1 = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&desc[1]));
    const auto b0 = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(arena.data()));
    const auto b1 = static_cast<std::uint32_t>(
        reinterpret_cast<std::uintptr_t>(arena.data() + Esp32S3I2sConfig::kPingPongBufferBytes));
    return desc[0].bufferAddr == b0 && desc[1].bufferAddr == b1 && desc[0].nextAddr == d1 &&
           desc[1].nextAddr == d0 &&
           desc[0].SizeBytes() == Esp32S3I2sConfig::kPingPongBufferBytes &&
           desc[1].SizeBytes() == Esp32S3I2sConfig::kPingPongBufferBytes;
}

} // namespace

foundation::Status Esp32S3I2sAudioOutput::BindTxDmaArena(std::span<std::uint8_t> dmaArenaBytes,
                                                         const Esp32S3I2sConfig& config) noexcept
{
    if (!config.ArePinsValid() || dmaArenaBytes.size() < Esp32S3I2sConfig::kTotalDmaArenaBytes ||
        ((reinterpret_cast<std::uintptr_t>(dmaArenaBytes.data()) & 0x0FU) != 0U))
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_config = config;
    m_txArena = dmaArenaBytes.first(Esp32S3I2sConfig::kTotalDmaArenaBytes);
    std::memset(m_txArena.data(), 0, m_txArena.size());
    m_txRingHead = 0U;
    m_txRingTail = 0U;
    m_txRingCount = 0U;
    m_activeDescIndex = 0U;
    BuildTxDescriptorRing();
    return foundation::Status::ok();
}

void Esp32S3I2sAudioOutput::BuildTxDescriptorRing() noexcept
{
    const auto d0 = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&m_txDesc[0]));
    const auto d1 = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&m_txDesc[1]));
    const auto b0 = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(m_txArena.data()));
    const auto b1 = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(
        m_txArena.data() + Esp32S3I2sConfig::kPingPongBufferBytes));
    m_txDesc[0].bufferAddr = b0;
    m_txDesc[0].nextAddr = d1;
    m_txDesc[0].ConfigureTransfer(Esp32S3I2sConfig::kPingPongBufferBytes,
                                  Esp32S3I2sConfig::kPingPongBufferBytes, true, true);
    m_txDesc[1].bufferAddr = b1;
    m_txDesc[1].nextAddr = d0;
    m_txDesc[1].ConfigureTransfer(Esp32S3I2sConfig::kPingPongBufferBytes,
                                  Esp32S3I2sConfig::kPingPongBufferBytes, true, true);
}

void Esp32S3I2sAudioOutput::ConfigureI2s0Hardware() noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    MmioWrite(Esp32S3I2sConfig::kSystemPeripClkEn0Reg,
              MmioRead(Esp32S3I2sConfig::kSystemPeripClkEn0Reg) | Esp32S3I2sConfig::kI2s0ClkRstBit);
    MmioWrite(Esp32S3I2sConfig::kSystemPeripClkEn1Reg,
              MmioRead(Esp32S3I2sConfig::kSystemPeripClkEn1Reg) | Esp32S3I2sConfig::kGdmaClkRstBit);
    MmioWrite(Esp32S3I2sConfig::kSystemPeripRstEn0Reg,
              MmioRead(Esp32S3I2sConfig::kSystemPeripRstEn0Reg) &
                  ~Esp32S3I2sConfig::kI2s0ClkRstBit);
    MmioWrite(Esp32S3I2sConfig::kSystemPeripRstEn1Reg,
              MmioRead(Esp32S3I2sConfig::kSystemPeripRstEn1Reg) &
                  ~Esp32S3I2sConfig::kGdmaClkRstBit);

    MmioWrite(Esp32S3I2sConfig::kGpioFuncOutSelBase + (m_config.txBclkGpio * 4U),
              Esp32S3I2sConfig::kSigI2s0BckOut);
    MmioWrite(Esp32S3I2sConfig::kGpioFuncOutSelBase + (m_config.txWsGpio * 4U),
              Esp32S3I2sConfig::kSigI2s0WsOut);
    MmioWrite(Esp32S3I2sConfig::kGpioFuncOutSelBase + (m_config.txDoutGpio * 4U),
              Esp32S3I2sConfig::kSigI2s0SdOut);

    const std::uint32_t rate = m_format.sample_rate_hz == 0U ? 44100U : m_format.sample_rate_hz;
    const std::uint32_t mclkDiv = 160000000U / (rate * 256U);
    MmioWrite(Esp32S3I2sConfig::kI2s0Base + kI2sTxClkmConfOffset,
              (1U << 29U) | (2U << 27U) | ((mclkDiv < 2U ? 2U : mclkDiv) & 0xFFU));
    MmioWrite(Esp32S3I2sConfig::kI2s0Base + kI2sTxClkmDivOffset, 0U);
    MmioWrite(Esp32S3I2sConfig::kI2s0Base + kI2sTxConf1Offset, (15U << 13U) | (7U << 6U));
    MmioWrite(Esp32S3I2sConfig::kI2s0Base + kI2sTxConfOffset, (1U << 27U) | (1U << 11U));

    const std::uint32_t chBase =
        Esp32S3I2sConfig::kGdmaBase +
        (static_cast<std::uint32_t>(m_config.txGdmaChannel) * kGdmaChStride);
    MmioWrite(chBase + kGdmaOutConf0Offset, 0x01U);
    MmioWrite(chBase + kGdmaOutConf0Offset, 0x00U);
    MmioWrite(chBase + kGdmaOutPeriSelOffset, Esp32S3I2sConfig::kGdmaPeriI2s0);
    const auto descAddr =
        static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&m_txDesc[0]));
    MmioWrite(chBase + kGdmaOutLinkOffset, (descAddr & 0x000FFFFFU) | (1U << 22U));
#endif
}

foundation::Status Esp32S3I2sAudioOutput::initialize() noexcept
{
    if (!m_config.ArePinsValid() || m_txArena.size() < Esp32S3I2sConfig::kTotalDmaArenaBytes)
    {
        return foundation::StatusCode::InvalidState;
    }
    BuildTxDescriptorRing();
    ConfigureI2s0Hardware();
    m_powerState = abstract::HardwarePowerState::Active;
    m_initialized = true;
    return foundation::Status::ok();
}

foundation::Status Esp32S3I2sAudioOutput::Shutdown() noexcept
{
    m_muted = true;
    m_rampPermille = 0U;
    m_initialized = false;
    m_powerState = abstract::HardwarePowerState::PoweredOff;
    return foundation::Status::ok();
}

foundation::Status
Esp32S3I2sAudioOutput::set_power_state(abstract::HardwarePowerState targetState) noexcept
{
    if (!m_initialized && targetState == abstract::HardwarePowerState::Active)
    {
        return foundation::StatusCode::InvalidState;
    }
    m_powerState = targetState;
    return foundation::Status::ok();
}

abstract::HardwarePowerState Esp32S3I2sAudioOutput::power_state() const noexcept
{
    return m_powerState;
}

abstract::HardwareHealthReport Esp32S3I2sAudioOutput::health_report() const noexcept
{
    abstract::HardwareHealthReport rep{};
    rep.operational = m_initialized && VerifyTxDescriptorRing();
    return rep;
}

foundation::Status
Esp32S3I2sAudioOutput::configure_stream(const abstract::PcmStreamFormat& format) noexcept
{
    if (format.sample_rate_hz < 8000U || format.sample_rate_hz > 96000U ||
        (format.channels != 1U && format.channels != 2U))
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_format = format;
    if (m_initialized)
    {
        ConfigureI2s0Hardware();
    }
    return foundation::Status::ok();
}

foundation::Status Esp32S3I2sAudioOutput::set_volume_permille(std::uint16_t permille) noexcept
{
    if (permille > 1000U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_volumePermille = permille;
    return foundation::Status::ok();
}

foundation::Status Esp32S3I2sAudioOutput::set_amplifier_muted(bool muted,
                                                              bool rampForPopSuppression) noexcept
{
    m_muted = muted;
    if (!rampForPopSuppression)
    {
        m_rampPermille = muted ? 0U : 1000U;
    }
    return foundation::Status::ok();
}

std::int16_t Esp32S3I2sAudioOutput::ApplyOutputGain(std::int16_t sample) noexcept
{
    if (m_muted && m_rampPermille > 0U)
    {
        m_rampPermille =
            (m_rampPermille > kRampStepPermille) ? (m_rampPermille - kRampStepPermille) : 0U;
    }
    else if (!m_muted && m_rampPermille < 1000U)
    {
        const auto next = static_cast<std::uint16_t>(m_rampPermille + kRampStepPermille);
        m_rampPermille = next > 1000U ? 1000U : next;
    }
    const std::int64_t scaled =
        (static_cast<std::int64_t>(sample) * m_volumePermille * m_rampPermille) / 1000000LL;
    if (scaled > 32767LL)
    {
        m_stats.limiter_clip_events += 1U;
        return 32767;
    }
    if (scaled < -32768LL)
    {
        m_stats.limiter_clip_events += 1U;
        return -32768;
    }
    return static_cast<std::int16_t>(scaled);
}

foundation::Expected<std::size_t>
Esp32S3I2sAudioOutput::write_samples(std::span<const std::int16_t> samples) noexcept
{
    if (!m_initialized)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    std::size_t written = 0U;
    const std::size_t cap = m_txArena.size();
    for (const std::int16_t raw : samples)
    {
        if (m_txRingCount + 2U > cap)
        {
            break;
        }
        const auto u = static_cast<std::uint16_t>(ApplyOutputGain(raw));
        m_txArena[m_txRingHead] = static_cast<std::uint8_t>(u & 0xFFU);
        m_txRingHead = (m_txRingHead + 1U) % cap;
        m_txArena[m_txRingHead] = static_cast<std::uint8_t>((u >> 8U) & 0xFFU);
        m_txRingHead = (m_txRingHead + 1U) % cap;
        m_txRingCount += 2U;
        written += 1U;
    }
    return written;
}

std::size_t Esp32S3I2sAudioOutput::ServiceTxDmaSlot() noexcept
{
    if (!m_initialized)
    {
        return 0U;
    }
    const std::size_t slotBytes = Esp32S3I2sConfig::kPingPongBufferBytes;
    const std::size_t available = m_txRingCount < slotBytes ? m_txRingCount : slotBytes;
    if (available < slotBytes)
    {
        m_stats.dma_underrun_count += 1U;
    }
    m_txRingTail = (m_txRingTail + available) % m_txArena.size();
    m_txRingCount -= available;
    const std::uint32_t frameBytes = m_format.channels == 1U ? 2U : 4U;
    m_stats.frames_rendered += available / frameBytes;
    m_txDesc[m_activeDescIndex].ConfigureTransfer(
        static_cast<std::uint16_t>(slotBytes), static_cast<std::uint16_t>(slotBytes), true, true);
    m_activeDescIndex = (m_activeDescIndex + 1U) % Esp32S3I2sConfig::kPingPongCount;
    return slotBytes;
}

foundation::Status Esp32S3I2sAudioOutput::drain_playback(foundation::Duration) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    while (m_txRingCount > 0U)
    {
        (void)ServiceTxDmaSlot();
    }
    return foundation::Status::ok();
}

abstract::AudioOutputStatistics Esp32S3I2sAudioOutput::output_statistics() const noexcept
{
    return m_stats;
}

void Esp32S3I2sAudioOutput::reset_underrun_counter() noexcept
{
    m_stats.dma_underrun_count = 0U;
}

bool Esp32S3I2sAudioOutput::VerifyTxDescriptorRing() const noexcept
{
    return VerifyDescRing(m_txDesc, m_txArena);
}

} // namespace gbx::hardware::realizations
