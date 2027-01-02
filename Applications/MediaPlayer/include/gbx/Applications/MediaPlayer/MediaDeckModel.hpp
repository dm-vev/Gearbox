/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   MediaDeckModel.hpp
 *
 * Declares the zero-heap audio playback and voice recorder deck model featuring
 * a fixed-capacity playlist ring buffer, deterministic xorshift shuffle,
 * volume/mute clamping, SD free-space guards, and CRC-32 checkpointing.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::media_player
{

/// Transport state of the audio playback deck.
enum class PlaybackState : std::uint8_t
{
    Stopped = 0U,
    Playing = 1U,
    Paused = 2U,
};

/// Repeat policy applied when reaching the end of a track or playlist.
enum class RepeatMode : std::uint8_t
{
    Off = 0U,
    Track = 1U,
    All = 2U,
};

/// Lifecycle state of the voice memo recorder.
enum class RecorderState : std::uint8_t
{
    Idle = 0U,
    Recording = 1U,
    Paused = 2U,
};

/// Metadata for a single queued audio track.
struct TrackEntry
{
    static constexpr std::size_t kMaxTitleBytes = 47U;
    static constexpr std::size_t kMaxPathBytes = 127U;

    foundation::StaticString<kMaxTitleBytes> title{}; ///< Display title.
    foundation::StaticString<kMaxPathBytes> path{};   ///< VFS path to audio asset.
    std::uint32_t durationMs{0U};                     ///< Track length in milliseconds.
};

/// Layer 4 Audio Playback & Voice Recorder deck model for Gearbox6 OS.
/// Uses a fixed-capacity playlist ring buffer, deterministic shuffle state, volume/mute clamping,
/// SD free-space recording guards, and CRC-32 checkpoint suspend/resume.
class MediaDeckModel
{
public:
    static constexpr std::uint32_t kCheckpointMagic = 0x4D444B36U; // "MDK6"
    static constexpr std::uint32_t kCheckpointVersion = 1U;
    static constexpr std::size_t kMaxTracks = 16U;
    static constexpr std::size_t kMaxMemoLabelBytes = 31U;
    static constexpr std::size_t kCheckpointBufferBytes = 3072U;
    static constexpr std::uint8_t kMaxVolumePercent = 100U;
    static constexpr std::uint32_t kRestartThresholdMs = 3000U;
    static constexpr std::uint64_t kMinFreeBytesToStart = 1024ULL * 1024ULL;
    static constexpr std::uint64_t kMinFreeBytesToContinue = 256ULL * 1024ULL;

    MediaDeckModel() noexcept = default;

    /// Appends a track to the playlist ring buffer (evicting the oldest when full).
    [[nodiscard]] foundation::Status EnqueueTrack(std::string_view title, std::string_view path,
                                                  std::uint32_t durationMs) noexcept;
    /// Empties the playlist and resets playback to Stopped at offset 0.
    void ClearPlaylist() noexcept
    {
        m_head = 0U;
        m_count = 0U;
        m_currentOffset = 0U;
        m_positionMs = 0U;
        m_playbackState = PlaybackState::Stopped;
    }

    /// Returns the currently selected track, or OutOfRange when empty.
    [[nodiscard]] foundation::Expected<TrackEntry> CurrentTrack() const noexcept
    {
        return TrackAt(m_currentOffset);
    }

    /// Returns the track at logical playlist index @p logicalIndex.
    [[nodiscard]] foundation::Expected<TrackEntry> TrackAt(std::size_t logicalIndex) const noexcept
    {
        if (logicalIndex >= m_count)
        {
            return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
        }
        return m_tracks[PhysicalSlot(logicalIndex)];
    }

    /// Select exactly one logical entry regardless of shuffle or repeat mode.
    [[nodiscard]] foundation::Status SelectTrack(std::size_t index) noexcept
    {
        if (index >= m_count)
        {
            return foundation::StatusCode::OutOfRange;
        }
        m_currentOffset = index;
        m_positionMs = 0U;
        return foundation::Status::ok();
    }

    /// Starts or resumes playback, auto-pausing any active voice recording for half-duplex safety.
    [[nodiscard]] foundation::Status Play() noexcept
    {
        if (m_count == 0U)
        {
            return foundation::StatusCode::NotFound;
        }
        if (m_recorderState == RecorderState::Recording)
        {
            m_recorderState = RecorderState::Paused;
        }
        m_playbackState = PlaybackState::Playing;
        return foundation::Status::ok();
    }

    /// Pauses active playback.
    [[nodiscard]] foundation::Status Pause() noexcept
    {
        if (m_playbackState != PlaybackState::Playing)
        {
            return foundation::StatusCode::InvalidState;
        }
        m_playbackState = PlaybackState::Paused;
        return foundation::Status::ok();
    }

    /// Stops playback and rewinds the current track position to 0 ms.
    void Stop() noexcept
    {
        m_playbackState = PlaybackState::Stopped;
        m_positionMs = 0U;
    }

    /// Seeks within the current track, clamping to its duration.
    [[nodiscard]] foundation::Status SeekMs(std::uint32_t positionMs) noexcept
    {
        if (m_count == 0U)
        {
            return foundation::StatusCode::NotFound;
        }
        const std::uint32_t dur = m_tracks[PhysicalSlot(m_currentOffset)].durationMs;
        m_positionMs = (positionMs <= dur) ? positionMs : dur;
        return foundation::Status::ok();
    }

    /// Advances to the next track honoring shuffle and RepeatAll settings.
    [[nodiscard]] foundation::Status NextTrack() noexcept;
    /// Restarts the current track if past kRestartThresholdMs, otherwise steps backward.
    [[nodiscard]] foundation::Status PreviousTrack() noexcept;
    /// Advances playback time by @p elapsedMs, handling track transitions and repeat modes.
    void AdvanceMs(std::uint32_t elapsedMs) noexcept;

    /// Sets the repeat policy (Off, Track, or All).
    void SetRepeatMode(RepeatMode mode) noexcept { m_repeatMode = mode; }
    /// Enables or disables deterministic xorshift track shuffle.
    void SetShuffle(bool enabled) noexcept { m_shuffleEnabled = enabled; }
    /// Sets master volume percentage, clamped to [0, kMaxVolumePercent].
    void SetVolume(std::uint8_t percent) noexcept
    {
        m_volumePercent = (percent <= kMaxVolumePercent) ? percent : kMaxVolumePercent;
    }
    /// Sets or clears mute without altering the stored volume level.
    void SetMuted(bool muted) noexcept { m_muted = muted; }

    /// Starts a voice memo recording if SD free space meets kMinFreeBytesToStart.
    [[nodiscard]] foundation::Status StartRecording(std::string_view memoLabel,
                                                    std::uint64_t sdFreeBytes) noexcept;
    /// Pauses an active voice recording.
    [[nodiscard]] foundation::Status PauseRecording() noexcept
    {
        if (m_recorderState != RecorderState::Recording)
        {
            return foundation::StatusCode::InvalidState;
        }
        m_recorderState = RecorderState::Paused;
        return foundation::Status::ok();
    }
    /// Resumes a paused recording if SD free space remains above kMinFreeBytesToContinue.
    [[nodiscard]] foundation::Status ResumeRecording(std::uint64_t sdFreeBytes) noexcept
    {
        if (m_recorderState != RecorderState::Paused)
        {
            return foundation::StatusCode::InvalidState;
        }
        if (sdFreeBytes < kMinFreeBytesToContinue)
        {
            return foundation::StatusCode::NoSpaceLeft;
        }
        if (m_playbackState == PlaybackState::Playing)
        {
            m_playbackState = PlaybackState::Paused;
        }
        m_recorderState = RecorderState::Recording;
        return foundation::Status::ok();
    }
    /// Stops an active or paused recording and clears live level metering.
    [[nodiscard]] foundation::Status StopRecording() noexcept
    {
        if (m_recorderState == RecorderState::Idle)
        {
            return foundation::StatusCode::InvalidState;
        }
        m_recorderState = RecorderState::Idle;
        m_currentLevel = 0U;
        return foundation::Status::ok();
    }
    /// Updates live/peak metering and elapsed recording duration, aborting on low SD space.
    [[nodiscard]] foundation::Status FeedAudioLevel(std::uint16_t absSampleLevel,
                                                    std::uint32_t elapsedMs,
                                                    std::uint64_t sdFreeBytes) noexcept
    {
        if (m_recorderState != RecorderState::Recording)
        {
            return foundation::StatusCode::InvalidState;
        }
        if (sdFreeBytes < kMinFreeBytesToContinue)
        {
            m_recorderState = RecorderState::Idle;
            m_currentLevel = 0U;
            return foundation::StatusCode::NoSpaceLeft;
        }
        m_currentLevel = absSampleLevel;
        m_peakLevel = (absSampleLevel > m_peakLevel) ? absSampleLevel : m_peakLevel;
        m_recordedMs += elapsedMs;
        return foundation::Status::ok();
    }

    /// Serializes playlist, playback position, volume, and recorder state into a checkpoint.
    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
    /// Restores deck state from a CRC-verified checkpoint (downgrading Recording to Paused).
    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept;

    [[nodiscard]] std::size_t TrackCount() const noexcept { return m_count; }
    [[nodiscard]] std::size_t CurrentTrackIndex() const noexcept { return m_currentOffset; }
    [[nodiscard]] PlaybackState GetPlaybackState() const noexcept { return m_playbackState; }
    [[nodiscard]] RepeatMode GetRepeatMode() const noexcept { return m_repeatMode; }
    [[nodiscard]] bool IsShuffleEnabled() const noexcept { return m_shuffleEnabled; }
    [[nodiscard]] std::uint32_t PositionMs() const noexcept { return m_positionMs; }
    [[nodiscard]] std::uint8_t VolumePercent() const noexcept { return m_volumePercent; }
    [[nodiscard]] std::uint8_t EffectiveVolume() const noexcept
    {
        return m_muted ? 0U : m_volumePercent;
    }
    [[nodiscard]] bool IsMuted() const noexcept { return m_muted; }

    [[nodiscard]] RecorderState GetRecorderState() const noexcept { return m_recorderState; }
    [[nodiscard]] std::string_view ActiveMemoLabel() const noexcept { return m_memoLabel.view(); }
    [[nodiscard]] std::uint32_t RecordedDurationMs() const noexcept { return m_recordedMs; }
    [[nodiscard]] std::uint16_t CurrentLevel() const noexcept { return m_currentLevel; }
    [[nodiscard]] std::uint16_t PeakLevel() const noexcept { return m_peakLevel; }

private:
    [[nodiscard]] std::size_t PhysicalSlot(std::size_t logicalIndex) const noexcept
    {
        return (m_head + logicalIndex) % kMaxTracks;
    }
    [[nodiscard]] std::size_t PickNextShuffleIndex() noexcept;
    [[nodiscard]] bool StepForwardAtEnd() noexcept;
    [[nodiscard]] foundation::Status WritePayload(std::span<std::uint8_t> buffer,
                                                  std::size_t& outBytes) const noexcept;
    [[nodiscard]] foundation::Status ReadPayload(std::span<const std::uint8_t> payload) noexcept;

    std::array<TrackEntry, kMaxTracks> m_tracks{};
    std::size_t m_head{0U};
    std::size_t m_count{0U};
    std::size_t m_currentOffset{0U};

    PlaybackState m_playbackState{PlaybackState::Stopped};
    RepeatMode m_repeatMode{RepeatMode::Off};
    bool m_shuffleEnabled{false};
    std::uint32_t m_shuffleSeed{0x9E3779B9U};
    std::uint32_t m_positionMs{0U};
    std::uint8_t m_volumePercent{75U};
    bool m_muted{false};

    RecorderState m_recorderState{RecorderState::Idle};
    foundation::StaticString<kMaxMemoLabelBytes> m_memoLabel{};
    std::uint32_t m_recordedMs{0U};
    std::uint16_t m_currentLevel{0U};
    std::uint16_t m_peakLevel{0U};
};

} // namespace gbx::apps::media_player
