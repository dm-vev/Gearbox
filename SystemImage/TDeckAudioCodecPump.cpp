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

[[nodiscard]] std::uint16_t IntegerSqrtU64(std::uint64_t val) noexcept
{
    if (val == 0ULL)
    {
        return 0U;
    }
    std::uint64_t x = val;
    std::uint64_t y = (x + 1ULL) >> 1U;
    while (y < x)
    {
        x = y;
        y = (x + val / x) >> 1U;
    }
    return static_cast<std::uint16_t>(std::min<std::uint64_t>(x, 65535ULL));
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
                                               std::uint32_t /*positionMs*/) noexcept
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
    m_playFileBytes = stat->sizeBytes;
    m_playOffset = 0ULL;
    m_activeCodec = codec;
    if (codec == ActiveAudioCodec::Wav || codec == ActiveAudioCodec::Flac)
    {
        auto hdrBuf = std::span<std::uint8_t>(
            m_psramWorkspace.audioStreamScratch.data() + kCodecArenaBytes, 4096U);
        const auto n = m_storageClock.Vfs().Read(m_playFd, caller.processId, 0ULL, hdrBuf);
        if (!n.has_value())
        {
            ClosePlaybackFile();
            return n.error();
        }
        const auto hdr = hdrBuf.subspan(0U, n.value());
        fnd::Status parseSt = fnd::Status::ok();
        if (codec == ActiveAudioCodec::Wav)
        {
            const auto info = audio_svc::WavReader::ParseHeader(hdr);
            parseSt = info.has_value() ? fnd::Status::ok() : info.error();
            m_wavInfo = info.has_value() ? info.value() : m_wavInfo;
            m_playOffset = info.has_value() ? info->dataOffsetBytes : 0ULL;
        }
        else
        {
            const auto off = m_flacDecoder.ParseStreamHeader(hdr);
            parseSt = off.has_value() ? fnd::Status::ok() : off.error();
            m_playOffset = off.has_value() ? off.value() : 0ULL;
        }
        if (!parseSt.is_ok())
        {
            ClosePlaybackFile();
            return parseSt;
        }
    }
    else
    {
        m_mp3Decoder.Reset();
    }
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
    m_eqBandDb[bandIndex] = std::clamp<std::int8_t>(gainDb, -12, 12);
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

std::uint16_t TDeckRadioAudioPump::ComputeRms(std::span<const std::int16_t> samples) noexcept
{
    if (samples.empty())
    {
        return 0U;
    }
    std::uint64_t sumSq = 0ULL;
    for (const std::int16_t s : samples)
    {
        const std::int64_t v = s;
        sumSq += static_cast<std::uint64_t>(v * v);
    }
    return IntegerSqrtU64(sumSq / static_cast<std::uint64_t>(samples.size()));
}

void TDeckRadioAudioPump::ClosePlaybackFile() noexcept
{
    CloseVfsFd(m_storageClock, m_playFd);
    m_playing = false;
    m_activeCodec = ActiveAudioCodec::None;
}
void TDeckRadioAudioPump::CloseRecordingFile() noexcept
{
    CloseVfsFd(m_storageClock, m_recFd);
    m_recording = false;
}

void TDeckRadioAudioPump::PumpAudioPlayback() noexcept
{
    if (m_playFd == vfs_ns::kInvalidVfsDescriptor || m_playOffset >= m_playFileBytes)
    {
        (void)StopPlayback();
        return;
    }
    const auto caller = VfsStorageFileAdapter::SystemCaller();
    auto* ws = m_psramWorkspace.audioStreamScratch.data();
    auto rawSpan = std::span<std::uint8_t>(ws + kRawReadOffset, kRawReadBytes);
    const auto readRes =
        m_storageClock.Vfs().Read(m_playFd, caller.processId, m_playOffset, rawSpan);
    if (!readRes.has_value() || readRes.value() == 0U)
    {
        (void)StopPlayback();
        return;
    }
    const auto chunk = rawSpan.subspan(0U, readRes.value());
    auto pcm = std::span<std::int16_t>(reinterpret_cast<std::int16_t*>(ws + kPcmScratchOffset),
                                       kPcmChunkSamples);
    auto mixed = std::span<std::int16_t>(reinterpret_cast<std::int16_t*>(ws + kMixedScratchOffset),
                                         kPcmChunkSamples);
    std::size_t decoded = 0U;
    std::size_t consumed = chunk.size();
    if (m_activeCodec == ActiveAudioCodec::Wav)
    {
        const auto d = audio_svc::WavReader::DecodePcmFrames(m_wavInfo, chunk, pcm);
        decoded = d.has_value() ? d.value() : 0U;
        consumed = (m_wavInfo.bitsPerSample / 8U) * decoded;
    }
    else
    {
        const auto d = (m_activeCodec == ActiveAudioCodec::Flac)
                           ? m_flacDecoder.DecodeFrame(chunk, pcm, consumed)
                           : m_mp3Decoder.DecodeFrame(chunk, pcm, consumed);
        const std::size_t ch =
            (m_activeCodec == ActiveAudioCodec::Mp3)
                ? std::max<std::size_t>(1U, m_mp3Decoder.LastFrameInfo().channels)
                : 1U;
        decoded = d.has_value() ? std::min(pcm.size(), d.value() * ch) : 0U;
    }
    m_playOffset += (consumed > 0U) ? consumed : chunk.size();
    if (decoded == 0U)
    {
        return;
    }
    const std::array<std::span<const std::int16_t>, audio_svc::AudioMixerEngine::kStreamCount> in{
        {std::span<const std::int16_t>(pcm.data(), decoded), {}, {}, {}}};
    const auto mixRes = m_services.AudioMixer().MixFrames(in, mixed.subspan(0U, decoded));
    if (mixRes.has_value() && mixRes.value() > 0U)
    {
        const auto out = std::span<const std::int16_t>(mixed.data(), mixRes.value());
        m_lastRmsLevel = ComputeRms(out);
        if (const auto w = m_services.AudioOut().write_samples(out); w.has_value())
        {
            m_audioTxSamples += w.value();
        }
    }
}

void TDeckRadioAudioPump::PumpAudioRecording(std::uint64_t nowMs) noexcept
{
    auto rxPcm =
        std::span<std::int16_t>(reinterpret_cast<std::int16_t*>(
                                    m_psramWorkspace.audioStreamScratch.data() + kPcmScratchOffset),
                                256U);
    const auto got = m_audioIn.read_samples(rxPcm);
    if (!got.has_value() || got.value() == 0U)
    {
        return;
    }
    const auto samples = std::span<const std::int16_t>(rxPcm.data(), got.value());
    m_lastRmsLevel = ComputeRms(samples);
    m_audioRxSamples += got.value();
    (void)m_wavWriter.AppendSamples(samples);
    if ((nowMs - m_lastRecCheckpointMs) >= 2000ULL)
    {
        m_lastRecCheckpointMs = nowMs;
        (void)m_wavWriter.CheckpointHeader(true);
    }
}

} // namespace gbx::system_image
