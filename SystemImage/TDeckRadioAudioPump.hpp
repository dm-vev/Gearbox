/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckRadioAudioPump.hpp
 *
 * Live SX1262 LoRa transceiver pump (over `Esp32S3Spi2BusArbiter`) and
 * full-duplex I2S audio pump (I2S0 MAX98357A TX playback via `AudioMixerEngine`
 * + `WavReader`/`FlacDecoder`/`Mp3StreamDecoder` and I2S1 ES7210 RX mic recording
 * via `WavStreamWriter`). Exposes `TickCore1Background(nowMs)` for Core 1 scheduling.
 *
 * Invariants:
 *   - Zero dynamic allocation; zero FreeRTOS / exceptions / RTTI.
 *   - I2S RX DMA ping-pong arena lives strictly in internal DRAM (4 KiB).
 *   - Compressed audio read/decode staging lives strictly in PSRAM
 *     `SystemPsramWorkspace::audioStreamScratch`.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "TDeckLiveServices.hpp"
#include "TDeckPsramWorkspace.hpp"
#include "TDeckStorageClock.hpp"
#include "gbx/Environment/AudioMixerService/FlacDecoder.hpp"
#include "gbx/Environment/AudioMixerService/Mp3StreamDecoder.hpp"
#include "gbx/Environment/AudioMixerService/WavCodec.hpp"
#include "gbx/Environment/MeshRadioService/VirtualLoraPipe.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Realizations/Esp32S3I2sAudioDriver.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Sx1262Transceiver.hpp"

namespace gbx::system_image
{

/// @brief LilyGO T-Deck Plus SX1262 GPIO wiring (outside reserved GPIO 26..37).
struct TDeckLoraPins
{
    static constexpr std::uint8_t kCsGpio = 9U;
    static constexpr std::uint8_t kBusyGpio = 13U;
    static constexpr std::uint8_t kResetGpio = 17U;
    static constexpr std::uint8_t kDio1Gpio = 45U;
};

/// @brief Optional host-test GPIO hooks for `TDeckSx1262Spi2Bus`.
struct Sx1262GpioHooks
{
    void* context{nullptr};
    bool (*readBusy)(void* ctx) noexcept {nullptr};
    bool (*readDio1)(void* ctx) noexcept {nullptr};
    void (*setReset)(void* ctx, bool asserted) noexcept {nullptr};
    void (*delayUs)(void* ctx, std::uint32_t us) noexcept {nullptr};
};

/// @brief `ISx1262Bus` realization routing every SPI transfer through `Esp32S3Spi2BusArbiter`.
class TDeckSx1262Spi2Bus final : public hardware::realizations::ISx1262Bus
{
public:
    TDeckSx1262Spi2Bus(hardware::realizations::Esp32S3Spi2BusArbiter& arbiter,
                       std::uint8_t radioSlot) noexcept;

    void AttachGpioHooks(const Sx1262GpioHooks& hooks) noexcept { m_gpioHooks = hooks; }
    void SetRadioSlot(std::uint8_t radioSlot) noexcept { m_radioSlot = radioSlot; }
    /// @brief Configures ESP32-S3 IO_MUX & GPIO Matrix for BUSY=13, RST=17, and DIO1=45.
    void ConfigurePins() noexcept;

    [[nodiscard]] foundation::Status Transfer(std::span<const std::uint8_t> txData,
                                              std::span<std::uint8_t> rxData) noexcept override;
    [[nodiscard]] bool ReadBusy() const noexcept override;
    [[nodiscard]] bool ReadDio1() const noexcept override;
    void SetReset(bool asserted) noexcept override;
    void DelayUs(std::uint32_t microseconds) noexcept override;

    [[nodiscard]] std::uint64_t Transfers() const noexcept { return m_transfers; }
    [[nodiscard]] std::uint32_t ArbiterErrors() const noexcept { return m_arbiterErrors; }

private:
    hardware::realizations::Esp32S3Spi2BusArbiter& m_arbiter;
    std::uint8_t m_radioSlot{controllers_invalid_slot};
    Sx1262GpioHooks m_gpioHooks{};
    std::uint64_t m_transfers{0ULL};
    std::uint32_t m_arbiterErrors{0U};

    static constexpr std::uint8_t controllers_invalid_slot =
        hardware::controllers::SpiArbiterQueue::kInvalidSlot;
};

/// @brief Diagnostic counters exported by `TDeckRadioAudioPump`.
struct RadioAudioPumpStats
{
    bool radioInitialized{false};
    bool audioRxInitialized{false};
    bool audioPlaying{false};
    bool audioRecording{false};
    std::uint64_t loraTxFrames{0ULL};
    std::uint64_t loraRxFrames{0ULL};
    std::uint64_t loraRxErrors{0ULL};
    std::uint64_t audioTxSamples{0ULL};
    std::uint64_t audioRxSamples{0ULL};
    std::uint16_t lastRmsLevel{0U};
};

/// @brief Active file codec selected for `/sd/music/` playback.
enum class ActiveAudioCodec : std::uint8_t
{
    None = 0U,
    Wav = 1U,
    Flac = 2U,
    Mp3 = 3U,
};

/// @brief Live SX1262 LoRa + full-duplex I2S TX/RX pump safe for Core 1 execution.
class TDeckRadioAudioPump
{
public:
    static constexpr std::size_t kPcmChunkSamples = 2304U; // Stereo MP3 max (1152 * 2).
    static constexpr std::size_t kCodecArenaBytes = 16U * 1024U;
    static constexpr std::size_t kRawReadOffset = kCodecArenaBytes;
    static constexpr std::size_t kRawReadBytes = 4U * 1024U;
    static constexpr std::size_t kPcmScratchOffset = kRawReadOffset + kRawReadBytes;
    static constexpr std::size_t kMixedScratchOffset = kPcmScratchOffset + (8U * 1024U);
    static constexpr std::uint32_t kDefaultRecordRateHz = 16000U;
    static_assert(kMixedScratchOffset + (kPcmChunkSamples * sizeof(std::int16_t)) <=
                      SystemPsramWorkspace::kAudioStreamBytes,
                  "Audio codec/PCM/mixed scratch must fit inside audioStreamScratch");

    TDeckRadioAudioPump(TDeckStorageClock& storageClock, TDeckLiveServices& services,
                        SystemPsramWorkspace& psramWorkspace,
                        hardware::realizations::Esp32S3I2sAudioInput& audioIn,
                        std::span<std::uint8_t> rxDmaArena) noexcept;
    ~TDeckRadioAudioPump() noexcept = default;
    TDeckRadioAudioPump(const TDeckRadioAudioPump&) = delete;
    TDeckRadioAudioPump& operator=(const TDeckRadioAudioPump&) = delete;

    /// @brief Attaches optional host-test GPIO hooks prior to `Initialize()`.
    void AttachLoraGpioHooks(const Sx1262GpioHooks& hooks) noexcept;

    /// @brief Initializes & calibrates SX1262, attaches `VirtualLoraPipe`, and binds I2S1 RX DMA.
    [[nodiscard]] foundation::Status
    Initialize(const hardware::realizations::Sx1262RfProfile& profile = {}) noexcept;

    /// @brief Applies a new SX1262 RF profile and updates the attached `VirtualLoraPipe` endpoint.
    [[nodiscard]] foundation::Status
    ApplyRfProfile(const hardware::realizations::Sx1262RfProfile& profile) noexcept;

    /// @brief Switches `MeshDaemon` protocol and updates SX1262 RF tuning atomically.
    [[nodiscard]] foundation::Status SwitchMeshProtocol(api::mesh_radio::MeshProtocolKind protocol,
                                                        std::uint64_t nowMs) noexcept;

    /// @brief Pumps outbound `MeshDaemon` frames to SX1262 TX and SX1262 RX frames to `MeshDaemon`.
    void PumpRadio(std::uint64_t nowMs) noexcept;

    /// @brief Opens and begins streaming playback from `/sd/music/` (WAV, FLAC, or MP3).
    [[nodiscard]] foundation::Status StartPlayback(std::string_view path,
                                                   std::uint32_t positionMs) noexcept;
    [[nodiscard]] foundation::Status PausePlayback() noexcept;
    [[nodiscard]] foundation::Status StopPlayback() noexcept;
    [[nodiscard]] foundation::Status SetOutputVolume(std::uint8_t percent, bool muted) noexcept;
    [[nodiscard]] foundation::Status SetEqBandGainDb(std::size_t bandIndex,
                                                     std::int8_t gainDb) noexcept;

    /// @brief Opens a RIFF/WAVE recording file on `/sd/recordings/` fed by I2S1 ES7210 RX mic.
    [[nodiscard]] foundation::Status StartRecording(std::string_view outputPath) noexcept;
    [[nodiscard]] foundation::Status StopRecording() noexcept;

    /// @brief Advances TX audio decode/mix/DMA slot refill and RX mic capture to WAV.
    void PumpAudio(std::uint64_t nowMs) noexcept;

    /// @brief Background pump entrypoint intended for direct Core 1 scheduling.
    void TickCore1Background(std::uint64_t nowMs) noexcept;

    /// @brief Static trampoline compatible with `void (*)(void*, std::uint64_t)`.
    static void Core1WorkTrampoline(void* ctx, std::uint64_t nowMs) noexcept;

    [[nodiscard]] RadioAudioPumpStats Stats() const noexcept;
    [[nodiscard]] std::uint16_t LastRmsLevel() const noexcept { return m_lastRmsLevel; }
    [[nodiscard]] bool IsPlaying() const noexcept { return m_playing; }
    [[nodiscard]] bool IsRecording() const noexcept { return m_recording; }
    [[nodiscard]] std::int8_t EqBandDb(std::size_t band) const noexcept
    {
        return (band < m_eqBandDb.size()) ? m_eqBandDb[band] : 0;
    }
    [[nodiscard]] hardware::realizations::Esp32S3Sx1262Transceiver& Radio() noexcept
    {
        return m_sx1262;
    }
    [[nodiscard]] hardware::realizations::Esp32S3I2sAudioInput& AudioIn() noexcept
    {
        return m_audioIn;
    }
    [[nodiscard]] environment::mesh_radio_service::VirtualLoraPipe& LoraPipe() noexcept
    {
        return m_loraPipe;
    }

private:
    [[nodiscard]] static foundation::Status
    HookWavWriteAt(void* ctx, std::uint64_t offset, std::span<const std::uint8_t> data) noexcept;
    [[nodiscard]] static foundation::Status HookWavSync(void* ctx) noexcept;
    [[nodiscard]] static ActiveAudioCodec DetectCodec(std::string_view path) noexcept;
    [[nodiscard]] static std::uint16_t ComputeRms(std::span<const std::int16_t> samples) noexcept;
    [[nodiscard]] static hardware::realizations::Sx1262Bandwidth
    MapBandwidth(std::uint32_t hz) noexcept;
    void ClosePlaybackFile() noexcept;
    void CloseRecordingFile() noexcept;
    void PumpAudioPlayback() noexcept;
    void PumpAudioRecording(std::uint64_t nowMs) noexcept;

    TDeckStorageClock& m_storageClock;
    TDeckLiveServices& m_services;
    SystemPsramWorkspace& m_psramWorkspace;

    // Caller-owned internal-DRAM I2S1 RX driver & DMA ping-pong arena (NEVER in PSRAM).
    hardware::realizations::Esp32S3I2sAudioInput& m_audioIn;
    std::span<std::uint8_t> m_rxDmaArena{};

    TDeckSx1262Spi2Bus m_sx1262Bus;
    hardware::realizations::Esp32S3Sx1262Transceiver m_sx1262;
    environment::mesh_radio_service::VirtualLoraPipe m_loraPipe{};
    std::uint8_t m_rfBridgeEndpoint{0xFFU};
    bool m_radioInitialized{false};
    bool m_radioTxInFlight{false};

    environment::audio_mixer_service::FlacDecoder m_flacDecoder{};
    environment::audio_mixer_service::Mp3StreamDecoder m_mp3Decoder{};
    environment::audio_mixer_service::WavStreamWriter m_wavWriter{};
    api::media::WavStreamInfo m_wavInfo{};
    ActiveAudioCodec m_activeCodec{ActiveAudioCodec::None};

    kernel::virtual_file_system::VfsDescriptor m_playFd{
        kernel::virtual_file_system::kInvalidVfsDescriptor};
    std::uint64_t m_playOffset{0ULL};
    std::uint64_t m_playFileBytes{0ULL};
    kernel::virtual_file_system::VfsDescriptor m_recFd{
        kernel::virtual_file_system::kInvalidVfsDescriptor};
    std::uint64_t m_lastRecCheckpointMs{0ULL};
    foundation::StaticString<96U> m_recPath{};

    std::array<std::int8_t, 5U> m_eqBandDb{};
    bool m_audioRxInitialized{false};
    bool m_playing{false};
    bool m_recording{false};
    std::uint16_t m_lastRmsLevel{0U};
    std::uint64_t m_loraTxFrames{0ULL};
    std::uint64_t m_loraRxFrames{0ULL};
    std::uint64_t m_loraRxErrors{0ULL};
    std::uint64_t m_audioTxSamples{0ULL};
    std::uint64_t m_audioRxSamples{0ULL};
};

} // namespace gbx::system_image
