/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3I2sAudioDriver.hpp
 *
 * Bare-metal ESP32-S3 I2S0 (MAX98357A speaker TX) and I2S1 (ES7210 mic RX) driver
 * using 2 x 2 KiB internal GDMA ping-pong descriptor rings and deterministic PCM
 * volume/pop-suppression envelopes.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero FreeRTOS, zero heap.
 *   - Pins strictly validated outside GPIO 26..37 (reserved for Octal Flash/PSRAM).
 *   - DMA ping-pong buffers are supplied by the caller (internal DRAM, 16-byte aligned)
 *     to keep static `.bss` near zero.
 *   - Zero OS or application domain concepts inside Layer 1 Hardware.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/AudioInputDevice.hpp"
#include "gbx/Hardware/Abstract/AudioOutputDevice.hpp"

namespace gbx::hardware::realizations
{

/// @brief Verified ESP32-S3 TRM I2S0, I2S1, and GDMA register addresses and pin defaults.
struct Esp32S3I2sConfig
{
    static constexpr std::uint32_t kSystemPeripClkEn0Reg = 0x600C0018U;
    static constexpr std::uint32_t kSystemPeripClkEn1Reg = 0x600C001CU;
    static constexpr std::uint32_t kSystemPeripRstEn0Reg = 0x600C0020U;
    static constexpr std::uint32_t kSystemPeripRstEn1Reg = 0x600C0024U;
    static constexpr std::uint32_t kI2s0ClkRstBit = 1U << 4U;
    static constexpr std::uint32_t kI2s1ClkRstBit = 1U << 21U;
    static constexpr std::uint32_t kGdmaClkRstBit = 1U << 6U;

    static constexpr std::uint32_t kI2s0Base = 0x6000F000U;
    static constexpr std::uint32_t kI2s1Base = 0x6002D000U;
    static constexpr std::uint32_t kGdmaBase = 0x6003F000U;
    static constexpr std::uint32_t kGpioFuncOutSelBase = 0x60004554U;
    static constexpr std::uint32_t kGpioFuncInSelBase = 0x60004154U;

    static constexpr std::uint32_t kGdmaPeriI2s0 = 3U;
    static constexpr std::uint32_t kGdmaPeriI2s1 = 4U;

    static constexpr std::uint32_t kSigI2s0MclkOut = 23U;
    static constexpr std::uint32_t kSigI2s0BckOut = 22U;
    static constexpr std::uint32_t kSigI2s0WsOut = 24U;
    static constexpr std::uint32_t kSigI2s0SdOut = 25U;
    static constexpr std::uint32_t kSigI2s1MclkOut = 21U;
    static constexpr std::uint32_t kSigI2s1BckOut = 31U;
    static constexpr std::uint32_t kSigI2s1WsOut = 32U;
    static constexpr std::uint32_t kSigI2s1SdIn = 30U;

    static constexpr std::size_t kPingPongCount = 2U;
    static constexpr std::size_t kPingPongBufferBytes = 2048U;
    static constexpr std::size_t kTotalDmaArenaBytes = kPingPongCount * kPingPongBufferBytes;

    std::uint8_t txBclkGpio{7U};    ///< MAX98357A bit clock (GPIO 7).
    std::uint8_t txWsGpio{5U};      ///< MAX98357A word select / LRCLK (GPIO 5).
    std::uint8_t txDoutGpio{6U};    ///< MAX98357A serial data out (GPIO 6).
    std::uint8_t rxMclkGpio{48U};   ///< ES7210 master clock (GPIO 48).
    std::uint8_t rxSckGpio{47U};    ///< ES7210 bit clock (GPIO 47).
    std::uint8_t rxWsGpio{21U};     ///< ES7210 word select / LRCLK (GPIO 21).
    std::uint8_t rxDinGpio{14U};    ///< ES7210 serial data in (GPIO 14).
    std::uint8_t txGdmaChannel{1U}; ///< Dedicated GDMA channel for I2S0 TX.
    std::uint8_t rxGdmaChannel{2U}; ///< Dedicated GDMA channel for I2S1 RX.

    /// @brief Returns true if `gpio` is safe to drive (outside Octal Flash/PSRAM `26..37`).
    [[nodiscard]] static constexpr bool IsSafeAudioGpio(std::uint8_t gpio) noexcept
    {
        return gpio <= 48U && (gpio < 26U || gpio > 37U);
    }

    [[nodiscard]] static bool DmaAccessible(const void* base, std::size_t bytes) noexcept
    {
#if defined(GEARBOX_TARGET_ESP32S3)
        const auto addr = reinterpret_cast<std::uintptr_t>(base);
        return addr >= 0x3FC88000U && addr <= 0x3FD00000U - bytes;
#else
        (void)base;
        (void)bytes;
        return true;
#endif
    }

    /// @brief Validates that every configured TX/RX pin is outside reserved GPIO `26..37`.
    [[nodiscard]] constexpr bool ArePinsValid() const noexcept
    {
        return IsSafeAudioGpio(txBclkGpio) && IsSafeAudioGpio(txWsGpio) &&
               IsSafeAudioGpio(txDoutGpio) && IsSafeAudioGpio(rxMclkGpio) &&
               IsSafeAudioGpio(rxSckGpio) && IsSafeAudioGpio(rxWsGpio) &&
               IsSafeAudioGpio(rxDinGpio) && txGdmaChannel < 5U && rxGdmaChannel < 5U;
    }
};

/// @brief Hardware-exact 12-byte ESP32-S3 GDMA linked-list descriptor (`lldesc_t`).
struct alignas(4) I2sDmaDescriptor
{
    std::uint32_t control{0U}; ///< [11:0]=size, [23:12]=length, [28]=eof, [30]=sub_eof, [31]=owner.
    std::uint32_t bufferAddr{0U}; ///< 32-bit internal DRAM buffer pointer.
    std::uint32_t nextAddr{0U};   ///< Next descriptor pointer (forms 2-node ping-pong ring).

    static constexpr std::uint32_t kSizeMask = 0x00000FFFU;
    static constexpr std::uint32_t kLengthShift = 12U;
    static constexpr std::uint32_t kLengthMask = 0x00FFF000U;
    static constexpr std::uint32_t kSucEofBit = 1U << 30U;
    static constexpr std::uint32_t kOwnerDmaBit = 1U << 31U;

    constexpr void ConfigureTransfer(std::uint16_t sizeBytes, std::uint16_t lenBytes, bool eof,
                                     bool dmaOwns) noexcept
    {
        control = (static_cast<std::uint32_t>(sizeBytes) & kSizeMask) |
                  ((static_cast<std::uint32_t>(lenBytes) << kLengthShift) & kLengthMask) |
                  (eof ? kSucEofBit : 0U) | (dmaOwns ? kOwnerDmaBit : 0U);
    }

    [[nodiscard]] constexpr std::uint16_t SizeBytes() const noexcept
    {
        return static_cast<std::uint16_t>(control & kSizeMask);
    }

    [[nodiscard]] constexpr std::uint16_t LengthBytes() const noexcept
    {
        return static_cast<std::uint16_t>((control & kLengthMask) >> kLengthShift);
    }

    [[nodiscard]] constexpr bool IsDmaOwned() const noexcept
    {
        return (control & kOwnerDmaBit) != 0U;
    }

    [[nodiscard]] constexpr bool IsEof() const noexcept { return (control & kSucEofBit) != 0U; }
};

static_assert(sizeof(I2sDmaDescriptor) == 12U, "ESP32-S3 GDMA descriptor must be 12 bytes");

/// @brief Compact I2S0 GDMA TX + I2S1 GDMA RX audio realization with caller-supplied DMA arenas.
class Esp32S3I2sAudioOutput final : public abstract::IAudioOutputDevice
{
public:
    Esp32S3I2sAudioOutput() noexcept = default;

    /// @brief Binds the caller-allocated 2 x 2 KiB internal DRAM ping-pong TX DMA buffer.
    [[nodiscard]] foundation::Status BindTxDmaArena(std::span<std::uint8_t> dmaArenaBytes,
                                                    const Esp32S3I2sConfig& config = {}) noexcept;

    [[nodiscard]] std::string_view component_name() const noexcept override
    {
        return "esp32s3.i2s0.tx";
    }
    [[nodiscard]] foundation::Status initialize() noexcept override;
    [[nodiscard]] foundation::Status Shutdown() noexcept;
    [[nodiscard]] foundation::Status
    set_power_state(abstract::HardwarePowerState targetState) noexcept override;
    [[nodiscard]] abstract::HardwarePowerState power_state() const noexcept override;
    [[nodiscard]] abstract::HardwareHealthReport health_report() const noexcept override;

    [[nodiscard]] foundation::Status
    configure_stream(const abstract::PcmStreamFormat& format) noexcept override;
    [[nodiscard]] foundation::Status set_volume_permille(std::uint16_t permille) noexcept override;
    [[nodiscard]] std::uint16_t volume_permille() const noexcept override
    {
        return m_volumePermille;
    }

    [[nodiscard]] foundation::Status
    set_amplifier_muted(bool muted, bool rampForPopSuppression = true) noexcept override;
    [[nodiscard]] bool is_amplifier_muted() const noexcept override { return m_muted; }

    [[nodiscard]] foundation::Expected<std::size_t>
    write_samples(std::span<const std::int16_t> samples) noexcept override;
    [[nodiscard]] foundation::Status drain_playback(foundation::Duration timeout) noexcept override;

    [[nodiscard]] abstract::AudioOutputStatistics output_statistics() const noexcept override;
    void reset_underrun_counter() noexcept override;

    /// @brief Advances one ping-pong DMA TX descriptor transfer (invoked by GDMA EOF ISR or tests).
    /// @return Number of bytes transferred into the active hardware slot (silence-padded if empty).
    [[nodiscard]] std::size_t ServiceTxDmaSlot(bool intentionalSilence = false) noexcept;

    /// @brief Read-only view of the 2-node GDMA TX ping-pong descriptor ring.
    [[nodiscard]] std::span<const I2sDmaDescriptor, Esp32S3I2sConfig::kPingPongCount>
    TxDescriptors() const noexcept
    {
        return m_txDesc;
    }

    /// @brief Returns the configured hardware pinout and GDMA channel assignment.
    [[nodiscard]] const Esp32S3I2sConfig& Config() const noexcept { return m_config; }

    /// @brief Returns true if both TX descriptors form a valid circular 2 x 2 KiB ring.
    [[nodiscard]] bool VerifyTxDescriptorRing() const noexcept;

    /// @brief Returns current TX ring occupancy in bytes pending DMA transmission.
    [[nodiscard]] std::size_t PendingTxBytes() const noexcept { return m_txRingCount; }

    /// @brief Returns current ramp envelope scale (`0..1000`) used for pop suppression.
    [[nodiscard]] std::uint16_t RampEnvelopePermille() const noexcept { return m_rampPermille; }

#if !defined(__XTENSA__)
    using HostAudioTxSinkFn = void (*)(void* ctx, std::span<const std::int16_t> samples,
                                       std::uint32_t sampleRateHz, std::uint8_t channels) noexcept;
    /// @brief Registers an optional host PCM output sink (zero cost on ESP32-S3).
    void AttachHostTxSink(HostAudioTxSinkFn fn, void* ctx) noexcept
    {
        m_hostTxSink = fn;
        m_hostTxSinkCtx = ctx;
    }
#endif

private:
    void BuildTxDescriptorRing() noexcept;
    [[nodiscard]] bool ConfigureI2s0Hardware() noexcept;
    [[nodiscard]] bool StopTx() noexcept;
    void RestartTxIfStalled() noexcept;
    [[nodiscard]] bool WaitForDrain(foundation::Duration timeout) const noexcept;
    [[nodiscard]] std::int16_t ApplyOutputGain(std::int16_t sample, std::size_t channel) noexcept;

    Esp32S3I2sConfig m_config{};
    abstract::PcmStreamFormat m_format{};
    abstract::HardwarePowerState m_powerState{abstract::HardwarePowerState::PoweredOff};
    std::array<I2sDmaDescriptor, Esp32S3I2sConfig::kPingPongCount> m_txDesc{};
    std::span<std::uint8_t> m_txArena{};
    std::array<std::int16_t, 2> m_lastFrame{};
    std::uint16_t m_txRingCount{0U};
    std::uint8_t m_activeDescIndex{0U};
    std::uint16_t m_volumePermille{800U};
    std::uint16_t m_rampPermille{0U};
    bool m_muted{true};
    bool m_initialized{false};
    abstract::AudioOutputStatistics m_stats{};
#if !defined(__XTENSA__)
    HostAudioTxSinkFn m_hostTxSink{nullptr};
    void* m_hostTxSinkCtx{nullptr};
#endif
};

/// @brief Compact I2S1/ES7210 GDMA RX microphone capture driver with caller-supplied DMA arena.
class Esp32S3I2sAudioInput final : public abstract::IAudioInputDevice
{
public:
    Esp32S3I2sAudioInput() noexcept = default;

    /// @brief Binds the caller-allocated 2 x 2 KiB internal DRAM ping-pong RX DMA buffer.
    [[nodiscard]] foundation::Status BindRxDmaArena(std::span<std::uint8_t> dmaArenaBytes,
                                                    const Esp32S3I2sConfig& config = {}) noexcept;

    [[nodiscard]] std::string_view component_name() const noexcept override
    {
        return "esp32s3.i2s1.rx";
    }
    [[nodiscard]] foundation::Status initialize() noexcept override;
    [[nodiscard]] foundation::Status Shutdown() noexcept;
    [[nodiscard]] foundation::Status
    set_power_state(abstract::HardwarePowerState targetState) noexcept override;
    [[nodiscard]] abstract::HardwarePowerState power_state() const noexcept override;
    [[nodiscard]] abstract::HardwareHealthReport health_report() const noexcept override;

    [[nodiscard]] foundation::Status
    configure_stream(const abstract::PcmStreamFormat& format) noexcept override;
    [[nodiscard]] foundation::Status set_microphone_gain_db(std::int8_t gainDb) noexcept override;
    [[nodiscard]] std::int8_t microphone_gain_db() const noexcept override { return m_gainDb; }
    [[nodiscard]] foundation::Status
    configure_alc(const abstract::MicrophoneAlcConfiguration& alcConfig) noexcept override;

    [[nodiscard]] foundation::Expected<std::size_t>
    read_samples(std::span<std::int16_t> outSamples) noexcept override;
    [[nodiscard]] abstract::AudioInputStatistics input_statistics() const noexcept override;

    /// @brief Feeds one captured PCM DMA block from GDMA RX EOF ISR or host test harness.
    [[nodiscard]] foundation::Status
    PushRxDmaSamples(std::span<const std::int16_t> samples) noexcept;

    /// @brief Read-only view of the 2-node GDMA RX ping-pong descriptor ring.
    [[nodiscard]] std::span<const I2sDmaDescriptor, Esp32S3I2sConfig::kPingPongCount>
    RxDescriptors() const noexcept
    {
        return m_rxDesc;
    }

    /// @brief Returns true if both RX descriptors form a valid circular 2 x 2 KiB ring.
    [[nodiscard]] bool VerifyRxDescriptorRing() const noexcept;

private:
    void BuildRxDescriptorRing() noexcept;
    [[nodiscard]] bool ConfigureI2s1Hardware() noexcept;
    [[nodiscard]] bool StopRx() noexcept;
    void ReleaseSlot(std::size_t slot) noexcept;
    void RestartRxIfStalled() noexcept;
    [[nodiscard]] foundation::Expected<std::size_t>
    ReadCompletedSlot(std::span<std::int16_t> out) noexcept;

    Esp32S3I2sConfig m_config{};
    abstract::PcmStreamFormat m_format{};
    abstract::MicrophoneAlcConfiguration m_alc{};
    abstract::HardwarePowerState m_powerState{abstract::HardwarePowerState::PoweredOff};
    std::array<I2sDmaDescriptor, Esp32S3I2sConfig::kPingPongCount> m_rxDesc{};
    std::span<std::uint8_t> m_rxArena{};
    std::uint16_t m_rxRingHead{0U};
    std::uint16_t m_rxRingTail{0U};
    std::uint16_t m_rxRingCount{0U};
    std::int8_t m_gainDb{12};
    bool m_initialized{false};
    abstract::AudioInputStatistics m_stats{};
};

static_assert(Esp32S3I2sConfig{}.ArePinsValid(), "Default T-Deck Plus I2S pins must be safe");

} // namespace gbx::hardware::realizations
