/* Gearbox6 OS — MediaMemoBinding.cpp */
#include "gbx/Applications/MediaPlayer/MediaLiveAudioBinding.hpp"

namespace gbx::apps::media_player
{
using foundation::Status;
using foundation::StatusCode;

std::uint32_t MediaLibraryFile::MemoNumber() const noexcept
{
    const auto name = path.view().substr(path.view().rfind('/') + 1U);
    if (name.size() <= 9U || !foundation::AsciiText::EqualsIgnoreCase(name.substr(0, 5), "Memo_") ||
        !foundation::AsciiText::EqualsIgnoreCase(name.substr(name.size() - 4U), ".wav"))
        return 0;
    std::uint32_t value = 0;
    for (char c : name.substr(5U, name.size() - 9U))
    {
        if (c < '0' || c > '9' || value >= 100000000U)
            return 0;
        value = value * 10U + static_cast<unsigned>(c - '0');
    }
    return value;
}

Status MediaLiveAudioBinding::ScanRecordings() noexcept
{
    const auto n = m_audio.ListAudioDirectory(kRecordingsDir, m_recordings);
    m_recordingCount = 0;
    if (!n)
        return n.error();
    for (std::size_t i = 0; i < std::min(*n, m_recordings.size()); ++i)
    {
        const auto path = m_recordings[i].path.view();
        if (!path.starts_with("/sd/recordings/") || path.size() <= 19U ||
            path.find_first_of("/\\", 15U) != path.npos ||
            !foundation::AsciiText::EqualsIgnoreCase(path.substr(path.size() - 4U), ".wav") ||
            !m_recordings[i].durationMs)
            continue;
        if (m_recordingCount != i)
            m_recordings[m_recordingCount] = m_recordings[i];
        ++m_recordingCount;
    }
    return Status::ok();
}

Status MediaLiveAudioBinding::StartNextMemo() noexcept
{
    // Directory order is arbitrary. Exclusive creation also covers entries outside the window.
    std::uint32_t next = 1;
    for (std::size_t i = 0; i < m_recordingCount; ++i)
    {
        next = std::max(next, m_recordings[i].MemoNumber() + 1U);
    }
    for (unsigned attempt = 0; attempt < 128U; ++attempt)
    {
        foundation::StaticString<24U> label{"Memo_"};
        (void)label.append_unsigned(next++);
        const auto st = StartMemoRecording(label.view());
        if (st.code() != StatusCode::AlreadyExists)
            return st;
    }
    return StatusCode::AlreadyExists;
}

Status MediaLiveAudioBinding::StartMemoRecording(std::string_view label) noexcept
{
    if (label.empty() || label.find_first_of("/\\") != label.npos ||
        label.find('\0') != label.npos || foundation::AsciiText::TrimWhitespace(label) != label)
        return StatusCode::InvalidArgument;
    if (m_deck.GetRecorderState() != RecorderState::Idle)
        return StatusCode::Busy;
    foundation::StaticString<TrackEntry::kMaxPathBytes> path{"/sd/recordings/"};
    if (!path.append(label) || !path.append(".wav"))
        return StatusCode::PathTooLong;
    const auto space = m_audio.QuerySdFreeBytes();
    if (space < MediaDeckModel::kMinFreeBytesToStart)
        return StatusCode::NoSpaceLeft;
    if (auto st = StopCurrent(); !st.is_ok())
        return st;
    if (auto st = m_deck.StartRecording(label, space); !st.is_ok())
        return st;
    if (auto st = m_audio.StartRecording(path.view()); !st.is_ok())
    {
        (void)m_deck.StopRecording();
        return st;
    }
    return Status::ok();
}

Status MediaLiveAudioBinding::StopMemoRecording() noexcept
{
    if (m_deck.GetRecorderState() == RecorderState::Idle)
        return StatusCode::InvalidState;
    const auto st = m_audio.StopRecording();
    (void)m_deck.StopRecording();
    (void)m_vuMeter.PushPcmFrame({});
    if (!st.is_ok())
        return st;
    return ScanRecordings();
}

Status MediaLiveAudioBinding::PlayMemo(std::size_t index) noexcept
{
    const auto* file = RecordingAt(index);
    if (!file)
        return StatusCode::OutOfRange;
    if (m_deck.GetRecorderState() != RecorderState::Idle)
        return StatusCode::Busy;
    if (auto st = StopCurrent(); !st.is_ok())
        return st;
    if (auto st = StartStream(file->path.view(), 0U); !st.is_ok())
        return st;
    m_playingMemo = file->path;
    return Status::ok();
}

Status MediaLiveAudioBinding::DeleteMemo(std::size_t index) noexcept
{
    const auto* file = RecordingAt(index);
    if (!file)
        return StatusCode::OutOfRange;
    if (m_deck.GetRecorderState() != RecorderState::Idle)
        return StatusCode::Busy;
    if (m_playingMemo.view() == file->path.view())
    {
        if (auto st = StopCurrent(); !st.is_ok())
            return st;
    }
    if (auto st = m_audio.DeleteRecording(file->path.view()); !st.is_ok())
        return st;
    return ScanRecordings();
}

Status MediaLiveAudioBinding::FeedPcmSamples(std::span<const std::int16_t> pcm,
                                             std::uint32_t elapsedMs) noexcept
{
    const auto level = m_vuMeter.PushPcmFrame(pcm);
    if (m_deck.GetRecorderState() != RecorderState::Recording)
        return Status::ok();
    if (!elapsedMs)
        return Status::ok();
    const auto st = m_deck.FeedAudioLevel(level, elapsedMs, m_audio.QuerySdFreeBytes());
    if (!st.is_ok())
    {
        const auto stop = m_audio.StopRecording();
        if (!stop.is_ok())
            return stop;
        (void)ScanRecordings();
    }
    return st;
}

void MediaLiveAudioBinding::Refresh() noexcept
{
    const auto progress = m_audio.Progress();
    RefreshPlayback(progress);
    if (m_deck.GetRecorderState() == RecorderState::Recording && !progress.recording)
    {
        (void)m_deck.StopRecording();
        (void)ScanRecordings();
        m_error = progress.recordingStatus.is_ok() ? Status{StatusCode::InputOutputError}
                                                   : progress.recordingStatus;
    }
    const auto prev = m_deck.RecordedDurationMs();
    const auto elapsed = progress.recordedMs > prev ? progress.recordedMs - prev : 0U;
    const std::int16_t level =
        progress.recording || progress.playing
            ? static_cast<std::int16_t>(std::min<std::uint16_t>(progress.rms, 32767U))
            : 0;
    if (auto st = FeedPcmSamples({&level, 1U}, elapsed); !st.is_ok())
        m_error = st;
}
} // namespace gbx::apps::media_player
