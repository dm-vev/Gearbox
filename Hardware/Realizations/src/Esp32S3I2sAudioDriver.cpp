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

#include <algorithm>
#include <atomic>
#include <cstring>

namespace gbx::hardware::realizations
{
namespace
{

constexpr std::uint16_t kRampStepPermille = 50U;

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
    if (m_initialized)
        return foundation::StatusCode::InvalidState;
    if (!config.DmaAccessible(m_txDesc.data(), sizeof(m_txDesc)) ||
        !config.DmaAccessible(dmaArenaBytes.data(), config.kTotalDmaArenaBytes) ||
        !config.ArePinsValid() || dmaArenaBytes.size() < Esp32S3I2sConfig::kTotalDmaArenaBytes ||
        ((reinterpret_cast<std::uintptr_t>(dmaArenaBytes.data()) & 0x0FU) != 0U))
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_config = config;
    m_txArena = dmaArenaBytes.first(Esp32S3I2sConfig::kTotalDmaArenaBytes);
    std::memset(m_txArena.data(), 0, m_txArena.size());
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

foundation::Status Esp32S3I2sAudioOutput::initialize() noexcept
{
    if (!m_config.ArePinsValid() || m_txArena.size() < Esp32S3I2sConfig::kTotalDmaArenaBytes)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (m_initialized)
        return foundation::Status::ok();
    if (!ConfigureI2s0Hardware())
        return foundation::StatusCode::TimedOut;
    m_powerState = abstract::HardwarePowerState::Active;
    m_initialized = true;
    return foundation::Status::ok();
}

foundation::Status Esp32S3I2sAudioOutput::Shutdown() noexcept
{
    if (m_initialized && !StopTx())
        return foundation::StatusCode::TimedOut;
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
    if (format.bits_per_sample != 16 || format.sample_rate_hz < 8000U ||
        format.sample_rate_hz > 96000U || (format.channels != 1U && format.channels != 2U))
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (m_initialized && !StopTx())
        return foundation::StatusCode::TimedOut;
    m_format = format;
    if (m_initialized)
    {
        if (!ConfigureI2s0Hardware())
        {
            m_initialized = false;
            m_powerState = abstract::HardwarePowerState::PoweredOff;
            return foundation::StatusCode::TimedOut;
        }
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

std::int16_t Esp32S3I2sAudioOutput::ApplyOutputGain(std::int16_t sample,
                                                    std::size_t channel) noexcept
{
    // One envelope step per frame. After pause the mixer no longer supplies samples.
    if (channel == 0)
    {
        if (m_muted)
            m_rampPermille =
                m_rampPermille > kRampStepPermille ? m_rampPermille - kRampStepPermille : 0;
        else
            m_rampPermille = std::min<unsigned>(1000, m_rampPermille + kRampStepPermille);
    }
    if (!m_muted)
        m_lastFrame[channel] = sample;
    return static_cast<std::int16_t>(static_cast<std::int64_t>(m_lastFrame[channel]) *
                                     m_volumePermille * m_rampPermille / 1000000);
}

foundation::Expected<std::size_t>
Esp32S3I2sAudioOutput::write_samples(std::span<const std::int16_t> samples) noexcept
{
    if (!m_initialized)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
#if defined(GEARBOX_TARGET_ESP32S3)
    // Hardware writes ownership back after TX. Never fill the in-flight descriptor.
    const volatile auto& control = m_txDesc[m_activeDescIndex].control;
    if (control & I2sDmaDescriptor::kOwnerDmaBit)
        return std::size_t{0};
    std::atomic_thread_fence(std::memory_order_acquire);
#endif
    constexpr auto slot = Esp32S3I2sConfig::kPingPongBufferBytes;
    const auto space = (slot - m_txRingCount) / 2U;
    const auto written = std::min(samples.size(), space);
    auto offset = slot * m_activeDescIndex + m_txRingCount;
#if !defined(__XTENSA__)
    std::array<std::int16_t, 256U> hostBatch{};
    std::size_t hostBatchLen = 0U;
    const std::uint32_t hostRate =
        (m_format.sample_rate_hz != 0U) ? m_format.sample_rate_hz : 44100U;
    const std::uint8_t hostCh = (m_format.channels != 0U) ? m_format.channels : 1U;
#endif
    for (const auto sample : samples.first(written))
    {
        const auto channel = (m_txRingCount / 2U) % m_format.channels;
        const auto word = static_cast<std::uint16_t>(ApplyOutputGain(sample, channel));
        m_txArena[offset++] = static_cast<std::uint8_t>(word);
        m_txArena[offset++] = static_cast<std::uint8_t>(word >> 8);
        m_txRingCount += 2;
#if !defined(__XTENSA__)
        if (m_hostTxSink != nullptr)
        {
            hostBatch[hostBatchLen++] = static_cast<std::int16_t>(word);
            if (hostBatchLen == hostBatch.size())
            {
                m_hostTxSink(m_hostTxSinkCtx,
                             std::span<const std::int16_t>{hostBatch.data(), hostBatchLen},
                             hostRate, hostCh);
                hostBatchLen = 0U;
            }
        }
#endif
    }
#if !defined(__XTENSA__)
    if (m_hostTxSink != nullptr && hostBatchLen > 0U)
    {
        m_hostTxSink(m_hostTxSinkCtx, std::span<const std::int16_t>{hostBatch.data(), hostBatchLen},
                     hostRate, hostCh);
    }
#endif
    return written;
}

std::size_t Esp32S3I2sAudioOutput::ServiceTxDmaSlot(bool intentionalSilence) noexcept
{
    if (!m_initialized)
    {
        return 0U;
    }
#if defined(GEARBOX_TARGET_ESP32S3)
    const volatile auto& control = m_txDesc[m_activeDescIndex].control;
    if (control & I2sDmaDescriptor::kOwnerDmaBit)
        return 0U;
    std::atomic_thread_fence(std::memory_order_acquire);
#endif
    const std::size_t slotBytes = Esp32S3I2sConfig::kPingPongBufferBytes;
    const std::size_t slotBase = m_activeDescIndex * slotBytes;
    const auto available = m_txRingCount;
    if (m_muted && m_rampPermille && m_txRingCount < slotBytes)
    {
        // At most twenty stereo frames. Carry a partial fade into the following slot.
        constexpr std::array<std::int16_t, 40> silence{};
        if (!write_samples(silence).has_value())
            return 0;
    }
    if (m_txRingCount < slotBytes)
    {
        if (!intentionalSilence && !m_muted)
            ++m_stats.dma_underrun_count;
        std::memset(m_txArena.data() + slotBase + m_txRingCount, 0, slotBytes - m_txRingCount);
    }
    m_stats.frames_rendered += available / (2U * m_format.channels);
    m_txRingCount = 0;
    std::atomic_thread_fence(std::memory_order_release);
    volatile auto& publish = m_txDesc[m_activeDescIndex].control;
    publish = slotBytes | (slotBytes << I2sDmaDescriptor::kLengthShift) |
              I2sDmaDescriptor::kSucEofBit | I2sDmaDescriptor::kOwnerDmaBit;
    m_activeDescIndex ^= 1U;
    RestartTxIfStalled();
    return slotBytes;
}

foundation::Status Esp32S3I2sAudioOutput::drain_playback(foundation::Duration timeout) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (m_txRingCount && !ServiceTxDmaSlot(true))
        return foundation::StatusCode::WouldBlock;
    if (!WaitForDrain(timeout))
        return timeout.microseconds() <= 0 ? foundation::StatusCode::WouldBlock
                                           : foundation::StatusCode::TimedOut;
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
