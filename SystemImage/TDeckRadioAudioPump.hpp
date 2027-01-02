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
 *   - Compressed audio staging lives in the PSRAM pump slot and audioStreamScratch.
 */

#pragma once

#include "gbx/Bootloader/Esp32S3/PeripheralPowerEsp32S3.hpp"
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "TDeckAudioEqualizer.hpp"
#include "TDeckLiveServices.hpp"
#include "TDeckPsramWorkspace.hpp"
#include "TDeckStorageClock.hpp"
#include "TDeckSx1262Bus.hpp"
#include "gbx/Environment/AudioMixerService/FlacDecoder.hpp"
#include "gbx/Environment/AudioMixerService/Mp3StreamDecoder.hpp"
#include "gbx/Environment/AudioMixerService/WavCodec.hpp"
#include "gbx/Environment/MeshRadioService/VirtualLoraPipe.hpp"
#include "gbx/Foundation/ScopeGuard.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Hardware/Controllers/Audio/Es7210Capture.hpp"
#include "gbx/Hardware/Realizations/Esp32S3I2sAudioDriver.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Sx1262Transceiver.hpp"

namespace gbx::apps::media_player
{
struct MediaLibraryFile;
struct AudioProgress;
} // namespace gbx::apps::media_player

namespace gbx::system_image
{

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
    std::uint32_t radioErrors{};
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
    // One 4096-frame stereo FLAC block. The mixer supports in-place output.
    static constexpr std::size_t kPcmChunkSamples = 8192U;
    static constexpr std::size_t kCodecArenaBytes = 32U * 1024U;
    static constexpr std::size_t kRawReadBytes = 12U * 1024U;
    static constexpr std::size_t kPcmScratchOffset = kCodecArenaBytes;
    static constexpr std::size_t kMixedScratchOffset = kPcmScratchOffset;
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
    void AttachMicrophone(hardware::controllers::Es7210Capture mic) noexcept { m_mic = mic; }
    void AttachLoraGpioHooks(const Sx1262GpioHooks& hooks) noexcept
    {
        m_sx1262Bus.AttachGpioHooks(hooks);
    }

    /// @brief Initializes & calibrates SX1262, attaches `VirtualLoraPipe`, and binds I2S1 RX DMA.
    [[nodiscard]] foundation::Status
    Initialize(const hardware::realizations::Sx1262RfProfile& profile = {}) noexcept;

    /// @brief Applies a new SX1262 RF profile and updates the attached `VirtualLoraPipe` endpoint.
    [[nodiscard]] foundation::Status
    ApplyRfProfile(const hardware::realizations::Sx1262RfProfile& profile) noexcept;

    /// @brief Switches `MeshDaemon` protocol and updates SX1262 RF tuning atomically.
    [[nodiscard]] foundation::Status SwitchMeshProtocol(api::mesh_radio::MeshProtocolKind protocol,
                                                        std::uint64_t nowMs) noexcept
    {
        using P = api::mesh_radio::ModemPresetKind;
        const auto preset = protocol == api::mesh_radio::MeshProtocolKind::MeshCore
                                ? P::MeshCoreStandard
                                : P::LongFast;
        return ConfigureRadio(protocol, m_services.Mesh().ActiveRegion(), preset,
                              m_sx1262.ActiveProfile().txPowerDbm, nowMs);
    }
    /// @brief Pumps outbound `MeshDaemon` frames to SX1262 TX and SX1262 RX frames to `MeshDaemon`.
    using RadioMode = bootloader::esp32s3::LoraHardwarePowerMode;
    void RequestRadioMode(RadioMode mode) noexcept { m_targetMode.store(mode); }
    void PumpRadio(std::uint64_t nowMs) noexcept;
    [[nodiscard]] std::uint32_t RadioErrors() const noexcept { return m_radioErrors; }
    [[nodiscard]] foundation::Status ConfigureRadio(api::mesh_radio::MeshProtocolKind protocol,
                                                    api::mesh_radio::RadioRegionCode region,
                                                    api::mesh_radio::ModemPresetKind preset,
                                                    std::int8_t powerDbm,
                                                    std::uint64_t nowMs) noexcept;

    // Core 1 skips one poll during a short Core 0 queue operation or retune.
    // Callers must release this guard before filesystem or UI work.
    [[nodiscard]] auto LockRadio() const noexcept
    {
        m_radioLock.lock();
        return foundation::make_scope_guard([this]() noexcept { m_radioLock.unlock(); });
    }
    template <typename Operation> bool TryWithRadio(Operation operation) const noexcept
    {
        if (!m_radioLock.try_lock())
        {
            return false;
        }
        const auto guard =
            foundation::make_scope_guard([this]() noexcept { m_radioLock.unlock(); });
        operation();
        return true;
    }
    [[nodiscard]] bool RadioReady() const noexcept { return m_radioInitialized; }

    /// @brief Opens and begins streaming playback from `/sd/music/` (WAV, FLAC, or MP3).
    [[nodiscard]] std::uint32_t AudioDurationMs(std::string_view path) noexcept;
    [[nodiscard]] foundation::Status StartPlayback(std::string_view path,
                                                   std::uint32_t positionMs) noexcept;
    [[nodiscard]] bool ProbeFile(apps::media_player::MediaLibraryFile& file) noexcept;
    [[nodiscard]] apps::media_player::AudioProgress Progress() const noexcept;
    [[nodiscard]] foundation::Status ResumePlayback() noexcept;
    [[nodiscard]] foundation::Status PausePlayback() noexcept;
    [[nodiscard]] foundation::Status StopPlayback() noexcept;
    [[nodiscard]] foundation::Status SetMediaVolume(std::uint8_t percent, bool muted) noexcept;
    [[nodiscard]] foundation::Status SetOutputVolume(std::uint8_t percent, bool muted) noexcept;
    [[nodiscard]] foundation::Status SetEqBandGainDb(std::size_t bandIndex,
                                                     std::int8_t gainDb) noexcept;

    /// @brief Opens a RIFF/WAVE recording file on `/sd/recordings/` fed by I2S1 ES7210 RX mic.
    [[nodiscard]] foundation::Status StartRecording(std::string_view outputPath) noexcept;
    [[nodiscard]] foundation::Status StopRecording() noexcept;

    /// @brief Advances TX audio decode/mix/DMA slot refill and RX mic capture to WAV.
    void PumpAudio(std::uint64_t nowMs) noexcept;

    /// @brief Background pump entrypoint intended for direct Core 1 scheduling.
    void TickCore1Background(std::uint64_t nowMs) noexcept { PumpRadio(nowMs); }

    static void Core1WorkTrampoline(void* ctx, std::uint64_t nowMs) noexcept
    {
        auto* self = static_cast<TDeckRadioAudioPump*>(ctx);
        if (self != nullptr)
        {
            self->TickCore1Background(nowMs);
        }
    }

    [[nodiscard]] RadioAudioPumpStats Stats() const noexcept
    {
        const auto guard = LockRadio();
        return {m_radioInitialized, m_audioRxInitialized, m_playing,      m_recording,
                m_loraTxFrames,     m_loraRxFrames,       m_loraRxErrors, m_audioTxSamples,
                m_audioRxSamples,   m_lastRmsLevel,       m_radioErrors};
    }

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
    [[nodiscard]] foundation::Status
    ProgramProfile(const hardware::realizations::Sx1262RfProfile& profile) noexcept;
    void ClosePlaybackFile() noexcept;
    void CloseRecordingFile() noexcept;
    void PumpAudioPlayback() noexcept;
    std::size_t DecodeAudio(std::span<std::int16_t> pcm) noexcept;
    void FailRecording(foundation::Status error) noexcept;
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
    mutable foundation::SpinLock m_radioLock{};
    bool m_radioInitialized{false};
    enum class RadioPhase : std::uint8_t
    {
        Idle,
        Cad,
        Clear,
        Tx,
        Recover
    };
    RadioPhase m_phase{};
    std::atomic<RadioMode> m_targetMode{RadioMode::BoostedRx};
    RadioMode m_mode{RadioMode::BoostedRx};
    std::uint64_t m_deadlineMs{}, m_nextCadMs{};
    std::uint32_t m_radioErrors{};
    std::uint8_t m_irqFailures{}, m_backoff{};
    [[nodiscard]] foundation::Status ResumeRadio(RadioMode mode) noexcept;
    [[nodiscard]] foundation::Status SubmitFrame(std::span<const std::uint8_t> wire,
                                                 std::uint32_t airMs, std::uint64_t nowMs) noexcept;
    void RecoverRadio(std::uint64_t nowMs) noexcept;
    [[nodiscard]] bool ServiceIrq(std::uint64_t nowMs) noexcept;

    environment::audio_mixer_service::FlacDecoder m_flacDecoder{};
    environment::audio_mixer_service::Mp3StreamDecoder m_mp3Decoder{};
    environment::audio_mixer_service::WavStreamWriter m_wavWriter{};
    api::media::WavStreamInfo m_wavInfo{};
    ActiveAudioCodec m_activeCodec{ActiveAudioCodec::None};

    kernel::virtual_file_system::VfsDescriptor m_playFd{
        kernel::virtual_file_system::kInvalidVfsDescriptor};
    std::uint64_t m_playOffset{0ULL};
    std::uint64_t m_playFileBytes{0ULL};
    std::uint64_t m_discardFrames{};
    std::size_t m_channels{}, m_pcmOffset{}, m_pendingSamples{};
    std::uint32_t m_rateHz{};
    std::uint64_t m_trackSamples{};
    std::uint32_t m_startMs{};
    foundation::Status m_playStatus{}, m_recordStatus{};
    detail::AudioEqualizer m_eq{};
    // PSRAM in the pump slot. No encoded bytes survive between Core 0 calls.
    std::array<std::uint8_t, kRawReadBytes> m_encoded{};

    kernel::virtual_file_system::VfsDescriptor m_recFd{
        kernel::virtual_file_system::kInvalidVfsDescriptor};
    std::uint64_t m_lastRecCheckpointMs{0ULL}, m_rxWaitSinceMs{};
    foundation::StaticString<127U> m_recPath{};

    std::array<std::int8_t, 5U> m_eqBandDb{};
    hardware::controllers::Es7210Capture m_mic{};
    [[nodiscard]] foundation::Status StopMicrophone() noexcept;
    bool m_audioRxInitialized{false};
    std::uint8_t m_silenceSlots{};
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
