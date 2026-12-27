/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — Applications (World1)
 * Module: MediaPlayer
 * File:   MediaLiveAudioBinding.hpp
 * Live wiring adapter connecting `MediaDeckModel` to `/sd/music/`, `/sd/recordings/`,
 * `AudioMixerService` playback, 5-band EQ, voice recorder, and integer-RMS VU metering.
 * Invariants: freestanding C++20 (-fno-exceptions -fno-rtti); zero heap/static mutable `.bss`.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/MediaPlayer/MediaDeckModel.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::media_player
{

/// @brief Discovered audio file entry from `/sd/music/` or `/sd/recordings/`.
struct MediaLibraryFile
{
    foundation::StaticString<TrackEntry::kMaxTitleBytes> title{};
    foundation::StaticString<TrackEntry::kMaxPathBytes> path{};
    std::uint32_t durationMs{0U};
};

/// @brief Portable audio & media-storage port backed by `AudioMixerService` + VFS.
class IMediaAudioPort
{
public:
    virtual ~IMediaAudioPort() noexcept = default;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ListAudioDirectory(std::string_view dirPath, std::span<MediaLibraryFile> outFiles) noexcept = 0;

    [[nodiscard]] virtual std::uint64_t QuerySdFreeBytes() const noexcept = 0;

    [[nodiscard]] virtual foundation::Status StartPlayback(std::string_view path,
                                                           std::uint32_t positionMs) noexcept = 0;
    [[nodiscard]] virtual foundation::Status PausePlayback() noexcept = 0;
    [[nodiscard]] virtual foundation::Status StopPlayback() noexcept = 0;
    [[nodiscard]] virtual foundation::Status SetOutputVolume(std::uint8_t percent,
                                                             bool muted) noexcept = 0;
    [[nodiscard]] virtual foundation::Status SetEqBandGainDb(std::size_t bandIndex,
                                                             std::int8_t gainDb) noexcept = 0;
    [[nodiscard]] virtual foundation::Status
    StartRecording(std::string_view outputPath) noexcept = 0;
    [[nodiscard]] virtual foundation::Status StopRecording() noexcept = 0;
};

/// @brief Exact integer-RMS VU meter with peak hold and linear decay over live PCM16 frames.
class RmsVuMeter
{
public:
    /// @brief Computes integer square root of a 64-bit value with zero floating point.
    [[nodiscard]] static std::uint16_t IntegerSqrt(std::uint64_t value) noexcept
    {
        if (value == 0ULL)
        {
            return 0U;
        }
        std::uint64_t x = value;
        std::uint64_t y = (x + 1ULL) >> 1U;
        while (y < x)
        {
            x = y;
            y = (x + value / x) >> 1U;
        }
        return static_cast<std::uint16_t>(std::min<std::uint64_t>(x, 65535ULL));
    }

    /// @brief Feeds live signed 16-bit PCM samples and updates RMS and peak-hold levels.
    std::uint16_t PushPcmFrame(std::span<const std::int16_t> samples) noexcept
    {
        if (samples.empty())
        {
            m_rms = 0U;
            return 0U;
        }
        std::uint64_t sumSquares = 0ULL;
        for (const std::int16_t s : samples)
        {
            const std::int64_t v = static_cast<std::int64_t>(s);
            sumSquares += static_cast<std::uint64_t>(v * v);
        }
        const std::uint64_t meanSquare = sumSquares / static_cast<std::uint64_t>(samples.size());
        m_rms = IntegerSqrt(meanSquare);
        if (m_rms >= m_peakHold)
        {
            m_peakHold = m_rms;
        }
        else if (m_peakHold > 128U)
        {
            m_peakHold = static_cast<std::uint16_t>(m_peakHold - 128U);
        }
        else
        {
            m_peakHold = 0U;
        }
        return m_rms;
    }

    /// @brief Scales live RMS (`0..32767`) into bar-meter segments (`0..maxSegments`).
    [[nodiscard]] std::uint8_t LevelSegments(std::uint8_t maxSegments = 24U) const noexcept
    {
        return static_cast<std::uint8_t>(std::min<std::uint32_t>(
            maxSegments, (static_cast<std::uint32_t>(m_rms) * maxSegments) / 32767U));
    }

    [[nodiscard]] std::uint16_t RmsLevel() const noexcept { return m_rms; }
    [[nodiscard]] std::uint16_t PeakHold() const noexcept { return m_peakHold; }

private:
    std::uint16_t m_rms{0U};
    std::uint16_t m_peakHold{0U};
};

/// @brief Live media deck controller syncing `/sd/music/`, `/sd/recordings/`, EQ, and VU meter.
class MediaLiveAudioBinding
{
public:
    static constexpr std::size_t kEqBands = 5U;
    static constexpr std::int8_t kMinEqDb = -12;
    static constexpr std::int8_t kMaxEqDb = 12;
    static constexpr std::string_view kMusicDir = "/sd/music";
    static constexpr std::string_view kRecordingsDir = "/sd/recordings";

    MediaLiveAudioBinding(MediaDeckModel& deck, IMediaAudioPort& audio) noexcept
        : m_deck(deck)
        , m_audio(audio)
    {
    }

    /// @brief Scans `/sd/music/` and populates the playlist model with supported tracks.
    [[nodiscard]] foundation::Status ScanMusicLibrary() noexcept
    {
        std::array<MediaLibraryFile, MediaDeckModel::kMaxTracks> files{};
        const auto n = m_audio.ListAudioDirectory(kMusicDir, files);
        if (!n.has_value())
        {
            return n.error();
        }
        m_deck.ClearPlaylist();
        const std::size_t fileCount = std::min(n.value(), files.size());
        for (std::size_t i = 0U; i < fileCount; ++i)
        {
            if (IsSupportedAudio(files[i].path.view()))
            {
                const std::uint32_t dur = (files[i].durationMs == 0U) ? 1000U : files[i].durationMs;
                (void)m_deck.EnqueueTrack(files[i].title.view(), files[i].path.view(), dur);
            }
        }
        m_playlistCursor = 0U;
        return foundation::Status::ok();
    }

    /// @brief Scans `/sd/recordings/` into the voice-memo catalog.
    [[nodiscard]] foundation::Status ScanRecordings() noexcept
    {
        const auto n = m_audio.ListAudioDirectory(kRecordingsDir, m_recordings);
        if (!n.has_value())
        {
            return n.error();
        }
        m_recordingCount = std::min(n.value(), m_recordings.size());
        return foundation::Status::ok();
    }

    /// @brief Starts or resumes playback on both `MediaDeckModel` and the audio service port.
    [[nodiscard]] foundation::Status PlayCurrent() noexcept
    {
        const auto track = m_deck.CurrentTrack();
        if (!track.has_value())
        {
            return track.error();
        }
        if (const auto st = m_audio.StartPlayback(track->path.view(), m_deck.PositionMs());
            !st.is_ok())
        {
            return st;
        }
        return m_deck.Play();
    }

    [[nodiscard]] foundation::Status PauseCurrent() noexcept
    {
        const auto st = m_audio.PausePlayback();
        return st.is_ok() ? m_deck.Pause() : st;
    }

    [[nodiscard]] foundation::Status StopCurrent() noexcept
    {
        m_deck.Stop();
        return m_audio.StopPlayback();
    }

    /// @brief Advances to the next playlist track and restarts playback if active.
    [[nodiscard]] foundation::Status NextTrack() noexcept { return StepTrack(true); }

    /// @brief Steps to the previous playlist track and restarts playback if active.
    [[nodiscard]] foundation::Status PrevTrack() noexcept { return StepTrack(false); }

    /// @brief Applies volume and mute state to both model and live `AudioMixerService` port.
    [[nodiscard]] foundation::Status ApplyVolumeMute(std::uint8_t percent, bool muted) noexcept
    {
        m_deck.SetVolume(percent);
        m_deck.SetMuted(muted);
        return m_audio.SetOutputVolume(m_deck.VolumePercent(), m_deck.IsMuted());
    }

    /// @brief Sets one band of the 5-band parametric EQ (`[-12, +12]` dB) and forwards to mixer.
    [[nodiscard]] foundation::Status SetEqBand(std::size_t band, std::int8_t gainDb) noexcept
    {
        if (band >= kEqBands)
        {
            return foundation::Status{foundation::StatusCode::OutOfRange};
        }
        const std::int8_t clamped = std::clamp(gainDb, kMinEqDb, kMaxEqDb);
        if (const auto st = m_audio.SetEqBandGainDb(band, clamped); !st.is_ok())
        {
            return st;
        }
        m_eqDb[band] = clamped;
        return foundation::Status::ok();
    }

    /// @brief Starts live voice recording into `/sd/recordings/<label>.wav` with SD-space guard.
    [[nodiscard]] foundation::Status StartMemoRecording(std::string_view label) noexcept
    {
        const std::uint64_t freeBytes = m_audio.QuerySdFreeBytes();
        if (const auto st = m_deck.StartRecording(label, freeBytes); !st.is_ok())
        {
            return st;
        }
        foundation::StaticString<TrackEntry::kMaxPathBytes> outPath{};
        if (!outPath.assign(kRecordingsDir) || !outPath.append_char('/') ||
            !outPath.append(label) || !outPath.append(".wav"))
        {
            (void)m_deck.StopRecording();
            return foundation::Status{foundation::StatusCode::PathTooLong};
        }
        if (const auto st = m_audio.StartRecording(outPath.view()); !st.is_ok())
        {
            (void)m_deck.StopRecording();
            return st;
        }
        return foundation::Status::ok();
    }

    /// @brief Stops recording and refreshes `/sd/recordings/`.
    [[nodiscard]] foundation::Status StopMemoRecording() noexcept
    {
        const auto st = m_deck.StopRecording();
        if (!st.is_ok())
        {
            return st;
        }
        const auto audioSt = m_audio.StopRecording();
        if (!audioSt.is_ok())
        {
            return audioSt;
        }
        return ScanRecordings();
    }

    /// @brief Updates the live RMS VU meter from real PCM16 samples and feeds `MediaDeckModel`.
    [[nodiscard]] foundation::Status FeedPcmSamples(std::span<const std::int16_t> pcm,
                                                    std::uint32_t elapsedMs) noexcept
    {
        const std::uint16_t rms = m_vuMeter.PushPcmFrame(pcm);
        if (m_deck.GetRecorderState() == RecorderState::Recording)
        {
            return m_deck.FeedAudioLevel(rms, elapsedMs, m_audio.QuerySdFreeBytes());
        }
        return foundation::Status::ok();
    }

    void MovePlaylistCursor(std::int32_t delta) noexcept
    {
        if (m_deck.TrackCount() == 0U)
        {
            m_playlistCursor = 0U;
            return;
        }
        const std::int64_t next =
            std::clamp<std::int64_t>(static_cast<std::int64_t>(m_playlistCursor) + delta, 0,
                                     static_cast<std::int64_t>(m_deck.TrackCount() - 1U));
        m_playlistCursor = static_cast<std::size_t>(next);
    }

    [[nodiscard]] MediaDeckModel& Deck() noexcept { return m_deck; }
    [[nodiscard]] const MediaDeckModel& Deck() const noexcept { return m_deck; }
    [[nodiscard]] const RmsVuMeter& VuMeter() const noexcept { return m_vuMeter; }
    [[nodiscard]] std::int8_t EqBandDb(std::size_t band) const noexcept
    {
        return (band < kEqBands) ? m_eqDb[band] : 0;
    }
    [[nodiscard]] std::size_t RecordingCount() const noexcept { return m_recordingCount; }
    [[nodiscard]] std::size_t PlaylistCursor() const noexcept { return m_playlistCursor; }

private:
    [[nodiscard]] foundation::Status StepTrack(bool forward) noexcept
    {
        const bool wasPlaying = (m_deck.GetPlaybackState() == PlaybackState::Playing);
        const auto st = forward ? m_deck.NextTrack() : m_deck.PreviousTrack();
        if (!st.is_ok())
        {
            return st;
        }
        m_playlistCursor = m_deck.CurrentTrackIndex();
        return wasPlaying ? PlayCurrent() : foundation::Status::ok();
    }
    [[nodiscard]] static bool IsSupportedAudio(std::string_view path) noexcept
    {
        constexpr std::array<std::string_view, 4U> kExts{{".mp3", ".wav", ".flac", ".ogg"}};
        for (const auto ext : kExts)
        {
            if (path.size() >= ext.size() &&
                foundation::AsciiText::EqualsIgnoreCase(path.substr(path.size() - ext.size()), ext))
            {
                return true;
            }
        }
        return false;
    }

    MediaDeckModel& m_deck;
    IMediaAudioPort& m_audio;
    RmsVuMeter m_vuMeter{};
    std::array<std::int8_t, kEqBands> m_eqDb{};
    std::array<MediaLibraryFile, 8U> m_recordings{};
    std::size_t m_recordingCount{0U};
    std::size_t m_playlistCursor{0U};
};

} // namespace gbx::apps::media_player
