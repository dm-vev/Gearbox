/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckRadioAudioPump.cpp
 *
 * Bare-metal SX1262 LoRa RF transceiver pump over `Esp32S3Spi2BusArbiter`
 * and Core 1 background tick coordination. Audio codec streaming lives in
 * `TDeckAudioCodecPump.cpp`.
 */

#include "TDeckRadioAudioPump.hpp"
#include "TDeckRadioProfile.hpp"

#include <array>
#if defined(__XTENSA__)
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#endif

namespace gbx::system_image
{
namespace
{

namespace fnd = gbx::foundation;
namespace hw = gbx::hardware::realizations;
namespace audio_svc = gbx::environment::audio_mixer_service;
namespace mesh_svc = gbx::environment::mesh_radio_service;

#if defined(__XTENSA__)
constexpr std::uint32_t kGpioBase = 0x60004000U;
constexpr std::uint32_t kGpioOutW1tsReg = kGpioBase + 0x0008U;
constexpr std::uint32_t kGpioOutW1tcReg = kGpioBase + 0x000CU;
constexpr std::uint32_t kGpioEnableW1tsReg = kGpioBase + 0x0024U;
constexpr std::uint32_t kGpioInReg = kGpioBase + 0x003CU;
constexpr std::uint32_t kGpioIn1Reg = kGpioBase + 0x0040U;
constexpr std::uint32_t kGpioFuncOutSelBase = kGpioBase + 0x0554U;
constexpr std::uint32_t kIoMuxBase = 0x60009000U;
constexpr std::uint32_t kIoMuxFunIe = 1U << 9U;
constexpr std::uint32_t kIoMuxFuncGpio = 1U << 12U;
constexpr std::uint32_t kGpioOutSelSimple = 256U;

[[nodiscard]] constexpr std::uint32_t IoMuxRegForGpio(std::uint8_t gpio) noexcept
{
    return kIoMuxBase + 0x04U + (static_cast<std::uint32_t>(gpio) * 4U);
}

[[nodiscard]] bool ReadGpioLevel(std::uint8_t gpio) noexcept
{
    const std::uint32_t reg = (gpio < 32U) ? kGpioInReg : kGpioIn1Reg;
    const std::uint32_t bit = 1U << static_cast<std::uint32_t>(gpio & 31U);
    return (*reinterpret_cast<volatile std::uint32_t*>(reg) & bit) != 0U;
}

void DriveGpioOutput(std::uint8_t gpio, bool high) noexcept
{
    const std::uint32_t bit = 1U << static_cast<std::uint32_t>(gpio & 31U);
    *reinterpret_cast<volatile std::uint32_t*>(kGpioEnableW1tsReg) = bit;
    *reinterpret_cast<volatile std::uint32_t*>(high ? kGpioOutW1tsReg : kGpioOutW1tcReg) = bit;
}
#endif

} // namespace

TDeckSx1262Spi2Bus::TDeckSx1262Spi2Bus(hw::Esp32S3Spi2BusArbiter& arbiter,
                                       std::uint8_t radioSlot) noexcept
    : m_arbiter(arbiter)
    , m_radioSlot(radioSlot)
{
}

void TDeckSx1262Spi2Bus::ConfigurePins() noexcept
{
#if defined(__XTENSA__)
    // Route BUSY (GPIO 13) and DIO1 (GPIO 45, strapping pin) as IO_MUX GPIO inputs.
    *reinterpret_cast<volatile std::uint32_t*>(IoMuxRegForGpio(TDeckLoraPins::kBusyGpio)) =
        kIoMuxFunIe | kIoMuxFuncGpio;
    *reinterpret_cast<volatile std::uint32_t*>(IoMuxRegForGpio(TDeckLoraPins::kDio1Gpio)) =
        kIoMuxFunIe | kIoMuxFuncGpio;
    // Route RST (GPIO 17) as simple GPIO output, default deasserted (HIGH).
    *reinterpret_cast<volatile std::uint32_t*>(IoMuxRegForGpio(TDeckLoraPins::kResetGpio)) =
        kIoMuxFuncGpio;
    *reinterpret_cast<volatile std::uint32_t*>(
        kGpioFuncOutSelBase + (TDeckLoraPins::kResetGpio * 4U)) = kGpioOutSelSimple;
    DriveGpioOutput(TDeckLoraPins::kResetGpio, true);
#endif
}

fnd::Status TDeckSx1262Spi2Bus::Transfer(std::span<const std::uint8_t> txData,
                                         std::span<std::uint8_t> rxData) noexcept
{
    if (m_radioSlot == controllers_invalid_slot)
    {
        return fnd::StatusCode::DeviceOffline;
    }
    const auto lease = m_arbiter.AcquireBus(m_radioSlot, 2000U);
    if (!lease.has_value())
    {
        ++m_arbiterErrors;
        return lease.error();
    }
    const auto st = m_arbiter.Transfer(lease->ticketId, txData, rxData, 0, 2000U);
    const auto release = m_arbiter.ReleaseBus(lease->ticketId);
    if (st.is_ok() && release.is_ok())
    {
        ++m_transfers;
    }
    else
    {
        ++m_arbiterErrors;
    }
    return st.is_ok() ? release : st;
}

bool TDeckSx1262Spi2Bus::ReadBusy() const noexcept
{
    if (m_gpioHooks.readBusy != nullptr)
    {
        return m_gpioHooks.readBusy(m_gpioHooks.context);
    }
#if defined(__XTENSA__)
    return ReadGpioLevel(TDeckLoraPins::kBusyGpio);
#else
    return false;
#endif
}

bool TDeckSx1262Spi2Bus::ReadDio1() const noexcept
{
    if (m_gpioHooks.readDio1 != nullptr)
    {
        return m_gpioHooks.readDio1(m_gpioHooks.context);
    }
#if defined(__XTENSA__)
    return ReadGpioLevel(TDeckLoraPins::kDio1Gpio);
#else
    return false;
#endif
}

void TDeckSx1262Spi2Bus::SetReset(bool asserted) noexcept
{
    if (m_gpioHooks.setReset != nullptr)
    {
        m_gpioHooks.setReset(m_gpioHooks.context, asserted);
        return;
    }
#if defined(__XTENSA__)
    DriveGpioOutput(TDeckLoraPins::kResetGpio, !asserted);
#else
    (void)asserted;
#endif
}

void TDeckSx1262Spi2Bus::DelayUs(std::uint32_t microseconds) noexcept
{
    if (m_gpioHooks.delayUs != nullptr)
    {
        m_gpioHooks.delayUs(m_gpioHooks.context, microseconds);
        return;
    }
#if defined(__XTENSA__)
    bootloader::esp32s3::HardwareBringup::Instance().DelayUs(microseconds);
#else
    (void)microseconds;
#endif
}

TDeckRadioAudioPump::TDeckRadioAudioPump(TDeckStorageClock& storageClock,
                                         TDeckLiveServices& services,
                                         SystemPsramWorkspace& psramWorkspace,
                                         hw::Esp32S3I2sAudioInput& audioIn,
                                         std::span<std::uint8_t> rxDmaArena) noexcept
    : m_storageClock(storageClock)
    , m_services(services)
    , m_psramWorkspace(psramWorkspace)
    , m_audioIn(audioIn)
    , m_rxDmaArena(rxDmaArena)
    , m_sx1262Bus(storageClock.Arbiter(), storageClock.Spi2Slots().radioSlot)
    , m_sx1262(m_sx1262Bus)
{
}

fnd::Status TDeckRadioAudioPump::Initialize(const hw::Sx1262RfProfile& profile) noexcept
{
    m_sx1262Bus.SetRadioSlot(m_storageClock.Spi2Slots().radioSlot);
    m_sx1262Bus.ConfigurePins();
    if (m_services.Mesh().AttachPipe(m_loraPipe).is_ok())
    {
        const auto rfEp = m_loraPipe.RegisterEndpoint(m_services.Mesh().CurrentRfParams());
        if (rfEp.has_value())
        {
            m_rfBridgeEndpoint = rfEp.value();
        }
    }
    hw::Sx1262RfProfile initProfile = profile;
    initProfile.useDio3Tcxo = true;
    initProfile.useDio2RfSwitch = true;
    initProfile.useDcDcRegulator = true;
    if (m_rfBridgeEndpoint != 0xFFU && m_sx1262.Initialize(initProfile).is_ok())
    {
        m_radioInitialized = m_sx1262.StartRxContinuous().is_ok();
    }
    bool haveAdc = m_mic.Probe().is_ok();
#if !defined(GEARBOX_TARGET_ESP32S3)
    // Host capture can be fed directly through PushRxDmaSamples.
    haveAdc |= !m_mic.read && !m_mic.write;
#endif
    m_audioRxInitialized = haveAdc && m_audioIn.BindRxDmaArena(m_rxDmaArena).is_ok() &&
                           m_audioIn.configure_stream({kDefaultRecordRateHz, 1, 16}).is_ok();
    const auto codecArena =
        std::span<std::uint8_t>(m_psramWorkspace.audioStreamScratch.data(), kCodecArenaBytes);
    if (const auto st = m_flacDecoder.BindWorkArena(codecArena); !st.is_ok())
        return st;
    if (const auto st = m_mp3Decoder.BindWorkArena(codecArena); !st.is_ok())
        return st;
    auto& mixer = m_services.AudioMixer();
    if (const auto st = mixer.ConfigureStream(0, audio_svc::StreamRole::Media,
                                              audio_svc::AudioMixerEngine::kUnityGainPermille);
        !st.is_ok())
        return st;
    if (const auto st = mixer.SetStreamActive(0, false); !st.is_ok())
        return st;
    return m_radioInitialized && m_audioRxInitialized ? fnd::Status::ok()
                                                      : fnd::StatusCode::DeviceOffline;
}

fnd::Status TDeckRadioAudioPump::ProgramProfile(const hw::Sx1262RfProfile& profile) noexcept
{
    const auto bandwidth = detail::BandwidthHz(profile.bandwidth);
    if (!bandwidth || m_rfBridgeEndpoint == 0xFFU)
    {
        return fnd::StatusCode::InvalidArgument;
    }
    if (auto st = m_sx1262.ApplyRfProfile(profile); !st.is_ok())
    {
        return st;
    }
    if (auto st = m_sx1262.StartRxContinuous(); !st.is_ok())
    {
        return st;
    }
    m_mode = profile.boostedRxGain ? RadioMode::BoostedRx : RadioMode::PowerSaveRx;
    return m_loraPipe.UpdateEndpointRf(
        m_rfBridgeEndpoint,
        {profile.frequencyHz, bandwidth, profile.spreadingFactor, profile.syncWord});
}

fnd::Status TDeckRadioAudioPump::ApplyRfProfile(const hw::Sx1262RfProfile& profile) noexcept
{
    const auto guard = LockRadio();
    if (!m_radioInitialized || m_phase != RadioPhase::Idle)
    {
        return fnd::StatusCode::DeviceBusy;
    }
    const auto previous = m_sx1262.ActiveProfile();
    const auto st = ProgramProfile(profile);
    m_radioInitialized = st.is_ok() || ProgramProfile(previous).is_ok();
    return st;
}

fnd::Status TDeckRadioAudioPump::ConfigureRadio(api::mesh_radio::MeshProtocolKind protocol,
                                                api::mesh_radio::RadioRegionCode region,
                                                api::mesh_radio::ModemPresetKind preset,
                                                std::int8_t powerDbm, std::uint64_t nowMs) noexcept
{
    namespace mr = api::mesh_radio;
    const auto band = mr::regulatory_band_for(region);
    const auto mod = mr::modulation_for_preset(preset);
    const auto hz = mr::default_center_frequency_for_preset(region, preset);
    if (!detail::SupportedPreset(protocol, preset) || !band.is_configured() ||
        !band.permits_channel(hz, mod.bandwidth_hz) || !mod.validate().is_ok())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const auto guard = LockRadio();
    auto& daemon = m_services.Mesh();
    if (!m_radioInitialized || m_phase != RadioPhase::Idle ||
        daemon.Telemetry(nowMs).queuedTxCount != 0U)
    {
        return foundation::StatusCode::DeviceBusy;
    }
    const auto previous = m_sx1262.ActiveProfile();
    const auto profile =
        detail::MakeRfProfile(previous, mod, hz, band.clamp_sx1262_tx_power_dbm(powerDbm));
    auto st = ProgramProfile(profile);
    if (st.is_ok())
    {
        const auto report = daemon.HotSwitch(protocol, region, preset,
                                             foundation::MonotonicTime{nowMs * 1000000ULL});
        if (report.has_value())
        {
            daemon.SetTxPowerDbm(profile.txPowerDbm);
            return foundation::Status::ok();
        }
        st = report.error();
    }
    m_radioInitialized = ProgramProfile(previous).is_ok();
    return st;
}

} // namespace gbx::system_image
