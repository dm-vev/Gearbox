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
    const auto lease = m_arbiter.AcquireBus(m_radioSlot);
    if (!lease.has_value())
    {
        ++m_arbiterErrors;
        return lease.error();
    }
    const auto st = m_arbiter.Transfer(lease->ticketId, txData, rxData);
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
    constexpr std::uint32_t kItersPerUs = 24U;
    for (std::uint32_t i = 0U; i < microseconds * kItersPerUs; ++i)
    {
        asm volatile("nop");
    }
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
    initProfile.useDio2RfSwitch = true;
    initProfile.useDcDcRegulator = true;
    if (m_sx1262.Initialize(initProfile).is_ok())
    {
        m_radioInitialized = m_sx1262.StartRxContinuous().is_ok();
    }
    bool rxInDram = !m_rxDmaArena.empty();
#if defined(__XTENSA__)
    const auto dA = reinterpret_cast<std::uintptr_t>(&m_audioIn);
    const auto bA = reinterpret_cast<std::uintptr_t>(m_rxDmaArena.data());
    rxInDram = (dA >= 0x3FC88000U && (dA + sizeof(m_audioIn)) <= 0x3FD00000U) &&
               (bA >= 0x3FC88000U && (bA + m_rxDmaArena.size()) <= 0x3FD00000U);
#endif
    if (rxInDram && m_audioIn.BindRxDmaArena(m_rxDmaArena).is_ok())
    {
        m_audioRxInitialized = m_audioIn.initialize().is_ok();
    }
    const auto codecArena =
        std::span<std::uint8_t>(m_psramWorkspace.audioStreamScratch.data(), kCodecArenaBytes);
    (void)m_flacDecoder.BindWorkArena(codecArena);
    (void)m_mp3Decoder.BindWorkArena(codecArena);
    (void)m_services.AudioMixer().ConfigureStream(0U, audio_svc::StreamRole::Media,
                                                  audio_svc::AudioMixerEngine::kUnityGainPermille);
    (void)m_services.AudioMixer().SetStreamActive(0U, false);
    return (m_radioInitialized || m_audioRxInitialized) ? fnd::Status::ok()
                                                        : fnd::StatusCode::DeviceOffline;
}

void TDeckRadioAudioPump::PumpRadio(std::uint64_t nowMs) noexcept
{
    if (!m_radioLock.try_lock())
    {
        return;
    }
    const auto guard = fnd::make_scope_guard([this]() noexcept { m_radioLock.unlock(); });
    if (!m_radioInitialized || m_rfBridgeEndpoint == 0xFFU)
    {
        return;
    }
    std::array<std::uint8_t, mesh_svc::PipeRxFrame::kMaxFrameBytes> rxBuf{};
    const auto irq = m_sx1262.PollDio1Irq(rxBuf, m_radioTxInFlight);
    if (irq.has_value())
    {
        if (irq->txDone || irq->timeout)
        {
            m_radioTxInFlight = false;
            (void)m_sx1262.StartRxContinuous();
        }
        if (irq->crcError || irq->headerError)
        {
            ++m_loraRxErrors;
        }
        else if (irq->rxDone && irq->rxBytes > 0U)
        {
            ++m_loraRxFrames;
            (void)m_loraPipe.Transmit(m_rfBridgeEndpoint, m_services.Mesh().CurrentRfParams(),
                                      std::span<const std::uint8_t>(rxBuf.data(), irq->rxBytes),
                                      irq->packetStatus.rssiPktDbm, irq->packetStatus.snrQuarterDb);
        }
    }
    if (!m_radioTxInFlight)
    {
        (void)m_services.Mesh().Pump(nowMs);
        mesh_svc::PipeRxFrame outFrame{};
        const auto gotTx = m_loraPipe.Receive(m_rfBridgeEndpoint, outFrame);
        if (gotTx.has_value() && gotTx.value() && outFrame.frameLen > 0U &&
            m_sx1262.TransmitFrame(outFrame.DataSpan()).is_ok())
        {
            m_radioTxInFlight = true;
            ++m_loraTxFrames;
        }
    }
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
    return m_loraPipe.UpdateEndpointRf(
        m_rfBridgeEndpoint,
        {profile.frequencyHz, bandwidth, profile.spreadingFactor, profile.syncWord});
}

fnd::Status TDeckRadioAudioPump::ApplyRfProfile(const hw::Sx1262RfProfile& profile) noexcept
{
    const auto guard = LockRadio();
    if (!m_radioInitialized || m_radioTxInFlight)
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
    if (!m_radioInitialized || m_radioTxInFlight || daemon.Telemetry(nowMs).queuedTxCount != 0U)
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
