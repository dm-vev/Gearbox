/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   AudioMixerService.hpp
 *
 * World1 audio mixing daemon coordinating playback streams, alert tones,
 * voice recording, playlist queues, and shared-memory PCM ring buffers.
 *
 * Invariants:
 *   - Uses Layer 2 Api/ and Libraries/{Foundation,Coroutines} only.
 *   - Fixed-capacity stream slots; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/RpcServer.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Media/AlertToneClient.hpp"
#include "gbx/Api/Media/AudioCodecKind.hpp"
#include "gbx/Api/Media/AudioInputStream.hpp"
#include "gbx/Api/Media/AudioOutputStream.hpp"
#include "gbx/Api/Media/AudioSampleFormat.hpp"
#include "gbx/Api/Media/MediaPlayerClient.hpp"
#include "gbx/Api/Media/MediaTrackMetadata.hpp"
#include "gbx/Api/Media/PlaybackSpeed.hpp"
#include "gbx/Api/Media/PlaylistQueue.hpp"
#include "gbx/Api/Media/VoiceRecorderClient.hpp"
#include "gbx/Api/Power/CommunicationProfile.hpp"
#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/Event.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/MemoryMappedRegion.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Api/System/SharedMemory.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::environment::audio_mixer_service {

// Server-side descriptor for an active shared-memory SPSC PCM client stream registered with
// `AudioMixerService` (e.g. 60 FPS retro emulator, synth, or spoken-word decoder).
struct RegisteredPcmStreamSlot {
  bool occupied{false};
  api::media::AudioOutputStreamId stream_id{};
  api::system::ProcessId owner_process_id{};
  api::media::AudioStreamRole role{api::media::AudioStreamRole::MusicMedia};
  api::media::AudioSampleFormat format{api::media::AudioSampleFormat::cd_stereo_s16()};
  std::uint32_t ring_capacity_frames{0U};
  std::uint32_t low_watermark_frames{0U};
  std::uint16_t gain_permille{1000U};
  bool paused{false};
  std::uint32_t resampler_frac_q16{0U};
  std::uint32_t last_flush_epoch{0U};
  api::system::SharedMemory ring_vmo{};
  api::system::MemoryMappedRegion mapped_ring{};
  api::system::EventPairEndpoint space_ready_bell{};
};

// Active tone-sequencer cursor synthesizing profile-gated communicator chimes, key clicks,
// and ITU-R M.1677 Morse field cues directly into the stereo I2S output mix.
struct ActiveToneSequencer {
  bool playing{false};
  bool is_haptic_key_click{false};
  bool is_radio_arrival_chime{false};
  api::media::BeepPattern pattern{};
  std::size_t step_index{0U};
  std::uint32_t step_elapsed_frames{0U};
  std::uint32_t phase_accumulator_q16{0U};
};

// World1 Audio Mixer, Background SD Music/Podcast Player, Voice Dictaphone, and Profile-Gated
// Communicator Chime Synthesizer daemon (`gbx.media.audio_mixer` & `gbx.media.voice_recorder`):
//   - Mixes up to 6 concurrent zero-copy shared-memory PCM app streams with saturating Q10
//     fixed-point stereo accumulation and automatic background music ducking during alerts
//   - Drives continuous background microSD music/podcast/audiobook playback across app switches
//     and screen lock, with `PlaybackSpeed` (`0.75x .. 2.00x`) and atomic `.bmk` resume bookmarks
//   - Manages one-key ES7210/I2S voice memo recording onto `/sd/media/voice/` with VU metering
//   - Enforces Nokia `CommunicationProfile` sound attenuation (`Silent` strict mute, `Outdoor`
//     135% boost, `Eco` muted key clicks, `Airplane` muted radio chimes)
class AudioMixerService {
 public:
  static constexpr std::size_t kMaxClientStreams = 6U;
  static constexpr std::uint32_t kMixerOutputSampleRateHz = 44'100U;
  static constexpr std::uint16_t kAlertDuckingPermille = 350U;
  static constexpr std::size_t kPcmWavHeaderBytes = 44U;
  static constexpr std::size_t kImaAdpcmWavHeaderBytes = 60U;
  static constexpr std::uint16_t kImaAdpcmBlockAlignBytes = 256U;
  static constexpr std::size_t kImaAdpcmBlockHeaderBytes = 4U;
  static constexpr std::uint16_t kImaAdpcmSamplesPerBlock =
      1U + ((kImaAdpcmBlockAlignBytes - static_cast<std::uint16_t>(kImaAdpcmBlockHeaderBytes)) * 2U);
  static constexpr std::string_view kMixerServiceName = api::media::MediaPlayerClient::kServiceName;
  static constexpr std::string_view kRecorderServiceName =
      api::media::VoiceRecorderClient::kServiceName;

  AudioMixerService() noexcept : event_loop_(frame_pool_) {}

  AudioMixerService(const AudioMixerService&) = delete;
  AudioMixerService& operator=(const AudioMixerService&) = delete;
  ~AudioMixerService() noexcept = default;

  [[nodiscard]] api::system::EventLoop& event_loop() noexcept { return event_loop_; }
  [[nodiscard]] const api::media::MediaPlayerSnapshot& player_snapshot() const noexcept {
    return player_snapshot_;
  }
  [[nodiscard]] const api::media::PlaylistQueue& playlist_queue() const noexcept {
    return playlist_;
  }
  [[nodiscard]] const api::media::VoiceRecorderStatus& voice_recorder_status() const noexcept {
    return recorder_status_;
  }
  [[nodiscard]] api::media::SoundProfileMode sound_profile() const noexcept {
    return sound_profile_;
  }
  [[nodiscard]] bool key_clicks_enabled() const noexcept { return key_clicks_enabled_; }

  // Synchronizes mixer attenuation rules whenever `PowerProfileService` broadcasts a Nokia
  // `CommunicationProfile` transition (`<50ms`).
  void apply_communication_profile(api::power::CommunicationProfile profile) noexcept {
    switch (profile) {
      case api::power::CommunicationProfile::Normal:
        sound_profile_ = api::media::SoundProfileMode::Normal;
        break;
      case api::power::CommunicationProfile::Silent:
        sound_profile_ = api::media::SoundProfileMode::Silent;
        tone_sequencer_.playing = false;
        break;
      case api::power::CommunicationProfile::Outdoor:
        sound_profile_ = api::media::SoundProfileMode::Outdoor;
        break;
      case api::power::CommunicationProfile::Eco:
        sound_profile_ = api::media::SoundProfileMode::Eco;
        break;
      case api::power::CommunicationProfile::Airplane:
        sound_profile_ = api::media::SoundProfileMode::Airplane;
        if (tone_sequencer_.playing && tone_sequencer_.is_radio_arrival_chime) {
          tone_sequencer_.playing = false;
        }
        break;
    }
  }

  void set_key_clicks_enabled(bool enabled) noexcept { key_clicks_enabled_ = enabled; }

  // --- Low-Latency Shared-Memory App PCM Stream Registration & Mixing ---

  [[nodiscard]] foundation::Expected<api::media::AudioOutputStreamId> register_pcm_stream(
      api::system::ProcessId owner_pid,
      const api::media::AudioOutputStreamConfig& stream_config,
      api::system::SharedMemory ring_vmo = {},
      api::system::MemoryMappedRegion mapped_ring = {},
      api::system::EventPairEndpoint wakeup_bell = {}) noexcept {
    const foundation::Status valid_st = stream_config.validate();
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    if (mapped_ring.is_readable()) {
      const std::uint64_t required_ring_bytes =
          static_cast<std::uint64_t>(stream_config.ring_capacity_frames()) *
          static_cast<std::uint64_t>(stream_config.format().bytes_per_frame());
      if (mapped_ring.size_bytes() <
          (sizeof(api::media::AudioSharedRingControl) + required_ring_bytes)) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
      }
    }
    for (auto& slot : streams_) {
      if (!slot.occupied) {
        const api::media::AudioOutputStreamId assigned_id{next_stream_id_++};
        slot.occupied = true;
        slot.stream_id = assigned_id;
        slot.owner_process_id = owner_pid;
        slot.role = stream_config.role();
        slot.format = stream_config.format();
        slot.ring_capacity_frames = stream_config.ring_capacity_frames();
        slot.low_watermark_frames = stream_config.low_watermark_frames();
        slot.gain_permille = stream_config.initial_gain_permille();
        slot.paused = false;
        slot.resampler_frac_q16 = 0U;
        slot.last_flush_epoch = 0U;
        slot.ring_vmo = std::move(ring_vmo);
        slot.mapped_ring = std::move(mapped_ring);
        slot.space_ready_bell = std::move(wakeup_bell);
        return assigned_id;
      }
    }
    return foundation::unexpected(foundation::Status{foundation::StatusCode::QuotaExceeded});
  }

  [[nodiscard]] foundation::Status set_stream_paused(api::media::AudioOutputStreamId stream_id,
                                                     bool paused) noexcept {
    for (auto& slot : streams_) {
      if (slot.occupied && slot.stream_id == stream_id) {
        slot.paused = paused;
        if (auto* hdr = ring_control_for(slot); hdr != nullptr) {
          hdr->paused_flag.store(paused ? 1U : 0U, std::memory_order_release);
        }
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::NotFound;
  }

  [[nodiscard]] foundation::Status unregister_pcm_stream(
      api::media::AudioOutputStreamId stream_id) noexcept {
    for (auto& slot : streams_) {
      if (slot.occupied && slot.stream_id == stream_id) {
        release_stream_slot(slot);
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::NotFound;
  }

  void reap_streams_for_process(api::system::ProcessId exited_pid) noexcept {
    for (auto& slot : streams_) {
      if (slot.occupied && slot.owner_process_id == exited_pid) {
        release_stream_slot(slot);
      }
    }
  }

  [[nodiscard]] std::size_t active_client_stream_count() const noexcept {
    std::size_t count = 0U;
    for (const auto& slot : streams_) {
      if (slot.occupied && !slot.paused) {
        ++count;
      }
    }
    return count;
  }

  // Deterministic zero-heap saturating stereo PCM mixer (`int16_t` interleaved `[L0, R0, L1, R1...]`).
  // Drains mapped SPSC rings, applies per-stream gain, master volume, and alert ducking, overlays
  // any active chime/Morse step, and signals `space_ready_bell` when occupancy drops below watermark.
  std::size_t mix_stereo_s16_frames(std::span<std::int16_t> interleaved_stereo_out) noexcept {
    const std::size_t frame_count = interleaved_stereo_out.size() / 2U;
    if (frame_count == 0U) {
      return 0U;
    }
    for (std::size_t i = 0U; i < frame_count * 2U; ++i) {
      interleaved_stereo_out[i] = 0;
    }

    const std::uint32_t master_gain =
        player_snapshot_.muted ? 0U : static_cast<std::uint32_t>(player_snapshot_.volume_permille);
    const std::uint32_t media_duck =
        (tone_sequencer_.playing && !tone_sequencer_.is_haptic_key_click) ? kAlertDuckingPermille
                                                                          : 1000U;

    for (auto& slot : streams_) {
      if (!slot.occupied) {
        continue;
      }
      api::media::AudioSharedRingControl* hdr = ring_control_for(slot);
      if (hdr == nullptr) {
        continue;
      }
      // Strictly validate client-writable ring metadata against trusted server-side slot
      // invariants and mapped VMO size so a compromised client can never trigger OOB reads.
      const std::uint32_t trusted_cap = slot.ring_capacity_frames;
      const std::uint32_t trusted_bpf = slot.format.bytes_per_frame();
      if (!slot.format.is_valid() || trusted_cap == 0U ||
          !foundation::is_power_of_two(trusted_cap) || trusted_bpf == 0U) {
        continue;
      }
      const std::uint64_t payload_region_bytes =
          slot.mapped_ring.size_bytes() - sizeof(api::media::AudioSharedRingControl);
      const std::uint64_t required_ring_bytes =
          static_cast<std::uint64_t>(trusted_cap) * static_cast<std::uint64_t>(trusted_bpf);
      if (required_ring_bytes > payload_region_bytes) {
        continue;
      }
      if (hdr->capacity_frames != trusted_cap || hdr->bytes_per_frame != trusted_bpf) {
        continue;
      }

      const std::uint32_t current_flush_epoch = hdr->flush_epoch.load(std::memory_order_acquire);
      const std::uint64_t flush_target = hdr->flush_target_frames.load(std::memory_order_acquire);
      const std::uint64_t written = hdr->producer_write_frames.load(std::memory_order_acquire);
      std::uint64_t consumed = hdr->consumer_read_frames.load(std::memory_order_relaxed);

      const std::uint64_t clamped_flush = (flush_target <= written) ? flush_target : written;
      bool flush_applied = false;
      if (current_flush_epoch != slot.last_flush_epoch) {
        slot.resampler_frac_q16 = 0U;
        slot.last_flush_epoch = current_flush_epoch;
        flush_applied = true;
      }
      if (clamped_flush > consumed) {
        consumed = clamped_flush;
        slot.resampler_frac_q16 = 0U;
        flush_applied = true;
      }

      const bool stream_paused =
          slot.paused || (hdr->paused_flag.load(std::memory_order_acquire) != 0U);
      if (stream_paused) {
        if (flush_applied) {
          hdr->consumer_read_frames.store(consumed, std::memory_order_release);
          const std::uint64_t rem = (written >= consumed) ? (written - consumed) : 0ULL;
          const std::uint32_t raw_wm = hdr->low_watermark_frames.load(std::memory_order_relaxed);
          const std::uint32_t eff_wm =
              (raw_wm > 0U && raw_wm < trusted_cap) ? raw_wm : slot.low_watermark_frames;
          if (rem <= eff_wm && slot.space_ready_bell.is_valid()) {
            (void)slot.space_ready_bell.signal_peer();
          }
        }
        continue;
      }

      if (written <= consumed) {
        if (flush_applied) {
          hdr->consumer_read_frames.store(consumed, std::memory_order_release);
          if (slot.space_ready_bell.is_valid()) {
            (void)slot.space_ready_bell.signal_peer();
          }
        } else {
          hdr->underrun_count.fetch_add(1U, std::memory_order_relaxed);
        }
        continue;
      }
      const std::uint64_t raw_avail = written - consumed;
      const std::uint64_t avail = (raw_avail > trusted_cap) ? trusted_cap : raw_avail;

      const std::uint32_t raw_gain = hdr->gain_permille.load(std::memory_order_relaxed);
      const std::uint32_t stream_gain =
          (raw_gain > api::media::AudioOutputStreamConfig::kMaxGainPermille)
              ? api::media::AudioOutputStreamConfig::kMaxGainPermille
              : raw_gain;
      const bool duckable = (slot.role == api::media::AudioStreamRole::MusicMedia ||
                             slot.role == api::media::AudioStreamRole::PodcastSpokenWord);
      const std::uint32_t effective_permille =
          (((stream_gain * master_gain) / 1000U) * (duckable ? media_duck : 1000U)) / 1000U;

      const std::uint8_t* ring_bytes =
          slot.mapped_ring.const_bytes().data() + sizeof(api::media::AudioSharedRingControl);
      const std::size_t mask = static_cast<std::size_t>(trusted_cap) - 1U;
      const std::uint64_t step_q16 =
          (static_cast<std::uint64_t>(slot.format.sample_rate_hz) << 16U) /
          static_cast<std::uint64_t>(kMixerOutputSampleRateHz);

      std::size_t consumed_frames = 0U;
      if (slot.format.sample_rate_hz == kMixerOutputSampleRateHz &&
          slot.resampler_frac_q16 == 0U) {
        const std::size_t to_mix =
            (avail < frame_count) ? static_cast<std::size_t>(avail) : frame_count;
        for (std::size_t f = 0U; f < to_mix; ++f) {
          const std::size_t ring_idx = (static_cast<std::size_t>(consumed) + f) & mask;
          const std::uint8_t* frame_ptr = ring_bytes + (ring_idx * trusted_bpf);
          std::int16_t left_raw = 0;
          std::int16_t right_raw = 0;
          decode_pcm_frame_to_s16_stereo(frame_ptr, slot.format, left_raw, right_raw);

          const std::int32_t scaled_l =
              (static_cast<std::int32_t>(left_raw) *
               static_cast<std::int32_t>(effective_permille)) /
              1000;
          const std::int32_t scaled_r =
              (static_cast<std::int32_t>(right_raw) *
               static_cast<std::int32_t>(effective_permille)) /
              1000;

          interleaved_stereo_out[f * 2U] =
              saturate_s16(static_cast<std::int32_t>(interleaved_stereo_out[f * 2U]) + scaled_l);
          interleaved_stereo_out[(f * 2U) + 1U] = saturate_s16(
              static_cast<std::int32_t>(interleaved_stereo_out[(f * 2U) + 1U]) + scaled_r);
        }
        consumed_frames = to_mix;
      } else {
        // Fixed-point Q16.16 linear-interpolating sample-rate resampler (e.g., 32,768 Hz retro
        // emulator APU or 16,000 Hz voice -> 44,100 Hz master mix at true pitch and speed).
        std::size_t src_offset = 0U;
        std::uint32_t frac_q16 = slot.resampler_frac_q16;
        for (std::size_t f = 0U; f < frame_count; ++f) {
          if (src_offset >= avail) {
            hdr->underrun_count.fetch_add(1U, std::memory_order_relaxed);
            break;
          }
          const std::size_t idx0 = (static_cast<std::size_t>(consumed) + src_offset) & mask;
          const std::size_t next_off =
              ((src_offset + 1U) < avail) ? (src_offset + 1U) : src_offset;
          const std::size_t idx1 = (static_cast<std::size_t>(consumed) + next_off) & mask;

          std::int16_t l0 = 0;
          std::int16_t r0 = 0;
          std::int16_t l1 = 0;
          std::int16_t r1 = 0;
          decode_pcm_frame_to_s16_stereo(ring_bytes + (idx0 * trusted_bpf), slot.format, l0, r0);
          decode_pcm_frame_to_s16_stereo(ring_bytes + (idx1 * trusted_bpf), slot.format, l1, r1);

          const std::int32_t interp_l =
              static_cast<std::int32_t>(l0) +
              (((static_cast<std::int32_t>(l1) - static_cast<std::int32_t>(l0)) *
                static_cast<std::int32_t>(frac_q16)) >>
               16);
          const std::int32_t interp_r =
              static_cast<std::int32_t>(r0) +
              (((static_cast<std::int32_t>(r1) - static_cast<std::int32_t>(r0)) *
                static_cast<std::int32_t>(frac_q16)) >>
               16);

          const std::int32_t scaled_l =
              (interp_l * static_cast<std::int32_t>(effective_permille)) / 1000;
          const std::int32_t scaled_r =
              (interp_r * static_cast<std::int32_t>(effective_permille)) / 1000;

          interleaved_stereo_out[f * 2U] =
              saturate_s16(static_cast<std::int32_t>(interleaved_stereo_out[f * 2U]) + scaled_l);
          interleaved_stereo_out[(f * 2U) + 1U] = saturate_s16(
              static_cast<std::int32_t>(interleaved_stereo_out[(f * 2U) + 1U]) + scaled_r);

          const std::uint64_t next_pos_q16 = static_cast<std::uint64_t>(frac_q16) + step_q16;
          src_offset += static_cast<std::size_t>(next_pos_q16 >> 16U);
          frac_q16 = static_cast<std::uint32_t>(next_pos_q16 & 0xFFFFU);
        }
        if (src_offset > avail) {
          consumed_frames = static_cast<std::size_t>(avail);
          slot.resampler_frac_q16 = 0U;
        } else {
          consumed_frames = src_offset;
          slot.resampler_frac_q16 = frac_q16;
        }
      }

      const std::uint64_t next_consumed = consumed + consumed_frames;
      hdr->consumer_read_frames.store(next_consumed, std::memory_order_release);
      const std::uint64_t remaining = (written >= next_consumed) ? (written - next_consumed) : 0ULL;
      const std::uint32_t raw_wm = hdr->low_watermark_frames.load(std::memory_order_relaxed);
      const std::uint32_t effective_wm =
          (raw_wm > 0U && raw_wm < trusted_cap) ? raw_wm : slot.low_watermark_frames;
      if (remaining <= effective_wm && slot.space_ready_bell.is_valid()) {
        (void)slot.space_ready_bell.signal_peer();
      }
    }

    if (tone_sequencer_.playing) {
      overlay_active_tone_steps(interleaved_stereo_out.subspan(0U, frame_count * 2U), frame_count);
    }
    return frame_count;
  }

  // --- Background SD Music / Podcast / Audiobook Queue & Auto-Bookmarking ---

  [[nodiscard]] foundation::Status start_track_playback(
      const api::storage::Path& track_path,
      std::string_view title_hint = {},
      std::uint64_t duration_ms = 0ULL,
      bool restore_saved_bookmark = true) noexcept {
    if (track_path.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    persist_active_track_bookmark_if_needed(false);

    player_snapshot_.active_file_path = track_path;
    player_snapshot_.active_codec = infer_codec_from_extension(track_path.extension());
    player_snapshot_.duration_ms = duration_ms;
    player_snapshot_.position_ms = 0ULL;
    player_snapshot_.last_error = foundation::Status::ok();
    if (!title_hint.empty()) {
      (void)player_snapshot_.title.assign(title_hint);
    } else {
      (void)player_snapshot_.title.assign(track_path.stem());
    }

    if (restore_saved_bookmark) {
      const auto saved = api::media::MediaBookmarkStore::load_bookmark(track_path);
      if (saved.has_value() && !saved.value().finished_listening) {
        player_snapshot_.position_ms = saved.value().resume_bookmark_ms;
        if (const auto spd =
                api::media::PlaybackSpeed::from_permille(saved.value().preferred_speed_permille);
            spd.has_value()) {
          player_snapshot_.playback_speed = spd.value();
        }
      }
    }
    player_snapshot_.state = api::media::MediaPlaybackState::Playing;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status load_playlist_queue(const api::media::PlaylistQueue& queue,
                                                       std::size_t start_index = 0U) noexcept {
    playlist_ = queue;
    if (playlist_.empty()) {
      player_snapshot_.state = api::media::MediaPlaybackState::Idle;
      player_snapshot_.queue_count = 0U;
      player_snapshot_.queue_index = 0U;
      return foundation::Status::ok();
    }
    const foundation::Status sel_st =
        playlist_.select_index(start_index < playlist_.size() ? start_index : 0U);
    if (!sel_st.is_ok()) {
      return sel_st;
    }
    sync_queue_counters();
    const auto item = playlist_.current_item();
    if (!item.has_value()) {
      return foundation::StatusCode::InternalError;
    }
    return start_track_playback(item.value().track_path, item.value().effective_title(),
                                item.value().duration_seconds * 1000ULL, true);
  }

  void pause_media_playback() noexcept {
    if (player_snapshot_.state == api::media::MediaPlaybackState::Playing) {
      player_snapshot_.state = api::media::MediaPlaybackState::Paused;
      persist_active_track_bookmark_if_needed(false);
    }
  }

  void resume_media_playback() noexcept {
    if (player_snapshot_.state == api::media::MediaPlaybackState::Paused &&
        !player_snapshot_.active_file_path.empty()) {
      player_snapshot_.state = api::media::MediaPlaybackState::Playing;
    }
  }

  [[nodiscard]] foundation::Status skip_relative_seconds(std::int32_t delta_seconds) noexcept {
    if (player_snapshot_.active_file_path.empty()) {
      return foundation::StatusCode::InvalidState;
    }
    const std::int64_t delta_ms = static_cast<std::int64_t>(delta_seconds) * 1000LL;
    std::int64_t next_pos = static_cast<std::int64_t>(player_snapshot_.position_ms) + delta_ms;
    if (next_pos < 0LL) {
      next_pos = 0LL;
    }
    if (player_snapshot_.duration_ms > 0ULL &&
        static_cast<std::uint64_t>(next_pos) > player_snapshot_.duration_ms) {
      next_pos = static_cast<std::int64_t>(player_snapshot_.duration_ms);
    }
    player_snapshot_.position_ms = static_cast<std::uint64_t>(next_pos);
    return foundation::Status::ok();
  }

  void set_playback_speed(api::media::PlaybackSpeed speed) noexcept {
    player_snapshot_.playback_speed = speed;
  }

  [[nodiscard]] foundation::Status advance_to_next_track(bool explicit_user_skip) noexcept {
    if (!explicit_user_skip) {
      persist_active_track_bookmark_if_needed(true);
    }
    const auto next = playlist_.advance_next(explicit_user_skip);
    sync_queue_counters();
    if (!next.has_value()) {
      player_snapshot_.state = api::media::MediaPlaybackState::Completed;
      return foundation::Status::ok();
    }
    return start_track_playback(next.value().track_path, next.value().effective_title(),
                                next.value().duration_seconds * 1000ULL, false);
  }

  // --- Profile-Gated Alert Chime, Morse, and QWERTY Key-Click Synthesizer ---

  [[nodiscard]] foundation::Status trigger_alert_chime(api::media::AlertChimeKind kind) noexcept {
    const bool is_click = (kind == api::media::AlertChimeKind::QwertyKeyClick ||
                           kind == api::media::AlertChimeKind::TrackballStepTick);
    if (is_click && !key_clicks_enabled_) {
      return foundation::Status::ok();
    }
    const bool is_radio = (kind == api::media::AlertChimeKind::LoRaDirectMessage ||
                           kind == api::media::AlertChimeKind::LoRaChannelBroadcast ||
                           kind == api::media::AlertChimeKind::TelegramMessage ||
                           kind == api::media::AlertChimeKind::MailIncoming);

    api::media::BeepPattern pat = build_preset_chime_pattern(kind);
    return trigger_beep_pattern(pat, is_click, is_radio);
  }

  [[nodiscard]] foundation::Status trigger_beep_pattern(const api::media::BeepPattern& pattern,
                                                        bool is_haptic_or_key_click = false,
                                                        bool is_radio_arrival = false) noexcept {
    if (pattern.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    const std::uint16_t check_gain = api::media::AlertToneClient::compute_profile_gain_permille(
        sound_profile_, 1000U, is_haptic_or_key_click, is_radio_arrival);
    if (check_gain == 0U) {
      return foundation::Status::ok();  // Muted by active Nokia profile (`Silent` / `Eco` / `Airplane`).
    }
    // Never let a low-priority key click preempt an ongoing incoming message chime.
    if (is_haptic_or_key_click && tone_sequencer_.playing && !tone_sequencer_.is_haptic_key_click) {
      return foundation::Status::ok();
    }
    tone_sequencer_.playing = true;
    tone_sequencer_.is_haptic_key_click = is_haptic_or_key_click;
    tone_sequencer_.is_radio_arrival_chime = is_radio_arrival;
    tone_sequencer_.pattern = pattern;
    tone_sequencer_.step_index = 0U;
    tone_sequencer_.step_elapsed_frames = 0U;
    tone_sequencer_.phase_accumulator_q16 = 0U;
    return foundation::Status::ok();
  }

  // --- Voice Recorder Dictaphone Session State Machine (`/sd/media/voice/`) ---

  void set_voice_output_directory(std::string_view voice_dir_path) noexcept {
    (void)voice_dir_override_.assign(voice_dir_path);
  }

  [[nodiscard]] foundation::Expected<api::storage::Path> begin_voice_recording(
      api::media::RecordingProfile profile,
      std::string_view title_slug,
      api::system::UtcTimestamp now_utc) noexcept {
    if (recorder_status_.state == api::media::VoiceRecorderState::Recording ||
        recorder_status_.state == api::media::VoiceRecorderState::Paused) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::AlreadyExists});
    }
    // Reject Ogg/Opus profiles cleanly until an Ogg/Opus encoder backend is attached; never emit
    // RIFF/WAVE Linear PCM bytes into a `.opus` file.
    if (profile == api::media::RecordingProfile::VoiceNoteOpus16kbps ||
        profile == api::media::RecordingProfile::VoiceWidebandOpus24kbps) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
    }
    const std::string_view target_dir_sv =
        !voice_dir_override_.empty() ? voice_dir_override_.view()
                                     : api::media::VoiceRecorderClient::kDefaultVoiceDirectory;
    const auto voice_dir = api::storage::Path::parse_normalized(target_dir_sv);
    if (!voice_dir.has_value()) {
      return foundation::unexpected(voice_dir.error());
    }
    const foundation::Status mkdir_st =
        api::storage::Directory::create_directories_recursive(voice_dir.value());
    if (!mkdir_st.is_ok()) {
      return foundation::unexpected(mkdir_st);
    }

    foundation::StaticString<63> filename{};
    (void)filename.assign("voice_");
    if (!title_slug.empty()) {
      for (const char ch : title_slug) {
        const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                        (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
        if (ok) {
          (void)filename.append_char(ch);
        }
      }
      (void)filename.append_char('_');
    }
    const auto stamp = static_cast<std::uint64_t>(
        now_utc.unix_seconds > 0 ? now_utc.unix_seconds : 1ULL);
    (void)filename.append_unsigned(stamp);
    (void)filename.append(".wav");

    const auto full_path = voice_dir.value().join_single_component(filename.view());
    if (!full_path.has_value()) {
      return foundation::unexpected(full_path.error());
    }

    auto opened_file = api::storage::File::open(
        full_path.value(), api::storage::OpenOptions::write_create_truncate());
    if (!opened_file.has_value()) {
      return foundation::unexpected(opened_file.error());
    }

    const std::uint32_t rec_rate_hz =
        (profile == api::media::RecordingProfile::ArchiveWav44kHz) ? 44'100U : 16'000U;
    const bool use_adpcm = (profile == api::media::RecordingProfile::FieldMemoImaAdpcm16kHz);
    std::size_t initial_hdr_bytes = 0U;
    foundation::Status hdr_st = foundation::Status::ok();
    if (use_adpcm) {
      std::array<std::uint8_t, kImaAdpcmWavHeaderBytes> adpcm_hdr{};
      encode_ima_adpcm_wav_header(rec_rate_hz, 0U, 0U, adpcm_hdr);
      hdr_st = opened_file.value().write_all(adpcm_hdr);
      initial_hdr_bytes = adpcm_hdr.size();
    } else {
      std::array<std::uint8_t, kPcmWavHeaderBytes> pcm_hdr{};
      encode_pcm_wav_header(rec_rate_hz, 0U, pcm_hdr);
      hdr_st = opened_file.value().write_all(pcm_hdr);
      initial_hdr_bytes = pcm_hdr.size();
    }
    if (!hdr_st.is_ok()) {
      (void)opened_file.value().close();
      (void)api::storage::Directory::remove_file(full_path.value());
      return foundation::unexpected(hdr_st);
    }

    recorder_file_ = std::move(opened_file.value());
    recorder_sample_rate_hz_ = rec_rate_hz;
    recorder_data_bytes_written_ = 0U;
    recorder_total_pcm_samples_ = 0U;
    adpcm_block_sample_pos_ = 0U;
    adpcm_pending_lo_nibble_ = 0U;
    adpcm_has_lo_nibble_ = false;
    adpcm_predictor_ = 0;
    adpcm_step_index_ = 0U;
    recorder_status_ = api::media::VoiceRecorderStatus{};
    recorder_status_.state = api::media::VoiceRecorderState::Recording;
    recorder_status_.active_profile = profile;
    recorder_status_.target_sd_path = full_path.value();
    recorder_status_.bytes_committed_on_sd = initial_hdr_bytes;
    return full_path.value();
  }

  // Captures live mono PCM frames from the ES7210 microphone, computes VU peak/RMS metering,
  // encodes Linear PCM WAV or block-framed DVI IMA-ADPCM (`0x0011`) WAV, and streams to SD.
  [[nodiscard]] foundation::Status pump_voice_capture_frames(
      std::span<const std::int16_t> mono_samples,
      std::uint32_t sample_rate_hz) noexcept {
    if (recorder_status_.state != api::media::VoiceRecorderState::Recording ||
        mono_samples.empty() || sample_rate_hz == 0U) {
      return foundation::StatusCode::InvalidState;
    }
    std::int32_t peak = 0;
    std::uint64_t sum_abs = 0ULL;
    for (const std::int16_t s : mono_samples) {
      const std::int32_t mag = (s < 0) ? -static_cast<std::int32_t>(s) : static_cast<std::int32_t>(s);
      if (mag > peak) {
        peak = mag;
      }
      sum_abs += static_cast<std::uint64_t>(mag);
    }
    recorder_status_.vu_peak_permille = static_cast<std::uint16_t>((peak * 1000) / 32768);
    const auto mean_abs = static_cast<std::uint32_t>(sum_abs / mono_samples.size());
    recorder_status_.vu_rms_permille = static_cast<std::uint16_t>((mean_abs * 1000U) / 32768U);
    recorder_status_.clipping_detected = (peak >= 32700);

    if (recorder_file_.is_open()) {
      const bool use_adpcm =
          (recorder_status_.active_profile == api::media::RecordingProfile::FieldMemoImaAdpcm16kHz);
      if (use_adpcm) {
        for (const std::int16_t sample : mono_samples) {
          ++recorder_total_pcm_samples_;
          if (adpcm_block_sample_pos_ == 0U) {
            adpcm_predictor_ = sample;
            foundation::write_little_endian_u16(adpcm_block_buf_.data(),
                                                static_cast<std::uint16_t>(adpcm_predictor_));
            adpcm_block_buf_[2] = adpcm_step_index_;
            adpcm_block_buf_[3] = 0U;
            adpcm_block_sample_pos_ = 1U;
            adpcm_has_lo_nibble_ = false;
            continue;
          }
          const std::uint8_t nib = encode_ima_adpcm_nibble(sample);
          if (!adpcm_has_lo_nibble_) {
            adpcm_pending_lo_nibble_ = nib;
            adpcm_has_lo_nibble_ = true;
          } else {
            const std::size_t byte_idx =
                kImaAdpcmBlockHeaderBytes +
                (static_cast<std::size_t>(adpcm_block_sample_pos_ - 2U) / 2U);
            if (byte_idx < adpcm_block_buf_.size()) {
              adpcm_block_buf_[byte_idx] = static_cast<std::uint8_t>(
                  (adpcm_pending_lo_nibble_ & 0x0FU) | ((nib & 0x0FU) << 4U));
            }
            adpcm_has_lo_nibble_ = false;
          }
          ++adpcm_block_sample_pos_;
          if (adpcm_block_sample_pos_ == kImaAdpcmSamplesPerBlock) {
            const foundation::Status wr_st = recorder_file_.write_all(adpcm_block_buf_);
            if (!wr_st.is_ok()) {
              recorder_status_.last_error = wr_st;
              recorder_status_.state = api::media::VoiceRecorderState::Faulted;
              return wr_st;
            }
            recorder_data_bytes_written_ += kImaAdpcmBlockAlignBytes;
            recorder_status_.bytes_committed_on_sd += kImaAdpcmBlockAlignBytes;
            adpcm_block_sample_pos_ = 0U;
            adpcm_has_lo_nibble_ = false;
          }
        }
      } else {
        std::array<std::uint8_t, 256U> io_chunk{};
        std::size_t idx = 0U;
        while (idx < mono_samples.size()) {
          std::size_t chunk_bytes = 0U;
          while (idx < mono_samples.size() && (chunk_bytes + 2U) <= io_chunk.size()) {
            foundation::write_little_endian_u16(
                io_chunk.data() + chunk_bytes, static_cast<std::uint16_t>(mono_samples[idx++]));
            chunk_bytes += 2U;
            ++recorder_total_pcm_samples_;
          }
          const foundation::Status wr_st =
              recorder_file_.write_all(std::span<const std::uint8_t>{io_chunk.data(), chunk_bytes});
          if (!wr_st.is_ok()) {
            recorder_status_.last_error = wr_st;
            recorder_status_.state = api::media::VoiceRecorderState::Faulted;
            return wr_st;
          }
          recorder_data_bytes_written_ += static_cast<std::uint32_t>(chunk_bytes);
          recorder_status_.bytes_committed_on_sd += chunk_bytes;
        }
      }
    }

    const std::uint64_t chunk_ms =
        (static_cast<std::uint64_t>(mono_samples.size()) * 1000ULL) / sample_rate_hz;
    recorder_status_.elapsed_duration_ms += chunk_ms;
    return foundation::Status::ok();
  }

  void ingest_captured_mic_pcm(std::span<const std::int16_t> mono_samples,
                               std::uint32_t sample_rate_hz) noexcept {
    (void)pump_voice_capture_frames(mono_samples, sample_rate_hz);
  }

  [[nodiscard]] foundation::Expected<api::media::FinalizedVoiceRecording> finalize_voice_recording(
      api::system::UtcTimestamp completed_utc) noexcept {
    if (recorder_status_.state != api::media::VoiceRecorderState::Recording &&
        recorder_status_.state != api::media::VoiceRecorderState::Paused) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    recorder_status_.state = api::media::VoiceRecorderState::Finalizing;

    if (recorder_file_.is_open()) {
      const bool use_adpcm =
          (recorder_status_.active_profile == api::media::RecordingProfile::FieldMemoImaAdpcm16kHz);
      if (use_adpcm && adpcm_block_sample_pos_ > 0U) {
        if (adpcm_has_lo_nibble_) {
          const std::size_t byte_idx =
              kImaAdpcmBlockHeaderBytes +
              (static_cast<std::size_t>(adpcm_block_sample_pos_ - 1U) / 2U);
          if (byte_idx < adpcm_block_buf_.size()) {
            adpcm_block_buf_[byte_idx] = static_cast<std::uint8_t>(adpcm_pending_lo_nibble_ & 0x0FU);
          }
          adpcm_has_lo_nibble_ = false;
          ++adpcm_block_sample_pos_;
        }
        const std::size_t filled_bytes =
            kImaAdpcmBlockHeaderBytes +
            (static_cast<std::size_t>(adpcm_block_sample_pos_ - 1U) / 2U);
        for (std::size_t b = filled_bytes; b < adpcm_block_buf_.size(); ++b) {
          adpcm_block_buf_[b] = 0U;
        }
        const foundation::Status tail_st = recorder_file_.write_all(adpcm_block_buf_);
        adpcm_block_sample_pos_ = 0U;
        if (!tail_st.is_ok()) {
          (void)recorder_file_.close();
          recorder_status_.last_error = tail_st;
          recorder_status_.state = api::media::VoiceRecorderState::Faulted;
          return foundation::unexpected(tail_st);
        }
        recorder_data_bytes_written_ += kImaAdpcmBlockAlignBytes;
        recorder_status_.bytes_committed_on_sd += kImaAdpcmBlockAlignBytes;
      }

      foundation::Status patch_st = foundation::Status::ok();
      if (use_adpcm) {
        std::array<std::uint8_t, kImaAdpcmWavHeaderBytes> final_hdr{};
        encode_ima_adpcm_wav_header(recorder_sample_rate_hz_, recorder_data_bytes_written_,
                                    recorder_total_pcm_samples_, final_hdr);
        patch_st = recorder_file_.write_all_at(0ULL, final_hdr);
      } else {
        std::array<std::uint8_t, kPcmWavHeaderBytes> final_hdr{};
        encode_pcm_wav_header(recorder_sample_rate_hz_, recorder_data_bytes_written_, final_hdr);
        patch_st = recorder_file_.write_all_at(0ULL, final_hdr);
      }
      const foundation::Status sync_st = recorder_file_.sync_all();
      (void)recorder_file_.close();
      if (!patch_st.is_ok()) {
        recorder_status_.last_error = patch_st;
        recorder_status_.state = api::media::VoiceRecorderState::Faulted;
        return foundation::unexpected(patch_st);
      }
      if (!sync_st.is_ok()) {
        recorder_status_.last_error = sync_st;
        recorder_status_.state = api::media::VoiceRecorderState::Faulted;
        return foundation::unexpected(sync_st);
      }
    }

    api::media::FinalizedVoiceRecording receipt{};
    receipt.saved_sd_path = recorder_status_.target_sd_path;
    receipt.profile = recorder_status_.active_profile;
    receipt.codec = api::media::codec_for_recording_profile(recorder_status_.active_profile);
    receipt.total_duration_ms = recorder_status_.elapsed_duration_ms;
    receipt.file_size_bytes = recorder_status_.bytes_committed_on_sd;
    receipt.completed_utc = completed_utc;

    recorder_status_.state = api::media::VoiceRecorderState::Idle;
    return receipt;
  }

  [[nodiscard]] coroutines::Task<foundation::Status> run_service_loop(
      api::ipc::ServiceDirectory& directory,
      api::ipc::EventBusClient& event_bus) noexcept;

 private:
  [[nodiscard]] static constexpr std::int16_t saturate_s16(std::int32_t sample) noexcept {
    if (sample > 32767) {
      return 32767;
    }
    if (sample < -32768) {
      return -32768;
    }
    return static_cast<std::int16_t>(sample);
  }

  [[nodiscard]] static std::int16_t decode_single_pcm_sample(
      const std::uint8_t* sample_ptr, api::media::SampleEncoding encoding) noexcept {
    switch (encoding) {
      case api::media::SampleEncoding::Unsigned8:
        return static_cast<std::int16_t>((static_cast<std::int32_t>(sample_ptr[0]) - 128) << 8);
      case api::media::SampleEncoding::Signed16LittleEndian:
        return static_cast<std::int16_t>(foundation::read_little_endian_u16(sample_ptr));
      case api::media::SampleEncoding::Signed24In32: {
        const std::uint32_t raw_u32 = foundation::read_little_endian_u32(sample_ptr);
        const std::int32_t signed_left = static_cast<std::int32_t>(raw_u32 << 8U);
        return static_cast<std::int16_t>(signed_left >> 16);
      }
    }
    return 0;
  }

  static void decode_pcm_frame_to_s16_stereo(const std::uint8_t* frame_ptr,
                                             const api::media::AudioSampleFormat& format,
                                             std::int16_t& out_left,
                                             std::int16_t& out_right) noexcept {
    const std::uint32_t bps = format.bytes_per_sample();
    out_left = decode_single_pcm_sample(frame_ptr, format.encoding);
    out_right = (format.channel_count >= 2U)
                    ? decode_single_pcm_sample(frame_ptr + bps, format.encoding)
                    : out_left;
  }

  static void encode_pcm_wav_header(std::uint32_t sample_rate_hz,
                                    std::uint32_t data_chunk_bytes,
                                    std::span<std::uint8_t, kPcmWavHeaderBytes> out_hdr) noexcept {
    const std::uint16_t channels = 1U;
    const std::uint16_t bits_per_sample = 16U;
    const std::uint16_t block_align = 2U;
    const std::uint32_t byte_rate = sample_rate_hz * static_cast<std::uint32_t>(block_align);
    const std::uint32_t riff_size = 36U + data_chunk_bytes;

    out_hdr[0] = 'R';
    out_hdr[1] = 'I';
    out_hdr[2] = 'F';
    out_hdr[3] = 'F';
    foundation::write_little_endian_u32(out_hdr.data() + 4U, riff_size);
    out_hdr[8] = 'W';
    out_hdr[9] = 'A';
    out_hdr[10] = 'V';
    out_hdr[11] = 'E';
    out_hdr[12] = 'f';
    out_hdr[13] = 'm';
    out_hdr[14] = 't';
    out_hdr[15] = ' ';
    foundation::write_little_endian_u32(out_hdr.data() + 16U, 16U);
    foundation::write_little_endian_u16(out_hdr.data() + 20U, 0x0001U);  // WAVE_FORMAT_PCM
    foundation::write_little_endian_u16(out_hdr.data() + 22U, channels);
    foundation::write_little_endian_u32(out_hdr.data() + 24U, sample_rate_hz);
    foundation::write_little_endian_u32(out_hdr.data() + 28U, byte_rate);
    foundation::write_little_endian_u16(out_hdr.data() + 32U, block_align);
    foundation::write_little_endian_u16(out_hdr.data() + 34U, bits_per_sample);
    out_hdr[36] = 'd';
    out_hdr[37] = 'a';
    out_hdr[38] = 't';
    out_hdr[39] = 'a';
    foundation::write_little_endian_u32(out_hdr.data() + 40U, data_chunk_bytes);
  }

  // Encodes a spec-compliant Microsoft/DVI IMA-ADPCM WAV (`0x0011`) 60-byte header with a 20-byte
  // `fmt ` chunk (`cbSize=2`, `wSamplesPerBlock=505`) and mandatory `fact` chunk recording exact
  // uncompressed PCM sample count.
  static void encode_ima_adpcm_wav_header(
      std::uint32_t sample_rate_hz,
      std::uint32_t data_chunk_bytes,
      std::uint32_t total_pcm_samples,
      std::span<std::uint8_t, kImaAdpcmWavHeaderBytes> out_hdr) noexcept {
    const std::uint16_t channels = 1U;
    const std::uint16_t bits_per_sample = 4U;
    const std::uint16_t block_align = kImaAdpcmBlockAlignBytes;
    const std::uint32_t avg_bytes_per_sec =
        static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(sample_rate_hz) * block_align) / kImaAdpcmSamplesPerBlock);
    const std::uint32_t riff_size =
        static_cast<std::uint32_t>(kImaAdpcmWavHeaderBytes - 8U) + data_chunk_bytes;

    out_hdr[0] = 'R';
    out_hdr[1] = 'I';
    out_hdr[2] = 'F';
    out_hdr[3] = 'F';
    foundation::write_little_endian_u32(out_hdr.data() + 4U, riff_size);
    out_hdr[8] = 'W';
    out_hdr[9] = 'A';
    out_hdr[10] = 'V';
    out_hdr[11] = 'E';
    out_hdr[12] = 'f';
    out_hdr[13] = 'm';
    out_hdr[14] = 't';
    out_hdr[15] = ' ';
    foundation::write_little_endian_u32(out_hdr.data() + 16U, 20U);
    foundation::write_little_endian_u16(out_hdr.data() + 20U, 0x0011U);  // WAVE_FORMAT_DVI_ADPCM
    foundation::write_little_endian_u16(out_hdr.data() + 22U, channels);
    foundation::write_little_endian_u32(out_hdr.data() + 24U, sample_rate_hz);
    foundation::write_little_endian_u32(out_hdr.data() + 28U, avg_bytes_per_sec);
    foundation::write_little_endian_u16(out_hdr.data() + 32U, block_align);
    foundation::write_little_endian_u16(out_hdr.data() + 34U, bits_per_sample);
    foundation::write_little_endian_u16(out_hdr.data() + 36U, 2U);  // cbSize
    foundation::write_little_endian_u16(out_hdr.data() + 38U, kImaAdpcmSamplesPerBlock);
    out_hdr[40] = 'f';
    out_hdr[41] = 'a';
    out_hdr[42] = 'c';
    out_hdr[43] = 't';
    foundation::write_little_endian_u32(out_hdr.data() + 44U, 4U);
    foundation::write_little_endian_u32(out_hdr.data() + 48U, total_pcm_samples);
    out_hdr[52] = 'd';
    out_hdr[53] = 'a';
    out_hdr[54] = 't';
    out_hdr[55] = 'a';
    foundation::write_little_endian_u32(out_hdr.data() + 56U, data_chunk_bytes);
  }

  [[nodiscard]] std::uint8_t encode_ima_adpcm_nibble(std::int16_t sample) noexcept {
    static constexpr std::array<std::int16_t, 89U> kStepTable = {
        7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,
        25,    28,    31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,
        88,    97,    107,   118,   130,   143,   157,   173,   190,   209,   230,   253,   279,
        307,   337,   371,   408,   449,   494,   544,   598,   658,   724,   796,   876,   963,
        1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,  2272,  2499,  2749,  3024,  3327,
        3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,  9493,  10442, 11487,
        12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
    static constexpr std::array<std::int8_t, 16U> kIndexTable = {
        -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

    const std::int32_t step = kStepTable[static_cast<std::size_t>(adpcm_step_index_)];
    std::int32_t diff = static_cast<std::int32_t>(sample) - adpcm_predictor_;
    std::uint8_t nibble = 0U;
    if (diff < 0) {
      nibble = 8U;
      diff = -diff;
    }
    std::int32_t vpdiff = step >> 3;
    if (diff >= step) {
      nibble |= 4U;
      diff -= step;
      vpdiff += step;
    }
    if (diff >= (step >> 1)) {
      nibble |= 2U;
      diff -= (step >> 1);
      vpdiff += (step >> 1);
    }
    if (diff >= (step >> 2)) {
      nibble |= 1U;
      vpdiff += (step >> 2);
    }
    adpcm_predictor_ = saturate_s16(adpcm_predictor_ + ((nibble & 8U) != 0U ? -vpdiff : vpdiff));
    std::int32_t next_idx = static_cast<std::int32_t>(adpcm_step_index_) + kIndexTable[nibble];
    if (next_idx < 0) {
      next_idx = 0;
    } else if (next_idx > 88) {
      next_idx = 88;
    }
    adpcm_step_index_ = static_cast<std::uint8_t>(next_idx);
    return nibble;
  }

  static constexpr std::array<std::int16_t, 64U> kSineLut64 = {
      0,      1176,   2341,   3484,   4592,   5657,   6667,   7613,   8485,   9276,   9978,
      10584,  11087,  11483,  11769,  11942,  12000,  11942,  11769,  11483,  11087,  10584,
      9978,   9276,   8485,   7613,   6667,   5657,   4592,   3484,   2341,   1176,   0,
      -1176,  -2341,  -3484,  -4592,  -5657,  -6667,  -7613,  -8485,  -9276,  -9978,  -10584,
      -11087, -11483, -11769, -11942, -12000, -11942, -11769, -11483, -11087, -10584, -9978,
      -9276,  -8485,  -7613,  -6667,  -5657,  -4592,  -3484,  -2341,  -1176};

  // 64-entry full-period integer sine LUT (`round(12000 * sin(2*pi*i/64))`) with linear phase
  // interpolation for zero-float `PureSine` and `BellHarmonic` tone synthesis.
  [[nodiscard]] static constexpr std::int32_t sample_sine_lut_q16(
      std::uint32_t phase_q16) noexcept {
    const std::uint32_t wrapped = phase_q16 & 0xFFFFU;
    const std::size_t idx0 = static_cast<std::size_t>(wrapped >> 10U) & 63U;
    const std::size_t idx1 = (idx0 + 1U) & 63U;
    const std::int32_t frac = static_cast<std::int32_t>(wrapped & 0x3FFU);
    const std::int32_t y0 = kSineLut64[idx0];
    const std::int32_t y1 = kSineLut64[idx1];
    return y0 + (((y1 - y0) * frac) >> 10);
  }

  [[nodiscard]] static constexpr std::int32_t synthesize_waveform_sample(
      api::media::ToneWaveform waveform, std::uint32_t phase_q16,
      std::uint32_t elapsed_frames, std::uint32_t total_frames) noexcept {
    const std::uint32_t wrapped = phase_q16 & 0xFFFFU;
    switch (waveform) {
      case api::media::ToneWaveform::PureSine:
        return sample_sine_lut_q16(wrapped);
      case api::media::ToneWaveform::SoftTriangle: {
        // 0..16383 -> 0..+12000, 16384..49151 -> +12000..-12000, 49152..65535 -> -12000..0
        if (wrapped < 16384U) {
          return static_cast<std::int32_t>((wrapped * 12000U) >> 14U);
        }
        if (wrapped < 49152U) {
          return 12000 - static_cast<std::int32_t>(((wrapped - 16384U) * 24000U) >> 15U);
        }
        return -12000 + static_cast<std::int32_t>(((wrapped - 49152U) * 12000U) >> 14U);
      }
      case api::media::ToneWaveform::CommunicatorSquare:
        return ((wrapped & 0x8000U) != 0U) ? 12000 : -12000;
      case api::media::ToneWaveform::BellHarmonic: {
        const std::int32_t fundamental = sample_sine_lut_q16(wrapped);
        const std::int32_t overtone2 = sample_sine_lut_q16((wrapped * 2U) & 0xFFFFU);
        const std::int32_t overtone3 = sample_sine_lut_q16((wrapped * 3U) & 0xFFFFU);
        const std::int32_t raw_bell = (fundamental * 5 + overtone2 * 3 + overtone3 * 2) / 10;
        if (total_frames == 0U) {
          return raw_bell;
        }
        const std::uint32_t remain =
            (elapsed_frames < total_frames) ? (total_frames - elapsed_frames) : 0U;
        const std::int32_t decay_permille =
            static_cast<std::int32_t>((static_cast<std::uint64_t>(remain) * 1000ULL) / total_frames);
        return (raw_bell * decay_permille) / 1000;
      }
    }
    return 0;
  }

  [[nodiscard]] static api::media::AudioSharedRingControl* ring_control_for(
      RegisteredPcmStreamSlot& slot) noexcept {
    if (!slot.mapped_ring.is_writable() ||
        slot.mapped_ring.size_bytes() <= sizeof(api::media::AudioSharedRingControl)) {
      return nullptr;
    }
    auto* hdr =
        reinterpret_cast<api::media::AudioSharedRingControl*>(slot.mapped_ring.bytes().data());
    return (hdr->magic == api::media::AudioSharedRingControl::kMagic) ? hdr : nullptr;
  }

  static void release_stream_slot(RegisteredPcmStreamSlot& slot) noexcept {
    (void)slot.mapped_ring.unmap();
    (void)slot.ring_vmo.release_handle().reset();
    (void)slot.space_ready_bell.release_handle().reset();
    slot = RegisteredPcmStreamSlot{};
  }

  void persist_active_track_bookmark_if_needed(bool finished_track) noexcept {
    if (player_snapshot_.active_file_path.empty()) {
      return;
    }
    if (finished_track || player_snapshot_.position_ms >= 3000ULL) {
      (void)api::media::MediaBookmarkStore::save_bookmark(
          player_snapshot_.active_file_path, player_snapshot_.position_ms,
          player_snapshot_.duration_ms, player_snapshot_.playback_speed, finished_track);
    }
  }

  void sync_queue_counters() noexcept {
    player_snapshot_.queue_count = static_cast<std::uint16_t>(playlist_.size());
    player_snapshot_.queue_index = static_cast<std::uint16_t>(playlist_.current_index());
    player_snapshot_.repeat_mode = playlist_.repeat_mode();
    player_snapshot_.shuffle_mode = playlist_.shuffle_mode();
  }

  [[nodiscard]] static api::media::AudioCodecKind infer_codec_from_extension(
      std::string_view ext) noexcept {
    if (ext == ".mp3" || ext == ".MP3") {
      return api::media::AudioCodecKind::Mp3;
    }
    if (ext == ".opus" || ext == ".ogg") {
      return api::media::AudioCodecKind::OpusVoice;
    }
    if (ext == ".wav" || ext == ".WAV") {
      return api::media::AudioCodecKind::PcmWav;
    }
    return api::media::AudioCodecKind::Unknown;
  }

  [[nodiscard]] static api::media::BeepPattern build_preset_chime_pattern(
      api::media::AlertChimeKind kind) noexcept {
    api::media::BeepPattern pat{};
    switch (kind) {
      case api::media::AlertChimeKind::QwertyKeyClick:
        (void)pat.add_step(api::media::ToneStep::note(
            1800U, 3U, 400U, api::media::ToneWaveform::CommunicatorSquare));
        break;
      case api::media::AlertChimeKind::TrackballStepTick:
        (void)pat.add_step(
            api::media::ToneStep::note(1400U, 2U, 300U, api::media::ToneWaveform::SoftTriangle));
        break;
      case api::media::AlertChimeKind::LoRaDirectMessage:
        (void)pat.add_step(api::media::ToneStep::note(
            1046U, 65U, 850U, api::media::ToneWaveform::CommunicatorSquare));
        (void)pat.add_step(api::media::ToneStep::rest(35U));
        (void)pat.add_step(api::media::ToneStep::note(
            1318U, 90U, 900U, api::media::ToneWaveform::CommunicatorSquare));
        break;
      case api::media::AlertChimeKind::TelegramMessage:
        (void)pat.add_step(
            api::media::ToneStep::note(880U, 55U, 800U, api::media::ToneWaveform::BellHarmonic));
        (void)pat.add_step(
            api::media::ToneStep::note(1174U, 75U, 800U, api::media::ToneWaveform::BellHarmonic));
        break;
      case api::media::AlertChimeKind::BatteryLowWarning:
        (void)pat.add_step(api::media::ToneStep::note(
            520U, 110U, 950U, api::media::ToneWaveform::CommunicatorSquare));
        (void)pat.add_step(api::media::ToneStep::rest(50U));
        (void)pat.add_step(api::media::ToneStep::note(
            440U, 140U, 950U, api::media::ToneWaveform::CommunicatorSquare));
        break;
      default:
        (void)pat.add_step(
            api::media::ToneStep::note(784U, 60U, 750U, api::media::ToneWaveform::SoftTriangle));
        break;
    }
    return pat;
  }

  void overlay_active_tone_steps(std::span<std::int16_t> stereo_out,
                                 std::size_t frame_count) noexcept {
    const auto steps = tone_sequencer_.pattern.steps();
    for (std::size_t f = 0U; f < frame_count; ++f) {
      if (tone_sequencer_.step_index >= steps.size()) {
        tone_sequencer_.playing = false;
        break;
      }
      const api::media::ToneStep& step = steps[tone_sequencer_.step_index];
      const std::uint32_t step_total_frames =
          (static_cast<std::uint32_t>(step.duration_ms) * kMixerOutputSampleRateHz) / 1000U;

      if (step.frequency_hz > 0U) {
        const std::uint16_t eff_gain = api::media::AlertToneClient::compute_profile_gain_permille(
            sound_profile_, step.gain_permille, tone_sequencer_.is_haptic_key_click,
            tone_sequencer_.is_radio_arrival_chime);
        const std::uint32_t phase_inc =
            (static_cast<std::uint32_t>(step.frequency_hz) * 65536U) / kMixerOutputSampleRateHz;
        tone_sequencer_.phase_accumulator_q16 =
            (tone_sequencer_.phase_accumulator_q16 + phase_inc) & 0xFFFFU;
        const std::int32_t wave_amp = synthesize_waveform_sample(
            step.waveform, tone_sequencer_.phase_accumulator_q16,
            tone_sequencer_.step_elapsed_frames, step_total_frames);
        const std::int32_t tone_sample =
            (wave_amp * static_cast<std::int32_t>(eff_gain)) / 1000;

        stereo_out[f * 2U] =
            saturate_s16(static_cast<std::int32_t>(stereo_out[f * 2U]) + tone_sample);
        stereo_out[(f * 2U) + 1U] =
            saturate_s16(static_cast<std::int32_t>(stereo_out[(f * 2U) + 1U]) + tone_sample);
      }

      ++tone_sequencer_.step_elapsed_frames;
      if (tone_sequencer_.step_elapsed_frames >= step_total_frames) {
        ++tone_sequencer_.step_index;
        tone_sequencer_.step_elapsed_frames = 0U;
      }
    }
  }

  coroutines::CoroutineFramePool<128U, 32U, 256U, 16U, 512U, 8U> frame_pool_{};
  api::system::EventLoop event_loop_;

  std::array<RegisteredPcmStreamSlot, kMaxClientStreams> streams_{};
  std::uint32_t next_stream_id_{1U};

  api::media::PlaylistQueue playlist_{};
  api::media::MediaPlayerSnapshot player_snapshot_{};
  api::media::VoiceRecorderStatus recorder_status_{};
  foundation::StaticString<95U> voice_dir_override_{};
  api::storage::File recorder_file_{};
  std::uint32_t recorder_sample_rate_hz_{16'000U};
  std::uint32_t recorder_data_bytes_written_{0U};
  std::uint32_t recorder_total_pcm_samples_{0U};
  std::array<std::uint8_t, kImaAdpcmBlockAlignBytes> adpcm_block_buf_{};
  std::uint16_t adpcm_block_sample_pos_{0U};
  std::uint8_t adpcm_pending_lo_nibble_{0U};
  bool adpcm_has_lo_nibble_{false};
  std::int16_t adpcm_predictor_{0};
  std::uint8_t adpcm_step_index_{0U};
  api::media::SoundProfileMode sound_profile_{api::media::SoundProfileMode::Normal};
  bool key_clicks_enabled_{true};
  ActiveToneSequencer tone_sequencer_{};
};

}  // namespace gbx::environment::audio_mixer_service
