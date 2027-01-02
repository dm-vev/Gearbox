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
    foundation::StaticString<47U> artist{}, album{};
    std::uint32_t rateHz{};
    std::uint8_t channels{};
    [[nodiscard]] std::uint32_t MemoNumber() const noexcept;
};

struct AudioProgress
{
    std::uint32_t positionMs{}, recordedMs{};
    std::uint16_t rms{};
    bool playing{}, recording{};
    foundation::Status playbackStatus{}, recordingStatus{};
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
    [[nodiscard]] virtual AudioProgress Progress() const noexcept = 0;
    [[nodiscard]] virtual foundation::Status ResumePlayback() noexcept = 0;
    [[nodiscard]] virtual foundation::Status DeleteRecording(std::string_view path) noexcept = 0;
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

    [[nodiscard]] foundation::Status ScanMusicLibrary() noexcept;
    [[nodiscard]] foundation::Status ScanRecordings() noexcept;
    [[nodiscard]] foundation::Status SelectTrack(std::size_t index) noexcept;
    [[nodiscard]] foundation::Status PlayCurrent() noexcept;
    [[nodiscard]] foundation::Status PauseCurrent() noexcept;
    [[nodiscard]] foundation::Status StopCurrent() noexcept;
    [[nodiscard]] foundation::Status SeekMs(std::uint32_t position) noexcept;
    [[nodiscard]] foundation::Status NextTrack() noexcept { return StepTrack(true); }
    [[nodiscard]] foundation::Status PrevTrack() noexcept { return StepTrack(false); }
    [[nodiscard]] foundation::Status ApplyVolumeMute(std::uint8_t percent, bool muted) noexcept;
    [[nodiscard]] const MediaLibraryFile* SongAt(std::size_t index) const noexcept
    {
        return index < m_deck.TrackCount() ? &m_songs[index] : nullptr;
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

    [[nodiscard]] foundation::Status StartMemoRecording(std::string_view label) noexcept;
    [[nodiscard]] foundation::Status StartNextMemo() noexcept;
    [[nodiscard]] foundation::Status StopMemoRecording() noexcept;
    [[nodiscard]] foundation::Status PlayMemo(std::size_t index) noexcept;
    [[nodiscard]] foundation::Status DeleteMemo(std::size_t index) noexcept;
    [[nodiscard]] const MediaLibraryFile* RecordingAt(std::size_t index) const noexcept
    {
        return index < m_recordingCount ? &m_recordings[index] : nullptr;
    }
    [[nodiscard]] bool MemoPlaying() const noexcept { return !m_playingMemo.empty(); }
    /// Poll on Core 0 after the pump, including when the view is closed.
    void Refresh() noexcept;
    [[nodiscard]] foundation::Status TakeError() noexcept
    {
        const auto error = m_error;
        m_error = {};
        return error;
    }
    [[nodiscard]] foundation::Status FeedPcmSamples(std::span<const std::int16_t> pcm,
                                                    std::uint32_t elapsedMs) noexcept;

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
    [[nodiscard]] foundation::Status StepTrack(bool forward) noexcept;
    [[nodiscard]] foundation::Status StartStream(std::string_view path,
                                                 std::uint32_t position) noexcept;
    [[nodiscard]] foundation::Status StartAt(std::uint32_t position) noexcept;
    void RefreshPlayback(const AudioProgress& progress) noexcept;
    std::array<MediaLibraryFile, MediaDeckModel::kMaxTracks> m_songs{};
    foundation::StaticString<TrackEntry::kMaxPathBytes> m_playingMemo{};
    foundation::Status m_error{};
    bool m_pausedStream{false};

    MediaDeckModel& m_deck;
    IMediaAudioPort& m_audio;
    RmsVuMeter m_vuMeter{};
    std::array<std::int8_t, kEqBands> m_eqDb{};
    std::array<MediaLibraryFile, 8U> m_recordings{};
    std::size_t m_recordingCount{0U};
    std::size_t m_playlistCursor{0U};
};

} // namespace gbx::apps::media_player
