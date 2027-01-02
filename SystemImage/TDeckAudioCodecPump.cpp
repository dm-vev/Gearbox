/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckAudioCodecPump.cpp
 *
 * Full-duplex audio playback (WAV, FLAC, MP3 staged in PSRAM -> AudioMixer ->
 * I2S0 TX) and I2S1 ES7210 microphone capture to `/sd/recordings/` WAV.
 */

#include "TDeckAudioProbe.hpp"
#include "TDeckRadioAudioPump.hpp"

#include <algorithm>
#include <array>

#include "gbx/Foundation/AsciiText.hpp"

namespace gbx::system_image
{
namespace
{

namespace fnd = gbx::foundation;
namespace audio_svc = gbx::environment::audio_mixer_service;
namespace vfs_ns = gbx::kernel::virtual_file_system;

[[nodiscard]] bool EndsWithNoCase(std::string_view text, std::string_view suffix) noexcept
{
    return (text.size() >= suffix.size()) &&
           fnd::AsciiText::EqualsIgnoreCase(text.substr(text.size() - suffix.size()), suffix);
}

void CloseVfsFd(TDeckStorageClock& sc, vfs_ns::VfsDescriptor& fd) noexcept
{
    if (fd != vfs_ns::kInvalidVfsDescriptor)
    {
        (void)sc.Vfs().Close(fd, VfsStorageFileAdapter::SystemCaller().processId);
        fd = vfs_ns::kInvalidVfsDescriptor;
    }
}

} // namespace

fnd::Status TDeckRadioAudioPump::StartPlayback(std::string_view path,
                                               std::uint32_t positionMs) noexcept
{
    ClosePlaybackFile();
    const auto codec = DetectCodec(path);
    if (codec == ActiveAudioCodec::None)
    {
        return fnd::StatusCode::NotSupported;
    }
    const auto caller = VfsStorageFileAdapter::SystemCaller();
    const auto stat = m_storageClock.Vfs().Stat(path, caller);
    const auto fd = stat.has_value()
                        ? m_storageClock.Vfs().Open(path, GBX_OPEN_READ, caller)
                        : fnd::Expected<vfs_ns::VfsDescriptor>(fnd::unexpected(stat.error()));
    if (!fd.has_value())
    {
        return fd.error();
    }
    m_playFd = fd.value();
    detail::AudioProbe probe(m_storageClock, m_playFd, stat->sizeBytes, m_encoded);
    if (!probe.Parse(codec, positionMs, m_flacDecoder, false))
    {
        ClosePlaybackFile();
        return fnd::StatusCode::MalformedPayload;
    }
    if (probe.offset >= probe.end)
    {
        return StopPlayback();
    }
    if (codec == ActiveAudioCodec::Mp3)
    {
        m_mp3Decoder.Reset();
    }
    m_activeCodec = codec;
    m_wavInfo = probe.wav;
    m_playOffset = probe.offset;
    m_playFileBytes = probe.end;
    m_discardFrames = probe.discard;
    m_channels = probe.channels;
    m_rateHz = probe.rate;
    m_eq.Reset(m_rateHz, m_eqBandDb);
    m_playing = true;
    (void)m_services.AudioMixer().SetStreamActive(0U, true);
    (void)m_services.AudioOut().set_amplifier_muted(false, true);
    return fnd::Status::ok();
}

fnd::Status TDeckRadioAudioPump::PausePlayback() noexcept
{
    m_playing = false;
    (void)m_services.AudioMixer().SetStreamActive(0U, false);
    return fnd::Status::ok();
}
fnd::Status TDeckRadioAudioPump::StopPlayback() noexcept
{
    ClosePlaybackFile();
    (void)m_services.AudioMixer().SetStreamActive(0U, false);
    (void)m_services.AudioOut().set_amplifier_muted(true, true);
    return fnd::Status::ok();
}

fnd::Status TDeckRadioAudioPump::SetOutputVolume(std::uint8_t percent, bool muted) noexcept
{
    const auto clamped = static_cast<std::uint16_t>(std::min<std::uint16_t>(percent, 100U) * 10U);
    (void)m_services.AudioMixer().SetMasterGainPermille(clamped);
    m_services.AudioMixer().SetMasterMuted(muted);
    (void)m_services.AudioOut().set_volume_permille(clamped);
    return m_services.AudioOut().set_amplifier_muted(muted, true);
}

fnd::Status TDeckRadioAudioPump::SetEqBandGainDb(std::size_t bandIndex, std::int8_t gainDb) noexcept
{
    if (bandIndex >= m_eqBandDb.size())
    {
        return fnd::StatusCode::OutOfRange;
    }
    const auto value = std::clamp<std::int8_t>(gainDb, -12, 12);
    if (value != m_eqBandDb[bandIndex])
    {
        m_eqBandDb[bandIndex] = value;
        m_eq.Reset(m_rateHz, m_eqBandDb);
    }
    return fnd::Status::ok();
}

fnd::Status TDeckRadioAudioPump::StartRecording(std::string_view outputPath) noexcept
{
    CloseRecordingFile();
    if (!m_audioRxInitialized)
    {
        return fnd::StatusCode::DeviceOffline;
    }
    const auto caller = VfsStorageFileAdapter::SystemCaller();
    const auto fd = m_storageClock.Vfs().Open(
        outputPath, GBX_OPEN_WRITE | GBX_OPEN_CREATE | GBX_OPEN_TRUNCATE, caller);
    if (!fd.has_value())
    {
        return fd.error();
    }
    m_recFd = fd.value();
    (void)m_recPath.assign(outputPath);
    if (const auto st =
            m_wavWriter.Begin({this, &HookWavWriteAt, &HookWavSync}, kDefaultRecordRateHz, 1U);
        !st.is_ok())
    {
        CloseRecordingFile();
        return st;
    }
    m_recording = true;
    m_lastRecCheckpointMs = 0ULL;
    return fnd::Status::ok();
}

fnd::Status TDeckRadioAudioPump::StopRecording() noexcept
{
    if (!m_recording)
    {
        return fnd::Status::ok();
    }
    const auto st = m_wavWriter.Finalize();
    CloseRecordingFile();
    return st;
}

void TDeckRadioAudioPump::PumpAudio(std::uint64_t nowMs) noexcept
{
    if (m_playing)
    {
        PumpAudioPlayback();
    }
    if (m_recording)
    {
        PumpAudioRecording(nowMs);
    }
    if (m_playing || m_services.AudioOut().PendingTxBytes() > 0U)
    {
        (void)m_services.AudioOut().ServiceTxDmaSlot();
    }
}

fnd::Status TDeckRadioAudioPump::HookWavWriteAt(void* ctx, std::uint64_t offset,
                                                std::span<const std::uint8_t> data) noexcept
{
    auto* self = static_cast<TDeckRadioAudioPump*>(ctx);
    const auto caller = VfsStorageFileAdapter::SystemCaller();
    const auto written =
        self->m_storageClock.Vfs().Write(self->m_recFd, caller.processId, offset, data);
    return written.has_value() ? fnd::Status::ok() : written.error();
}

fnd::Status TDeckRadioAudioPump::HookWavSync(void* ctx) noexcept
{
    auto* self = static_cast<TDeckRadioAudioPump*>(ctx);
    return self->m_storageClock.Vfs().Sync(self->m_recFd,
                                           VfsStorageFileAdapter::SystemCaller().processId);
}

ActiveAudioCodec TDeckRadioAudioPump::DetectCodec(std::string_view path) noexcept
{
    return EndsWithNoCase(path, ".wav")
               ? ActiveAudioCodec::Wav
               : (EndsWithNoCase(path, ".flac")
                      ? ActiveAudioCodec::Flac
                      : (EndsWithNoCase(path, ".mp3") ? ActiveAudioCodec::Mp3
                                                      : ActiveAudioCodec::None));
}

void TDeckRadioAudioPump::ClosePlaybackFile() noexcept
{
    CloseVfsFd(m_storageClock, m_playFd);
    m_playing = false;
    m_activeCodec = ActiveAudioCodec::None;
    m_pendingSamples = 0U;
    (void)m_services.AudioMixer().SetStreamActive(0U, false);
}
void TDeckRadioAudioPump::CloseRecordingFile() noexcept
{
    CloseVfsFd(m_storageClock, m_recFd);
    m_recording = false;
}

std::size_t TDeckRadioAudioPump::DecodeAudio(std::span<std::int16_t> pcm) noexcept
{
    if (m_playFd == vfs_ns::kInvalidVfsDescriptor || m_playOffset >= m_playFileBytes)
    {
        (void)StopPlayback();
        return 0U;
    }
    const auto limit = static_cast<std::size_t>(
        std::min<std::uint64_t>(m_encoded.size(), m_playFileBytes - m_playOffset));
    const auto n =
        m_storageClock.Vfs().Read(m_playFd, VfsStorageFileAdapter::SystemCaller().processId,
                                  m_playOffset, {m_encoded.data(), limit});
    if (!n.has_value() || !*n)
    {
        (void)StopPlayback();
        return 0U;
    }
    const std::span<const std::uint8_t> chunk{m_encoded.data(), *n};
    std::size_t consumed = 0U;
    const auto d = m_activeCodec == ActiveAudioCodec::Wav
                       ? audio_svc::WavReader::DecodePcmFrames(m_wavInfo, chunk, pcm)
                   : m_activeCodec == ActiveAudioCodec::Flac
                       ? m_flacDecoder.DecodeFrame(chunk, pcm, consumed)
                       : m_mp3Decoder.DecodeFrame(chunk, pcm, consumed);
    if (!d.has_value())
    {
        (void)StopPlayback();
        return 0U;
    }
    std::size_t samples = *d;
    if (m_activeCodec == ActiveAudioCodec::Wav)
    {
        consumed = samples * (m_wavInfo.bitsPerSample / 8U);
    }
    else if (m_activeCodec == ActiveAudioCodec::Mp3)
    {
        const auto& info = m_mp3Decoder.LastFrameInfo();
        if (info.channels != m_channels || info.sampleRateHz != m_rateHz)
        {
            (void)StopPlayback();
            return 0U;
        }
        samples *= m_channels;
        if (!samples)
        {
            m_discardFrames -= std::min<std::uint64_t>(info.samplesPerFrame, m_discardFrames);
        }
    }
    if (!consumed || consumed > chunk.size() || samples > pcm.size())
    {
        (void)StopPlayback();
        return 0U;
    }
    m_playOffset += consumed;
    const auto skip = std::min<std::uint64_t>(samples / m_channels, m_discardFrames);
    m_discardFrames -= skip;
    m_pcmOffset = static_cast<std::size_t>(skip) * m_channels;
    return samples - m_pcmOffset;
}

void TDeckRadioAudioPump::PumpAudioPlayback() noexcept
{
    auto* bytes = m_psramWorkspace.audioStreamScratch.data() + kPcmScratchOffset;
    std::span<std::int16_t> pcm{reinterpret_cast<std::int16_t*>(bytes), kPcmChunkSamples};
    if (m_pendingSamples == 0U)
    {
        const auto decoded = DecodeAudio(pcm);
        if (!decoded)
        {
            return;
        }
        const auto samples = pcm.subspan(m_pcmOffset, decoded);
        m_eq.Apply(samples, m_channels);
        const std::array<std::span<const std::int16_t>, audio_svc::AudioMixerEngine::kStreamCount>
            inputs{{samples, {}, {}, {}}};
        const auto mixed = m_services.AudioMixer().MixFrames(inputs, samples);
        if (!mixed.has_value())
        {
            return;
        }
        m_pendingSamples = *mixed;
        m_lastRmsLevel = detail::ComputeRms(samples);
    }
    const auto w = m_services.AudioOut().write_samples(pcm.subspan(m_pcmOffset, m_pendingSamples));
    if (w.has_value())
    {
        m_audioTxSamples += *w;
        m_pcmOffset += *w;
        m_pendingSamples -= *w;
    }
}

void TDeckRadioAudioPump::PumpAudioRecording(std::uint64_t nowMs) noexcept
{
    std::array<std::int16_t, 256U> rxPcm{};
    const auto got = m_audioIn.read_samples(rxPcm);
    if (!got.has_value() || got.value() == 0U)
    {
        return;
    }
    const auto samples = std::span<const std::int16_t>(rxPcm.data(), got.value());
    m_lastRmsLevel = detail::ComputeRms(samples);
    m_audioRxSamples += got.value();
    (void)m_wavWriter.AppendSamples(samples);
    if ((nowMs - m_lastRecCheckpointMs) >= 2000ULL)
    {
        m_lastRecCheckpointMs = nowMs;
        (void)m_wavWriter.CheckpointHeader(true);
    }
}

} // namespace gbx::system_image
