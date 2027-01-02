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
    if (m_recording)
        return fnd::StatusCode::Busy;
    ClosePlaybackFile();
    m_playStatus = {};
    m_trackSamples = 0;
    m_startMs = positionMs;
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
    auto& out = m_services.AudioOut();
    if (auto st = out.configure_stream({m_rateHz, static_cast<std::uint8_t>(m_channels), 16U});
        !st.is_ok())
    {
        ClosePlaybackFile();
        return st;
    }
    const auto st = ResumePlayback();
    if (!st.is_ok())
        ClosePlaybackFile();
    return st;
}

fnd::Status TDeckRadioAudioPump::ResumePlayback() noexcept
{
    if (m_playFd == vfs_ns::kInvalidVfsDescriptor || m_recording)
        return fnd::StatusCode::InvalidState;
    auto& mixer = m_services.AudioMixer();
    if (auto st = mixer.SetStreamActive(0U, true); !st.is_ok())
        return st;
    if (auto st = m_services.AudioOut().set_amplifier_muted(mixer.IsMasterMuted(), true);
        !st.is_ok())
    {
        (void)mixer.SetStreamActive(0U, false);
        return st;
    }
    m_silenceSlots = 2U;
    m_playing = true;
    m_services.SetAudioActive(true);
    return fnd::Status::ok();
}

fnd::Status TDeckRadioAudioPump::PausePlayback() noexcept
{
    if (!m_playing)
        return fnd::StatusCode::InvalidState;
    if (auto st = m_services.AudioMixer().SetStreamActive(0U, false); !st.is_ok())
        return st;
    m_playing = false;
    m_services.SetAudioActive(false);
    return m_services.AudioOut().set_amplifier_muted(true, true);
}

fnd::Status TDeckRadioAudioPump::StopPlayback() noexcept
{
    ClosePlaybackFile();
    return m_services.AudioOut().set_amplifier_muted(true, true);
}

fnd::Status TDeckRadioAudioPump::SetMediaVolume(std::uint8_t percent, bool muted) noexcept
{
    auto& mixer = m_services.AudioMixer();
    const auto gain = static_cast<std::uint16_t>(std::min<std::uint16_t>(percent, 100U) * 10U);
    if (auto st = mixer.SetStreamGainPermille(0U, gain); !st.is_ok())
        return st;
    if (auto st = mixer.SetStreamMuted(0U, muted); !st.is_ok())
        return st;
    return m_services.AudioOut().set_volume_permille(1000U);
}

fnd::Status TDeckRadioAudioPump::SetOutputVolume(std::uint8_t percent, bool muted) noexcept
{
    const auto clamped = static_cast<std::uint16_t>(std::min<std::uint16_t>(percent, 100U) * 10U);
    if (auto st = m_services.AudioMixer().SetMasterGainPermille(clamped); !st.is_ok())
        return st;
    m_services.AudioMixer().SetMasterMuted(muted);
    // Master gain is already applied in MixFrames; keep the output at unity.
    if (auto st = m_services.AudioOut().set_volume_permille(1000U); !st.is_ok())
        return st;
    return m_services.AudioOut().set_amplifier_muted(muted || !m_playing, true);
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

void TDeckRadioAudioPump::PumpAudio(std::uint64_t nowMs) noexcept
{
    // Fill the tail of a descriptor across codec frame boundaries.
    for (unsigned pass = 0; pass < 2 && m_playing; ++pass)
    {
        const auto before = m_trackSamples;
        PumpAudioPlayback();
        if (m_pendingSamples || before == m_trackSamples)
            break;
    }
    if (m_recording)
    {
        PumpAudioRecording(nowMs);
    }
    // Refill both slots with silence after pause, stop or EOF.
    if (m_playing || m_silenceSlots || m_services.AudioOut().PendingTxBytes() > 0U)
    {
        if (m_services.AudioOut().ServiceTxDmaSlot(!m_playing) && !m_playing && m_silenceSlots)
            --m_silenceSlots;
    }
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
    m_services.SetAudioActive(false);
    m_activeCodec = ActiveAudioCodec::None;
    m_pendingSamples = 0U;
    (void)m_services.AudioMixer().SetStreamActive(0U, false);
}
void TDeckRadioAudioPump::CloseRecordingFile() noexcept
{
    CloseVfsFd(m_storageClock, m_recFd);
    m_recording = false;
    m_services.SetAudioActive(false);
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
        m_playStatus = n ? fnd::Status{fnd::StatusCode::InputOutputError} : n.error();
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
        m_playStatus = d.error();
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
            m_playStatus = fnd::StatusCode::MalformedPayload;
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
        m_playStatus = fnd::StatusCode::MalformedPayload;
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
            m_playStatus = mixed.error();
            (void)StopPlayback();
            return;
        }
        m_pendingSamples = *mixed;
        m_lastRmsLevel = detail::ComputeRms(samples);
    }
    const auto w = m_services.AudioOut().write_samples(pcm.subspan(m_pcmOffset, m_pendingSamples));
    if (w.has_value())
    {
        m_trackSamples += *w;
        m_audioTxSamples += *w;
        m_pcmOffset += *w;
        m_pendingSamples -= *w;
    }
    else
    {
        m_playStatus = w.error();
        (void)StopPlayback();
    }
}

} // namespace gbx::system_image
