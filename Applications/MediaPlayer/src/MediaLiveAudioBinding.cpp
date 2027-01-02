/* Gearbox6 OS — MediaLiveAudioBinding.cpp */
#include "gbx/Applications/MediaPlayer/MediaLiveAudioBinding.hpp"

namespace gbx::apps::media_player
{
using foundation::Status;
using foundation::StatusCode;

Status MediaLiveAudioBinding::ScanMusicLibrary() noexcept
{
    if (m_deck.GetPlaybackState() != PlaybackState::Stopped)
    {
        return StatusCode::Busy;
    }
    m_deck.ClearPlaylist();
    m_playlistCursor = 0;
    const auto count = m_audio.ListAudioDirectory(kMusicDir, m_songs);
    if (!count)
        return count.error();
    for (std::size_t i = 0; i < std::min(*count, m_songs.size()); ++i)
    {
        const auto& file = m_songs[i];
        auto path = file.path.view();
        const auto dot = path.rfind('.');
        if (!file.durationMs || dot == path.npos)
            continue;
        const auto ext = path.substr(dot);
        using foundation::AsciiText;
        if (!AsciiText::EqualsIgnoreCase(ext, ".wav") &&
            !AsciiText::EqualsIgnoreCase(ext, ".mp3") && !AsciiText::EqualsIgnoreCase(ext, ".flac"))
            continue;
        const auto index = m_deck.TrackCount();
        if (auto st = m_deck.EnqueueTrack(file.title.view(), path, file.durationMs); !st.is_ok())
        {
            m_deck.ClearPlaylist();
            return st;
        }
        if (index != i)
            m_songs[index] = file;
    }
    return Status::ok();
}

Status MediaLiveAudioBinding::SelectTrack(std::size_t index) noexcept
{
    if (index >= m_deck.TrackCount())
        return StatusCode::OutOfRange;
    if (m_deck.GetRecorderState() != RecorderState::Idle)
        return StatusCode::Busy;
    if (auto st = StopCurrent(); !st.is_ok())
        return st;
    m_playlistCursor = index;
    return m_deck.SelectTrack(index);
}

Status MediaLiveAudioBinding::StartStream(std::string_view path, std::uint32_t position) noexcept
{
    if (auto st = m_audio.SetOutputVolume(m_deck.VolumePercent(), m_deck.IsMuted()); !st.is_ok())
    {
        (void)m_audio.StopPlayback();
        return st;
    }
    return m_audio.StartPlayback(path, position);
}

Status MediaLiveAudioBinding::StartAt(std::uint32_t position) noexcept
{
    auto track = m_deck.CurrentTrack();
    if (!track)
        return track.error();
    if (m_deck.GetRecorderState() != RecorderState::Idle)
        return StatusCode::Busy;
    if (MemoPlaying())
    {
        if (auto st = StopCurrent(); !st.is_ok())
            return st;
    }
    m_pausedStream = false;
    if (auto st = StartStream(track->path.view(), position); !st.is_ok())
    {
        m_deck.Stop();
        return st;
    }
    (void)m_deck.SeekMs(position);
    return m_deck.Play();
}

Status MediaLiveAudioBinding::PlayCurrent() noexcept
{
    if (m_deck.GetRecorderState() != RecorderState::Idle)
        return StatusCode::Busy;
    if (m_pausedStream)
    {
        if (auto st = m_audio.ResumePlayback(); !st.is_ok())
            return st;
        m_pausedStream = false;
        return m_deck.Play();
    }
    const auto tr = m_deck.CurrentTrack();
    if (!tr)
        return StatusCode::NotFound;
    return StartAt(m_deck.PositionMs() >= tr->durationMs ? 0U : m_deck.PositionMs());
}

Status MediaLiveAudioBinding::PauseCurrent() noexcept
{
    if (m_deck.GetPlaybackState() != PlaybackState::Playing)
        return StatusCode::InvalidState;
    if (auto st = m_audio.PausePlayback(); !st.is_ok())
        return st;
    m_pausedStream = true;
    (void)m_deck.SeekMs(m_audio.Progress().positionMs);
    return m_deck.Pause();
}

Status MediaLiveAudioBinding::StopCurrent() noexcept
{
    if (m_pausedStream || MemoPlaying() || m_deck.GetPlaybackState() == PlaybackState::Playing)
    {
        if (auto st = m_audio.StopPlayback(); !st.is_ok())
            return st;
    }
    m_deck.Stop();
    m_pausedStream = false;
    m_playingMemo.clear();
    return Status::ok();
}

Status MediaLiveAudioBinding::SeekMs(std::uint32_t position) noexcept
{
    const auto track = m_deck.CurrentTrack();
    if (!track)
        return StatusCode::NotFound;
    if (MemoPlaying() || m_deck.GetRecorderState() != RecorderState::Idle)
        return StatusCode::Busy;
    if (position >= track->durationMs)
    {
        if (auto st = StopCurrent(); !st.is_ok())
            return st;
        return m_deck.SeekMs(track->durationMs);
    }
    if (m_deck.GetPlaybackState() == PlaybackState::Playing)
        return StartAt(position);
    if (m_pausedStream)
    {
        if (auto st = m_audio.StopPlayback(); !st.is_ok())
            return st;
        m_pausedStream = false;
    }
    return m_deck.SeekMs(position);
}

Status MediaLiveAudioBinding::StepTrack(bool forward) noexcept
{
    if (m_deck.GetRecorderState() != RecorderState::Idle)
        return StatusCode::Busy;
    if (m_pausedStream || MemoPlaying())
    {
        if (auto st = m_audio.StopPlayback(); !st.is_ok())
            return st;
        m_pausedStream = false;
        m_playingMemo.clear();
    }
    const auto st = forward ? m_deck.NextTrack() : m_deck.PreviousTrack();
    if (!st.is_ok())
        return st;
    m_playlistCursor = m_deck.CurrentTrackIndex();
    return m_deck.GetPlaybackState() == PlaybackState::Playing ? StartAt(0U) : Status::ok();
}

Status MediaLiveAudioBinding::ApplyVolumeMute(std::uint8_t percent, bool muted) noexcept
{
    percent = std::min(percent, MediaDeckModel::kMaxVolumePercent);
    if (auto st = m_audio.SetOutputVolume(percent, muted); !st.is_ok())
        return st;
    m_deck.SetVolume(percent);
    m_deck.SetMuted(muted);
    return Status::ok();
}

void MediaLiveAudioBinding::RefreshPlayback(const AudioProgress& progress) noexcept
{
    if (MemoPlaying())
    {
        if (!progress.playing)
        {
            m_playingMemo.clear();
            if (!progress.playbackStatus.is_ok())
                m_error = progress.playbackStatus;
        }
        return;
    }
    if (m_deck.GetPlaybackState() != PlaybackState::Playing)
        return;
    if (progress.playing)
    {
        (void)m_deck.SeekMs(progress.positionMs);
        return;
    }
    if (!progress.playbackStatus.is_ok())
    {
        m_deck.Stop();
        m_error = progress.playbackStatus;
        return;
    }
    // Only real EOF advances the queue, regardless of UI refresh cadence.
    if (m_deck.GetRepeatMode() != RepeatMode::Track && !m_deck.NextTrack().is_ok())
    {
        m_deck.Stop();
        if (const auto tr = m_deck.CurrentTrack())
            (void)m_deck.SeekMs(tr->durationMs);
        return;
    }
    m_playlistCursor = m_deck.CurrentTrackIndex();
    if (auto st = StartAt(0U); !st.is_ok())
        m_error = st;
}
} // namespace gbx::apps::media_player
