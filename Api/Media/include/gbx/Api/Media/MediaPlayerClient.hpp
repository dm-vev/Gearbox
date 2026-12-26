/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMedia
 * File:   MediaPlayerClient.hpp
 *
 * Layer 2 audio streaming, codecs, playback, and alert-tone API header for media player client.
 * Primary types: MediaPlaybackState, MediaPlayerSnapshot, PlaybackStateSubscription, MediaPlayerClient.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/EventTopic.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Media/AudioCodecKind.hpp"
#include "gbx/Api/Media/MediaTrackMetadata.hpp"
#include "gbx/Api/Media/PlaybackSpeed.hpp"
#include "gbx/Api/Media/PlaylistQueue.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::media {

enum class MediaPlaybackState : std::uint8_t {
  Idle = 0,
  Buffering = 1,
  Playing = 2,
  Paused = 3,
  Completed = 4,
  Faulted = 5,
};

struct MediaPlayerSnapshot {
  MediaPlaybackState state{MediaPlaybackState::Idle};
  AudioCodecKind active_codec{AudioCodecKind::Unknown};
  storage::Path active_file_path{};
  foundation::StaticString<MediaTrackMetadata::kMaxTitleBytes> title{};
  foundation::StaticString<MediaTrackMetadata::kMaxArtistBytes> artist{};
  std::uint64_t position_ms{0ULL};
  std::uint64_t duration_ms{0ULL};
  PlaybackSpeed playback_speed{PlaybackSpeed::x1_00()};
  RepeatMode repeat_mode{RepeatMode::Off};
  ShuffleMode shuffle_mode{ShuffleMode::Sequential};
  std::uint16_t volume_permille{700U};
  bool muted{false};
  std::uint16_t queue_index{0U};
  std::uint16_t queue_count{0U};
  foundation::Status last_error{foundation::Status::ok()};

  [[nodiscard]] constexpr bool is_playing() const noexcept {
    return state == MediaPlaybackState::Playing;
  }

  [[nodiscard]] constexpr std::uint16_t progress_permille() const noexcept {
    if (duration_ms == 0ULL) {
      return 0U;
    }
    if (position_ms >= duration_ms) {
      return 1000U;
    }
    return static_cast<std::uint16_t>((position_ms * 1000ULL) / duration_ms);
  }
};

inline constexpr std::string_view kPlaybackStateTopicName = "gbx.media.playback_state";
inline constexpr auto kPlaybackStateTopic =
    ipc::TypedEventTopic<MediaPlayerSnapshot, 1U, ipc::DeliveryQos::DropOldest,
                         ipc::RetainedStatePolicy::RetainLatestPerTopic>::
        from_name(kPlaybackStateTopicName);

static_assert(ipc::detail::WireSafeEventPayload<MediaPlayerSnapshot>);

// Move-only RAII subscription delivering live `MediaPlayerSnapshot` updates from `AudioMixerService`
// to the status bar mini-player and foreground Audio Player application.
class PlaybackStateSubscription {
 public:
  PlaybackStateSubscription() noexcept = default;
  explicit PlaybackStateSubscription(ipc::TopicSubscription underlying) noexcept
      : subscription_(std::move(underlying)) {}

  PlaybackStateSubscription(const PlaybackStateSubscription&) = delete;
  PlaybackStateSubscription& operator=(const PlaybackStateSubscription&) = delete;
  PlaybackStateSubscription(PlaybackStateSubscription&&) noexcept = default;
  PlaybackStateSubscription& operator=(PlaybackStateSubscription&&) noexcept = default;
  ~PlaybackStateSubscription() noexcept = default;

  [[nodiscard]] bool is_active() const noexcept { return subscription_.is_active(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return subscription_.handle(); }

  [[nodiscard]] foundation::Expected<MediaPlayerSnapshot> try_next_state() noexcept {
    const auto ev = subscription_.try_next_event();
    if (!ev.has_value()) {
      return foundation::unexpected(ev.error());
    }
    return ev.value().decode_struct<MediaPlayerSnapshot>();
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<MediaPlayerSnapshot>> async_next_state(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    const auto ev = co_await subscription_.async_next_event(executor, deadline);
    if (!ev.has_value()) {
      co_return foundation::unexpected(ev.error());
    }
    co_return ev.value().decode_struct<MediaPlayerSnapshot>();
  }

 private:
  ipc::TopicSubscription subscription_{};
};

// Client controlling background SD audio playback (MP3, WAV, IMA ADPCM, Ogg Opus) managed by
// the Environment `AudioMixerService` so music & podcasts continue across app switches and lock screen.
class MediaPlayerClient {
 public:
  static constexpr std::string_view kServiceName = "gbx.media.audio_mixer";
  static constexpr std::int32_t kPodcastSkipForwardSeconds = 30;
  static constexpr std::int32_t kPodcastSkipBackwardSeconds = -15;
  static constexpr std::size_t kMaxTracksPerRpcBatch = 4U;  // <= 1.5 KiB per IPC batch

  MediaPlayerClient() noexcept = default;
  explicit MediaPlayerClient(ipc::RpcClient rpc_connection) noexcept
      : rpc_(std::move(rpc_connection)) {}

  MediaPlayerClient(const MediaPlayerClient&) = delete;
  MediaPlayerClient& operator=(const MediaPlayerClient&) = delete;
  MediaPlayerClient(MediaPlayerClient&&) noexcept = default;
  MediaPlayerClient& operator=(MediaPlayerClient&&) noexcept = default;
  ~MediaPlayerClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<MediaPlayerClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<MediaPlayerClient>> async_connect(
      const ipc::ServiceDirectory& directory,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto ep = co_await directory.async_connect_service(
        kServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!ep.has_value()) {
      co_return foundation::unexpected(ep.error());
    }
    co_return MediaPlayerClient{
        ipc::RpcClient{std::move(ep.value()), ipc::protocol_id_from_name(kServiceName)}};
  }

  [[nodiscard]] static coroutines::Task<foundation::Expected<MediaPlayerClient>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  // Starts playing `track_path` on `/sd`; automatically restores saved podcast/audiobook bookmark
  // when `resume_saved_bookmark` is true.
  [[nodiscard]] foundation::Status play_file(
      const storage::Path& track_path,
      bool resume_saved_bookmark = true,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-blocking WaitSet-backed coroutine starting playback of `track_path` on `/sd`.
  [[nodiscard]] coroutines::Task<foundation::Status> async_play_file(
      storage::Path track_path,
      bool resume_saved_bookmark = true,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Zero-bloat playlist handoff: transmits ONLY the 256-byte `/sd` `.m3u8` path over IPC so
  // `AudioMixerService` streams the playlist directly into its PSRAM queue arena.
  [[nodiscard]] foundation::Status play_playlist_from_sd(
      const storage::Path& m3u8_sd_path,
      std::size_t start_index = 0U,
      ShuffleMode shuffle = ShuffleMode::Sequential,
      RepeatMode repeat = RepeatMode::Off,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_play_playlist_from_sd(
      storage::Path m3u8_sd_path,
      std::size_t start_index = 0U,
      ShuffleMode shuffle = ShuffleMode::Sequential,
      RepeatMode repeat = RepeatMode::Off,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Appends (or replaces when `replace_existing == true`) a bounded batch of `PlaylistItem`s.
  [[nodiscard]] foundation::Status enqueue_tracks(
      std::span<const PlaylistItem> tracks,
      bool replace_existing = false,
      bool start_playback = false,
      std::size_t start_index = 0U,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_enqueue_tracks(
      std::span<const PlaylistItem> tracks,
      bool replace_existing = false,
      bool start_playback = false,
      std::size_t start_index = 0U,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status clear_queue(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> list_queue_items(
      std::span<PlaylistItem> out_items,
      std::size_t offset = 0U,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Streams `queue.items()` across IPC in bounded 4-track (`<= 1.5 KiB`) batches so large PSRAM
  // playlists never copy multi-kilobyte payloads in a single IPC frame.
  [[nodiscard]] foundation::Status play_queue(
      const PlaylistQueue& queue,
      std::size_t start_index = 0U,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_connected()) {
      return foundation::StatusCode::InvalidHandle;
    }
    const auto all_items = queue.items();
    if (all_items.empty()) {
      return clear_queue(deadline);
    }
    std::size_t offset = 0U;
    while (offset < all_items.size()) {
      const std::size_t batch_len =
          (all_items.size() - offset < kMaxTracksPerRpcBatch)
              ? (all_items.size() - offset)
              : kMaxTracksPerRpcBatch;
      const bool is_first = (offset == 0U);
      const bool is_last = (offset + batch_len >= all_items.size());
      const foundation::Status st = enqueue_tracks(
          all_items.subspan(offset, batch_len), is_first, is_last, start_index, deadline);
      if (!st.is_ok()) {
        return st;
      }
      offset += batch_len;
    }
    if (const auto st = set_repeat_mode(queue.repeat_mode(), deadline); !st.is_ok()) {
      return st;
    }
    return set_shuffle_mode(queue.shuffle_mode(), deadline);
  }

  [[nodiscard]] foundation::Status pause(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status resume(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status toggle_play_pause(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status stop(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status seek_ms(
      std::uint64_t target_position_ms,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Relative podcast/audiobook skip (e.g. `+30` seconds forward or `-15` seconds rewind).
  [[nodiscard]] foundation::Status skip_seconds(
      std::int32_t signed_delta_seconds,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status skip_forward_30s(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    return skip_seconds(kPodcastSkipForwardSeconds, deadline);
  }

  [[nodiscard]] foundation::Status skip_backward_15s(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    return skip_seconds(kPodcastSkipBackwardSeconds, deadline);
  }

  [[nodiscard]] foundation::Status next_track(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status previous_track(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status set_playback_speed(
      PlaybackSpeed speed,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status set_repeat_mode(
      RepeatMode mode,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status set_shuffle_mode(
      ShuffleMode mode,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status set_volume_permille(
      std::uint16_t volume_permille,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status set_muted(
      bool muted,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<MediaTrackMetadata> inspect_track_metadata(
      const storage::Path& track_path,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<MediaPlayerSnapshot> query_state(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<PlaybackStateSubscription> subscribe_playback_state(
      const ipc::EventBusClient& event_bus,
      std::uint16_t queue_depth = 8U,
      bool receive_retained = true) const noexcept {
    auto sub = event_bus.subscribe_typed(kPlaybackStateTopic, queue_depth, receive_retained);
    if (!sub.has_value()) {
      return foundation::unexpected(sub.error());
    }
    return PlaybackStateSubscription{std::move(sub.value())};
  }

  [[nodiscard]] foundation::Expected<PlaybackStateSubscription> subscribe_playback_state()
      const noexcept;

 private:
  ipc::RpcClient rpc_{};
};

}  // namespace gbx::api::media
