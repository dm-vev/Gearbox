/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   MediaDeckModel.cpp
 *
 * Implements the MediaDeckModel playlist ring buffer, xorshift32 shuffle,
 * playback/repeat state transitions, SD free-space recording guards, and
 * CRC-sealed checkpoint serialization.
 */

#include "gbx/Applications/MediaPlayer/MediaDeckModel.hpp"

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::apps::media_player
{
using foundation::AsciiText;
using foundation::BinaryReader;
using foundation::BinaryWriter;
using foundation::CheckpointEnvelope;
using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;
using foundation::unexpected;

namespace
{
template <typename T> [[nodiscard]] bool AssignExpected(Expected<T> value, T& out) noexcept
{
    if (!value.has_value())
    {
        return false;
    }
    out = value.value();
    return true;
}
} // namespace

Status MediaDeckModel::EnqueueTrack(std::string_view title, std::string_view path,
                                    std::uint32_t durationMs) noexcept
{
    const auto cleanTitle = AsciiText::TrimWhitespace(title);
    const auto cleanPath = AsciiText::TrimWhitespace(path);
    if (cleanTitle.empty() || cleanPath.empty() || durationMs == 0U ||
        cleanTitle.size() > TrackEntry::kMaxTitleBytes ||
        cleanPath.size() > TrackEntry::kMaxPathBytes)
    {
        return StatusCode::InvalidArgument;
    }
    TrackEntry entry{};
    if (!entry.title.assign(cleanTitle) || !entry.path.assign(cleanPath))
    {
        return StatusCode::InvalidArgument;
    }
    entry.durationMs = durationMs;
    if (m_count < kMaxTracks)
    {
        m_tracks[PhysicalSlot(m_count++)] = entry;
    }
    else
    {
        m_tracks[m_head] = entry;
        m_head = (m_head + 1U) % kMaxTracks;
        if (m_currentOffset > 0U)
        {
            --m_currentOffset;
        }
        else
        {
            m_positionMs = 0U;
        }
    }
    return Status::ok();
}

std::size_t MediaDeckModel::PickNextShuffleIndex() noexcept
{
    if (m_count <= 1U)
    {
        return 0U;
    }
    // Xorshift32 PRNG yields deterministic shuffle with zero heap or platform RNG dependency.
    std::uint32_t x = (m_shuffleSeed == 0U) ? 0x9E3779B9U : m_shuffleSeed;
    x ^= (x << 13U);
    x ^= (x >> 17U);
    x ^= (x << 5U);
    m_shuffleSeed = x;
    return (m_currentOffset + 1U + (static_cast<std::size_t>(x) % (m_count - 1U))) % m_count;
}

bool MediaDeckModel::StepForwardAtEnd() noexcept
{
    if (m_count == 0U)
    {
        return false;
    }
    if (m_repeatMode == RepeatMode::Track)
    {
        m_positionMs = 0U;
        return true;
    }
    if (m_shuffleEnabled && m_count > 1U)
    {
        m_currentOffset = PickNextShuffleIndex();
        m_positionMs = 0U;
        return true;
    }
    if ((m_currentOffset + 1U) < m_count)
    {
        ++m_currentOffset;
        m_positionMs = 0U;
        return true;
    }
    if (m_repeatMode == RepeatMode::All)
    {
        m_currentOffset = 0U;
        m_positionMs = 0U;
        return true;
    }
    m_positionMs = m_tracks[PhysicalSlot(m_currentOffset)].durationMs;
    m_playbackState = PlaybackState::Stopped;
    return false;
}

Status MediaDeckModel::NextTrack() noexcept
{
    if (m_count == 0U)
    {
        return StatusCode::NotFound;
    }
    if (m_shuffleEnabled && m_count > 1U)
    {
        m_currentOffset = PickNextShuffleIndex();
    }
    else if ((m_currentOffset + 1U) < m_count)
    {
        ++m_currentOffset;
    }
    else if (m_repeatMode == RepeatMode::All)
    {
        m_currentOffset = 0U;
    }
    else
    {
        return StatusCode::OutOfRange;
    }
    m_positionMs = 0U;
    return Status::ok();
}

Status MediaDeckModel::PreviousTrack() noexcept
{
    if (m_count == 0U)
    {
        return StatusCode::NotFound;
    }
    if (m_positionMs > kRestartThresholdMs)
    {
        m_positionMs = 0U;
        return Status::ok();
    }
    if (m_currentOffset > 0U)
    {
        --m_currentOffset;
    }
    else if (m_repeatMode == RepeatMode::All)
    {
        m_currentOffset = m_count - 1U;
    }
    m_positionMs = 0U;
    return Status::ok();
}

void MediaDeckModel::AdvanceMs(std::uint32_t elapsedMs) noexcept
{
    std::uint32_t rem = elapsedMs;
    while (rem > 0U && m_playbackState == PlaybackState::Playing && m_count > 0U)
    {
        const std::uint32_t dur = m_tracks[PhysicalSlot(m_currentOffset)].durationMs;
        const std::uint32_t left = (m_positionMs < dur) ? (dur - m_positionMs) : 0U;
        if (rem < left)
        {
            m_positionMs += rem;
            return;
        }
        rem -= left;
        if (m_repeatMode == RepeatMode::Track && dur > 0U)
        {
            m_positionMs = rem % dur;
            return;
        }
        if (!StepForwardAtEnd())
        {
            return;
        }
    }
}

Status MediaDeckModel::StartRecording(std::string_view memoLabel,
                                      std::uint64_t sdFreeBytes) noexcept
{
    if (m_recorderState != RecorderState::Idle)
    {
        return StatusCode::InvalidState;
    }
    if (sdFreeBytes < kMinFreeBytesToStart)
    {
        return StatusCode::NoSpaceLeft;
    }
    const auto clean = AsciiText::TrimWhitespace(memoLabel);
    if (clean.empty() || clean.size() > kMaxMemoLabelBytes || !m_memoLabel.assign(clean))
    {
        return StatusCode::InvalidArgument;
    }
    if (m_playbackState == PlaybackState::Playing)
    {
        m_playbackState = PlaybackState::Paused;
    }
    m_recordedMs = 0U;
    m_currentLevel = 0U;
    m_peakLevel = 0U;
    m_recorderState = RecorderState::Recording;
    return Status::ok();
}

Status MediaDeckModel::WritePayload(std::span<std::uint8_t> buffer,
                                    std::size_t& outBytes) const noexcept
{
    BinaryWriter w{buffer};
    bool ok = w.WriteU8(static_cast<std::uint8_t>(m_count)).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(m_currentOffset)).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(m_playbackState)).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(m_repeatMode)).is_ok() &&
              w.WriteU8(m_shuffleEnabled ? 1U : 0U).is_ok() && w.WriteU32(m_shuffleSeed).is_ok() &&
              w.WriteU32(m_positionMs).is_ok() && w.WriteU8(m_volumePercent).is_ok() &&
              w.WriteU8(m_muted ? 1U : 0U).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(m_recorderState)).is_ok() &&
              w.WriteLengthPrefixedString(m_memoLabel.view()).is_ok() &&
              w.WriteU32(m_recordedMs).is_ok() && w.WriteU16(m_peakLevel).is_ok();
    for (std::size_t i = 0U; i < m_count && ok; ++i)
    {
        const TrackEntry& t = m_tracks[PhysicalSlot(i)];
        ok = w.WriteLengthPrefixedString(t.title.view()).is_ok() &&
             w.WriteLengthPrefixedString(t.path.view()).is_ok() && w.WriteU32(t.durationMs).is_ok();
    }
    if (!ok)
    {
        return w.GetStatus();
    }
    outBytes = w.BytesWritten();
    return Status::ok();
}

Status MediaDeckModel::ReadPayload(std::span<const std::uint8_t> payload) noexcept
{
    BinaryReader r{payload};
    std::uint8_t cnt = 0U, idx = 0U, pb = 0U, rep = 0U, shuf = 0U, vol = 0U, mute = 0U, rec = 0U;
    std::string_view memo{};
    MediaDeckModel next{};
    bool ok = AssignExpected(r.ReadU8(), cnt) && AssignExpected(r.ReadU8(), idx) &&
              AssignExpected(r.ReadU8(), pb) && AssignExpected(r.ReadU8(), rep) &&
              AssignExpected(r.ReadU8(), shuf) && AssignExpected(r.ReadU32(), next.m_shuffleSeed) &&
              AssignExpected(r.ReadU32(), next.m_positionMs) && AssignExpected(r.ReadU8(), vol) &&
              AssignExpected(r.ReadU8(), mute) && AssignExpected(r.ReadU8(), rec) &&
              AssignExpected(r.ReadLengthPrefixedString(), memo) &&
              AssignExpected(r.ReadU32(), next.m_recordedMs) &&
              AssignExpected(r.ReadU16(), next.m_peakLevel) && cnt <= kMaxTracks && pb <= 2U &&
              rep <= 2U && shuf <= 1U && mute <= 1U && rec <= 2U && (cnt == 0U || idx < cnt) &&
              next.m_memoLabel.assign(memo);
    next.m_count = cnt;
    for (std::size_t i = 0U; i < next.m_count && ok; ++i)
    {
        std::string_view title{}, path{};
        ok = AssignExpected(r.ReadLengthPrefixedString(), title) &&
             AssignExpected(r.ReadLengthPrefixedString(), path) &&
             AssignExpected(r.ReadU32(), next.m_tracks[i].durationMs) &&
             next.m_tracks[i].durationMs > 0U && next.m_tracks[i].title.assign(title) &&
             next.m_tracks[i].path.assign(path);
    }
    if (!ok || !r.IsAtEnd())
    {
        return StatusCode::CheckpointCorrupt;
    }
    next.m_currentOffset = idx;
    next.m_playbackState = static_cast<PlaybackState>(pb);
    next.m_repeatMode = static_cast<RepeatMode>(rep);
    next.m_shuffleEnabled = (shuf != 0U);
    next.SetVolume(vol);
    next.m_muted = (mute != 0U);
    // Downgrade Recording to Paused on restore so resuming never starts writing unprompted.
    const auto rs = static_cast<RecorderState>(rec);
    next.m_recorderState = (rs == RecorderState::Recording) ? RecorderState::Paused : rs;
    *this = next;
    return Status::ok();
}

Expected<std::size_t>
MediaDeckModel::SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    std::array<std::uint8_t, kCheckpointBufferBytes> scratch{};
    std::size_t payloadLen = 0U;
    if (const auto st = WritePayload(scratch, payloadLen); !st.is_ok())
    {
        return unexpected(st);
    }
    return CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointVersion,
                                    std::span<const std::uint8_t>{scratch.data(), payloadLen},
                                    destination);
}

Status MediaDeckModel::RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept
{
    const auto payload =
        CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointVersion, envelopeBytes);
    return payload.has_value() ? ReadPayload(payload.value()) : payload.error();
}

} // namespace gbx::apps::media_player
