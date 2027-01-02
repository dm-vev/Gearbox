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

#include <algorithm>
#include <atomic>
#include <cstring>

namespace gbx::hardware::realizations
{
namespace
{

[[nodiscard]] std::uint16_t SampleAbs(std::int16_t sample) noexcept
{
    const std::int32_t v = static_cast<std::int32_t>(sample);
    return static_cast<std::uint16_t>(v < 0 ? -v : v);
}

} // namespace

foundation::Status Esp32S3I2sAudioInput::BindRxDmaArena(std::span<std::uint8_t> dmaArenaBytes,
                                                        const Esp32S3I2sConfig& config) noexcept
{
    if (m_initialized)
        return foundation::StatusCode::InvalidState;
    if (!config.DmaAccessible(m_rxDesc.data(), sizeof(m_rxDesc)) ||
        !config.DmaAccessible(dmaArenaBytes.data(), config.kTotalDmaArenaBytes) ||
        !config.ArePinsValid() || dmaArenaBytes.size() < Esp32S3I2sConfig::kTotalDmaArenaBytes ||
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

foundation::Status Esp32S3I2sAudioInput::initialize() noexcept
{
    if (!m_config.ArePinsValid() || m_rxArena.size() < Esp32S3I2sConfig::kTotalDmaArenaBytes)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (m_initialized)
        return foundation::Status::ok();
    if (!ConfigureI2s1Hardware())
        return foundation::StatusCode::TimedOut;
    m_powerState = abstract::HardwarePowerState::Active;
    m_initialized = true;
    return foundation::Status::ok();
}

foundation::Status Esp32S3I2sAudioInput::Shutdown() noexcept
{
    if (m_initialized && !StopRx())
        return foundation::StatusCode::TimedOut;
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
    if (format.sample_rate_hz < 8000U || format.sample_rate_hz > 96000U || format.channels < 1U ||
        format.channels > 2U || format.bits_per_sample != 16U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (m_initialized && !StopRx())
        return foundation::StatusCode::TimedOut;
    m_format = format;
    if (m_initialized)
    {
        m_rxRingHead = m_rxRingTail = m_rxRingCount = 0U;
        if (!ConfigureI2s1Hardware())
        {
            m_initialized = false;
            m_powerState = abstract::HardwarePowerState::PoweredOff;
            return foundation::StatusCode::TimedOut;
        }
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
    if (samples.size() > (cap - m_rxRingCount) / 2)
    {
        ++m_stats.dma_overrun_count;
        return foundation::StatusCode::BufferTooSmall;
    }
    std::uint16_t peak = m_stats.peak_amplitude_permille;
    for (const std::int16_t raw : samples)
    {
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
    m_stats.frames_captured += samples.size() / m_format.channels;
    return foundation::Status::ok();
}

foundation::Expected<std::size_t>
Esp32S3I2sAudioInput::read_samples(std::span<std::int16_t> outSamples) noexcept
{
    if (!m_initialized)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    // Injected PCM uses the software ring. Silicon writes the descriptors directly.
    if (!m_rxRingCount)
        return ReadCompletedSlot(outSamples);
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

foundation::Expected<std::size_t>
Esp32S3I2sAudioInput::ReadCompletedSlot(std::span<std::int16_t> out) noexcept
{
    using D = I2sDmaDescriptor;
    constexpr auto bytes = Esp32S3I2sConfig::kPingPongBufferBytes;
    const auto slot = m_rxRingTail / bytes;
    const auto offset = m_rxRingTail % bytes;
    volatile auto& control = m_rxDesc[slot].control;
    const auto word = control;
    if (word & D::kOwnerDmaBit)
        return std::size_t{0};
    std::atomic_thread_fence(std::memory_order_acquire);
    const auto length = (word & D::kLengthMask) >> D::kLengthShift;
    if (length > bytes || length <= offset || length % (2U * m_format.channels))
    {
        ++m_stats.dma_overrun_count;
        ReleaseSlot(slot);
        return foundation::unexpected(foundation::Status{foundation::StatusCode::HardwareFault});
    }
    const auto count = std::min<std::size_t>(out.size(), (length - offset) / 2U);
    if (!count)
        return count;
    std::memcpy(out.data(), m_rxArena.data() + m_rxRingTail, count * 2U);
    for (auto sample : out.first(count))
        m_stats.peak_amplitude_permille =
            std::max(m_stats.peak_amplitude_permille,
                     static_cast<std::uint16_t>(SampleAbs(sample) * 1000U / 32768U));
    m_stats.frames_captured += ((offset / 2) % m_format.channels + count) / m_format.channels;
    m_rxRingTail += count * 2U;
    // DMA must not reuse a partially read slot.
    if (offset + count * 2U == length)
    {
        ReleaseSlot(slot);
    }
    return count;
}

void Esp32S3I2sAudioInput::ReleaseSlot(std::size_t slot) noexcept
{
    constexpr auto bytes = Esp32S3I2sConfig::kPingPongBufferBytes;
    m_rxRingTail = ((slot + 1) * bytes) % m_rxArena.size();
    std::atomic_thread_fence(std::memory_order_release);
    volatile auto& control = m_rxDesc[slot].control;
    control = bytes | I2sDmaDescriptor::kOwnerDmaBit;
    RestartRxIfStalled();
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
