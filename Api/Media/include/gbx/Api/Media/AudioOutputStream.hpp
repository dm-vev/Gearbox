/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMedia
 * File:   AudioOutputStream.hpp
 *
 * Layer 2 audio streaming, codecs, playback, and alert-tone API header for audio output stream.
 * Primary types: AudioOutputStreamIdTag, AudioStreamRole, AudioSharedRingControl, AudioOutputStreamConfig.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>

#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Media/AudioSampleFormat.hpp"
#include "gbx/Api/System/Event.hpp"
#include "gbx/Api/System/MemoryMappedRegion.hpp"
#include "gbx/Api/System/SharedMemory.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::media {

struct AudioOutputStreamIdTag {};
using AudioOutputStreamId = foundation::StrongId<AudioOutputStreamIdTag, std::uint32_t>;

enum class AudioStreamRole : std::uint8_t {
  MusicMedia = 0,
  PodcastSpokenWord = 1,
  RetroEmulatorLowLatency = 2,
  RealtimeSynthesizer = 3,
  AlertNotification = 4,
};

// Shared-memory lock-free SPSC control block placed at offset 0 of an AudioOutputStream VMO.
// PCM frame ring payload immediately follows at byte offset `sizeof(AudioSharedRingControl)` (128 B).
//
// Race-free SPSC wakeup protocol (`consumer_sleeping` + `seq_cst` memory fence):
//   - Consumer (mixer) arms sleep BEFORE blocking: calls `consumer_arm_sleep()` which stores
//     `consumer_sleeping = 1` followed by `atomic_thread_fence(memory_order_seq_cst)`, then
//     re-checks `producer_write_frames != consumer_read_frames`.
//   - Producer (`write_frames`) publishes `producer_write_frames` (`memory_order_release`), issues
//     `atomic_thread_fence(memory_order_seq_cst)`, and signals `wakeup_bell_` whenever
//     `consumer_sleeping` was non-zero (or `consumer_read_frames` caught up to `w_pos`).
struct alignas(64) AudioSharedRingControl {
  static constexpr std::uint32_t kMagic = 0x47424155U;  // "GBAU"

  std::uint32_t magic{kMagic};
  std::uint32_t capacity_frames{0U};
  std::uint32_t bytes_per_frame{0U};
  std::uint32_t sample_rate_hz{0U};
  std::atomic<std::uint32_t> low_watermark_frames{0U};
  std::atomic<std::uint32_t> gain_permille{1000U};
  std::atomic<std::uint32_t> paused_flag{0U};
  std::atomic<std::uint32_t> hardware_dma_latency_frames{0U};

  alignas(64) std::atomic<std::uint64_t> producer_write_frames{0ULL};
  std::atomic<std::uint64_t> consumer_read_frames{0ULL};  // Strictly consumer-owned (never written by producer)
  std::atomic<std::uint32_t> underrun_count{0U};
  std::atomic<std::uint32_t> consumer_sleeping{0U};
  std::atomic<std::uint32_t> producer_waiting_drain{0U};
  std::atomic<std::uint32_t> flush_epoch{0U};
  std::atomic<std::uint64_t> flush_target_frames{0ULL};   // Producer-requested consumer catch-up target

  void consumer_arm_sleep() noexcept {
    consumer_sleeping.store(1U, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_seq_cst);
  }

  void consumer_disarm_sleep() noexcept {
    consumer_sleeping.store(0U, std::memory_order_relaxed);
  }
};

static_assert(sizeof(AudioSharedRingControl) == 128U);

// Fluent builder configuring a low-latency shared-memory PCM playback stream.
class AudioOutputStreamConfig {
 public:
  static constexpr std::uint32_t kMinRingFrames = 128U;
  static constexpr std::uint32_t kMaxRingFrames = 32'768U;
  static constexpr std::uint16_t kMaxGainPermille = 1500U;

  constexpr AudioOutputStreamConfig() noexcept = default;

  [[nodiscard]] static constexpr AudioOutputStreamConfig for_retro_emulator_60fps(
      AudioSampleFormat format = AudioSampleFormat::retro_emulator_stereo(32'768U)) noexcept {
    AudioOutputStreamConfig cfg{};
    cfg.format_ = format;
    cfg.role_ = AudioStreamRole::RetroEmulatorLowLatency;
    cfg.ring_capacity_frames_ = 1024U;
    cfg.low_watermark_frames_ = 512U;
    return cfg;
  }

  [[nodiscard]] static constexpr AudioOutputStreamConfig for_music_playback(
      AudioSampleFormat format = AudioSampleFormat::cd_stereo_s16()) noexcept {
    AudioOutputStreamConfig cfg{};
    cfg.format_ = format;
    cfg.role_ = AudioStreamRole::MusicMedia;
    cfg.ring_capacity_frames_ = 4096U;
    cfg.low_watermark_frames_ = 2048U;
    return cfg;
  }

  constexpr AudioOutputStreamConfig& set_format(AudioSampleFormat sample_format) noexcept {
    format_ = sample_format;
    return *this;
  }

  constexpr AudioOutputStreamConfig& set_role(AudioStreamRole stream_role) noexcept {
    role_ = stream_role;
    return *this;
  }

  constexpr AudioOutputStreamConfig& set_ring_capacity_frames(std::uint32_t frames_pow2) noexcept {
    ring_capacity_frames_ = frames_pow2;
    return *this;
  }

  constexpr AudioOutputStreamConfig& set_low_watermark_frames(
      std::uint32_t watermark_frames) noexcept {
    low_watermark_frames_ = watermark_frames;
    return *this;
  }

  constexpr AudioOutputStreamConfig& set_initial_gain_permille(
      std::uint16_t gain_permille) noexcept {
    initial_gain_permille_ = gain_permille;
    return *this;
  }

  [[nodiscard]] constexpr const AudioSampleFormat& format() const noexcept { return format_; }
  [[nodiscard]] constexpr AudioStreamRole role() const noexcept { return role_; }
  [[nodiscard]] constexpr std::uint32_t ring_capacity_frames() const noexcept {
    return ring_capacity_frames_;
  }
  [[nodiscard]] constexpr std::uint32_t low_watermark_frames() const noexcept {
    return low_watermark_frames_;
  }
  [[nodiscard]] constexpr std::uint16_t initial_gain_permille() const noexcept {
    return initial_gain_permille_;
  }

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    const foundation::Status fmt_st = format_.validate();
    if (!fmt_st.is_ok()) {
      return fmt_st;
    }
    if (ring_capacity_frames_ < kMinRingFrames || ring_capacity_frames_ > kMaxRingFrames ||
        !foundation::is_power_of_two(ring_capacity_frames_)) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (low_watermark_frames_ == 0U || low_watermark_frames_ >= ring_capacity_frames_) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (initial_gain_permille_ > kMaxGainPermille) {
      return foundation::StatusCode::OutOfRange;
    }
    return foundation::Status::ok();
  }

 private:
  AudioSampleFormat format_{AudioSampleFormat::cd_stereo_s16()};
  AudioStreamRole role_{AudioStreamRole::MusicMedia};
  std::uint32_t ring_capacity_frames_{2048U};
  std::uint32_t low_watermark_frames_{1024U};
  std::uint16_t initial_gain_permille_{1000U};
};

struct AudioOutputStreamStats {
  AudioOutputStreamId stream_id{};
  std::uint64_t total_frames_written{0ULL};
  std::uint64_t total_frames_consumed{0ULL};
  std::uint32_t queued_frames{0U};
  std::uint32_t free_frames{0U};
  std::uint32_t underrun_count{0U};
  std::uint32_t flush_epoch{0U};
  std::uint16_t gain_permille{1000U};
  foundation::Duration buffered_latency{};
};

// Move-only RAII low-latency shared-memory PCM output stream connected to the Environment
// `AudioMixerService` (zero per-frame IPC copies for 60 FPS Game Boy / NES emulators and synths).
class AudioOutputStream {
 public:
  static constexpr std::uint16_t kPulseCodeFlushStream = 0x0201U;
  static constexpr ipc::MethodOrdinal kMethodDrainHardwareFifo{0x0010U};

  AudioOutputStream() noexcept = default;

  AudioOutputStream(AudioOutputStreamId id, AudioSampleFormat sample_format,
                    ipc::RpcClient control_rpc, system::SharedMemory ring_vmo,
                    system::MemoryMappedRegion mapped_ring,
                    system::EventPairEndpoint space_wakeup_bell) noexcept
      : stream_id_(id),
        format_(sample_format),
        control_rpc_(std::move(control_rpc)),
        ring_vmo_(std::move(ring_vmo)),
        mapped_ring_(std::move(mapped_ring)),
        wakeup_bell_(std::move(space_wakeup_bell)) {}

  AudioOutputStream(const AudioOutputStream&) = delete;
  AudioOutputStream& operator=(const AudioOutputStream&) = delete;
  AudioOutputStream(AudioOutputStream&&) noexcept = default;
  AudioOutputStream& operator=(AudioOutputStream&&) noexcept = default;
  ~AudioOutputStream() noexcept = default;

  [[nodiscard]] static foundation::Expected<AudioOutputStream> open(
      const AudioOutputStreamConfig& config,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Non-blocking WaitSet-backed coroutine negotiating and mapping an SPSC audio stream VMO.
  [[nodiscard]] static coroutines::Task<foundation::Expected<AudioOutputStream>> async_open(
      AudioOutputStreamConfig config,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] bool is_open() const noexcept {
    return stream_id_.is_valid() && mapped_ring_.is_writable() &&
           mapped_ring_.size_bytes() > sizeof(AudioSharedRingControl);
  }
  [[nodiscard]] explicit operator bool() const noexcept { return is_open(); }

  [[nodiscard]] AudioOutputStreamId id() const noexcept { return stream_id_; }
  [[nodiscard]] const AudioSampleFormat& format() const noexcept { return format_; }
  [[nodiscard]] system::BorrowedHandle space_ready_handle() const noexcept {
    return wakeup_bell_.handle();
  }

  [[nodiscard]] std::size_t available_write_frames() const noexcept {
    const AudioSharedRingControl* hdr = ring_header();
    if (hdr == nullptr) {
      return 0U;
    }
    const std::uint64_t written = hdr->producer_write_frames.load(std::memory_order_relaxed);
    const std::uint64_t consumed = hdr->consumer_read_frames.load(std::memory_order_acquire);
    const std::uint64_t occupied = (written >= consumed) ? (written - consumed) : 0ULL;
    return (occupied < hdr->capacity_frames)
               ? static_cast<std::size_t>(hdr->capacity_frames - occupied)
               : 0U;
  }

  [[nodiscard]] std::size_t queued_frames() const noexcept {
    const AudioSharedRingControl* hdr = ring_header();
    if (hdr == nullptr) {
      return 0U;
    }
    const std::uint64_t written = hdr->producer_write_frames.load(std::memory_order_relaxed);
    const std::uint64_t consumed = hdr->consumer_read_frames.load(std::memory_order_acquire);
    const std::uint64_t flush_target = hdr->flush_target_frames.load(std::memory_order_acquire);
    const std::uint64_t clamped_flush = (flush_target <= written) ? flush_target : written;
    const std::uint64_t effective_read = (clamped_flush > consumed) ? clamped_flush : consumed;
    return (written >= effective_read) ? static_cast<std::size_t>(written - effective_read) : 0U;
  }

  [[nodiscard]] foundation::Duration buffered_latency() const noexcept {
    const AudioSharedRingControl* hdr = ring_header();
    if (hdr == nullptr) {
      return foundation::Duration::zero();
    }
    const std::uint64_t ring_frames = queued_frames();
    const std::uint64_t dma_frames =
        hdr->hardware_dma_latency_frames.load(std::memory_order_relaxed);
    return format_.duration_for_frames(ring_frames + dma_frames);
  }

  // Lock-free zero-syscall write into the mapped SPSC PCM ring buffer with Dekker `seq_cst`
  // wakeup fencing against `AudioSharedRingControl::consumer_sleeping`.
  // Returns the number of complete audio frames enqueued (or `StatusCode::WouldBlock` if full).
  [[nodiscard]] foundation::Expected<std::size_t> write_frames(
      std::span<const std::uint8_t> pcm_frame_bytes) noexcept {
    if (!is_open()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    const std::uint32_t frame_bytes = format_.bytes_per_frame();
    if (frame_bytes == 0U || (pcm_frame_bytes.size() % frame_bytes) != 0U) {
      return foundation::unexpected(make_media_error(MediaError::FrameAlignmentViolation));
    }
    const std::size_t requested_frames = pcm_frame_bytes.size() / frame_bytes;
    if (requested_frames == 0U) {
      return std::size_t{0U};
    }

    AudioSharedRingControl* hdr = ring_header_mut();
    if (hdr == nullptr || hdr->capacity_frames == 0U ||
        !foundation::is_power_of_two(hdr->capacity_frames)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }

    const std::uint64_t w_pos = hdr->producer_write_frames.load(std::memory_order_relaxed);
    const std::uint64_t r_pos = hdr->consumer_read_frames.load(std::memory_order_acquire);
    const std::uint64_t occupied = (w_pos >= r_pos) ? (w_pos - r_pos) : 0ULL;
    if (occupied >= hdr->capacity_frames) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::WouldBlock});
    }

    const std::size_t free_frames = static_cast<std::size_t>(hdr->capacity_frames - occupied);
    const std::size_t to_write =
        (requested_frames < free_frames) ? requested_frames : free_frames;

    std::uint8_t* ring_data = mapped_ring_.bytes().data() + sizeof(AudioSharedRingControl);
    const std::size_t mask = static_cast<std::size_t>(hdr->capacity_frames) - 1U;
    const std::size_t start_slot = static_cast<std::size_t>(w_pos) & mask;
    const std::size_t first_chunk_frames =
        ((hdr->capacity_frames - start_slot) < to_write) ? (hdr->capacity_frames - start_slot)
                                                         : to_write;
    const std::size_t first_bytes = first_chunk_frames * frame_bytes;
    std::memcpy(ring_data + (start_slot * frame_bytes), pcm_frame_bytes.data(), first_bytes);

    const std::size_t second_chunk_frames = to_write - first_chunk_frames;
    if (second_chunk_frames > 0U) {
      std::memcpy(ring_data, pcm_frame_bytes.data() + first_bytes,
                  second_chunk_frames * frame_bytes);
    }

    hdr->producer_write_frames.store(w_pos + to_write, std::memory_order_release);
    std::atomic_thread_fence(std::memory_order_seq_cst);

    const bool mixer_was_sleeping =
        (hdr->consumer_sleeping.exchange(0U, std::memory_order_acq_rel) != 0U);
    const std::uint64_t post_store_r_pos =
        hdr->consumer_read_frames.load(std::memory_order_acquire);
    if ((mixer_was_sleeping || post_store_r_pos == w_pos) && wakeup_bell_.is_valid()) {
      (void)wakeup_bell_.signal_peer();
    }
    return to_write;
  }

  // Immediately marks all currently queued frames for discard by publishing `flush_target_frames`
  // and bumping `flush_epoch` WITHOUT mutating consumer-owned `consumer_read_frames`, then notifies
  // `AudioMixerService` to advance its read cursor and clear resampler history.
  // Essential for 60 FPS Game Boy / NES emulators on ROM reset, save-state load, or fast-forward.
  [[nodiscard]] foundation::Status clear_queued_frames() noexcept {
    if (!is_open()) {
      return foundation::StatusCode::InvalidHandle;
    }
    AudioSharedRingControl* hdr = ring_header_mut();
    if (hdr == nullptr) {
      return foundation::StatusCode::InvalidState;
    }
    const std::uint64_t current_write = hdr->producer_write_frames.load(std::memory_order_relaxed);
    hdr->flush_target_frames.store(current_write, std::memory_order_release);
    hdr->flush_epoch.fetch_add(1U, std::memory_order_acq_rel);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (wakeup_bell_.is_valid()) {
      (void)wakeup_bell_.signal_peer();
    }
    if (control_rpc_.is_connected()) {
      (void)control_rpc_.send_user_pulse(kPulseCodeFlushStream, stream_id_.raw());
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status flush() noexcept { return clear_queued_frames(); }

  // C++20 coroutine awaiting at least `min_free_frames` of space in the shared PCM ring buffer.
  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_wait_space(
      std::size_t min_free_frames = 1U,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_open()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    const AudioSharedRingControl* hdr = ring_header();
    if (hdr == nullptr || min_free_frames > hdr->capacity_frames) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }

    for (;;) {
      const std::size_t free_now = available_write_frames();
      if (free_now >= min_free_frames) {
        co_return free_now;
      }
      (void)wakeup_bell_.clear_local();
      const std::size_t recheck = available_write_frames();
      if (recheck >= min_free_frames) {
        co_return recheck;
      }
      const auto sig = co_await wakeup_bell_.async_wait(
          system::SignalMask{system::WaitSignal::Signaled} |
              system::SignalMask{system::WaitSignal::PeerClosed},
          deadline, executor);
      if (!sig.has_value()) {
        co_return foundation::unexpected(sig.error());
      }
      if (sig.value().has(system::WaitSignal::PeerClosed)) {
        co_return foundation::unexpected(foundation::Status{foundation::StatusCode::PeerClosed});
      }
    }
  }

  [[nodiscard]] foundation::Status set_stream_gain_permille(
      std::uint16_t gain_permille) noexcept {
    if (!is_open()) {
      return foundation::StatusCode::InvalidHandle;
    }
    if (gain_permille > AudioOutputStreamConfig::kMaxGainPermille) {
      return foundation::StatusCode::OutOfRange;
    }
    AudioSharedRingControl* hdr = ring_header_mut();
    if (hdr == nullptr) {
      return foundation::StatusCode::InvalidState;
    }
    hdr->gain_permille.store(gain_permille, std::memory_order_release);
    return foundation::Status::ok();
  }

  [[nodiscard]] std::uint16_t stream_gain_permille() const noexcept {
    const AudioSharedRingControl* hdr = ring_header();
    return hdr != nullptr
               ? static_cast<std::uint16_t>(hdr->gain_permille.load(std::memory_order_acquire))
               : 0U;
  }

  [[nodiscard]] foundation::Status set_paused(bool paused) noexcept;

  // Blocks until the mixer drains all queued frames in the ring buffer and I2S DMA FIFO.
  [[nodiscard]] foundation::Status drain(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Non-blocking WaitSet-driven C++20 coroutine awaiting SPSC ring drain (`wakeup_bell_.async_wait`)
  // followed by hardware I2S DMA tail completion (`control_rpc_.async_call_vectored`) without
  // blocking the caller's `EventLoop` / `IAsyncExecutor`.
  [[nodiscard]] coroutines::Task<foundation::Status> async_drain(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (!is_open()) {
      co_return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    AudioSharedRingControl* hdr = ring_header_mut();
    if (hdr == nullptr) {
      co_return foundation::Status{foundation::StatusCode::InvalidState};
    }

    while (queued_frames() > 0U) {
      if (!wakeup_bell_.is_valid()) {
        break;
      }
      hdr->producer_waiting_drain.store(1U, std::memory_order_relaxed);
      std::atomic_thread_fence(std::memory_order_seq_cst);
      (void)wakeup_bell_.clear_local();
      if (queued_frames() == 0U) {
        hdr->producer_waiting_drain.store(0U, std::memory_order_release);
        break;
      }
      const auto sig = co_await wakeup_bell_.async_wait(
          system::SignalMask{system::WaitSignal::Signaled} |
              system::SignalMask{system::WaitSignal::PeerClosed},
          deadline, executor);
      hdr->producer_waiting_drain.store(0U, std::memory_order_release);
      if (!sig.has_value()) {
        co_return sig.error();
      }
      if (sig.value().has(system::WaitSignal::PeerClosed)) {
        co_return foundation::Status{foundation::StatusCode::PeerClosed};
      }
    }

    if (control_rpc_.is_connected()) {
      const auto rpc_res = co_await control_rpc_.async_call_vectored(
          kMethodDrainHardwareFifo, {}, {}, {}, {}, deadline, executor);
      if (!rpc_res.has_value()) {
        co_return rpc_res.error();
      }
    }
    co_return foundation::Status::ok();
  }

  [[nodiscard]] AudioOutputStreamStats snapshot_stats() const noexcept {
    AudioOutputStreamStats stats{};
    stats.stream_id = stream_id_;
    const AudioSharedRingControl* hdr = ring_header();
    if (hdr != nullptr) {
      stats.total_frames_written = hdr->producer_write_frames.load(std::memory_order_relaxed);
      stats.total_frames_consumed = hdr->consumer_read_frames.load(std::memory_order_acquire);
      stats.queued_frames = static_cast<std::uint32_t>(queued_frames());
      stats.free_frames = static_cast<std::uint32_t>(available_write_frames());
      stats.underrun_count = hdr->underrun_count.load(std::memory_order_relaxed);
      stats.flush_epoch = hdr->flush_epoch.load(std::memory_order_acquire);
      stats.gain_permille =
          static_cast<std::uint16_t>(hdr->gain_permille.load(std::memory_order_relaxed));
      stats.buffered_latency = buffered_latency();
    }
    return stats;
  }

  foundation::Status close() noexcept {
    stream_id_ = AudioOutputStreamId::invalid();
    (void)mapped_ring_.unmap();
    (void)ring_vmo_.release_handle().reset();
    (void)wakeup_bell_.release_handle().reset();
    return control_rpc_.release_handle().reset();
  }

 private:
  [[nodiscard]] const AudioSharedRingControl* ring_header() const noexcept {
    if (!mapped_ring_.is_readable() ||
        mapped_ring_.size_bytes() <= sizeof(AudioSharedRingControl)) {
      return nullptr;
    }
    const auto* ptr =
        reinterpret_cast<const AudioSharedRingControl*>(mapped_ring_.const_bytes().data());
    return (ptr->magic == AudioSharedRingControl::kMagic) ? ptr : nullptr;
  }

  [[nodiscard]] AudioSharedRingControl* ring_header_mut() noexcept {
    if (!mapped_ring_.is_writable() ||
        mapped_ring_.size_bytes() <= sizeof(AudioSharedRingControl)) {
      return nullptr;
    }
    auto* ptr = reinterpret_cast<AudioSharedRingControl*>(mapped_ring_.bytes().data());
    return (ptr->magic == AudioSharedRingControl::kMagic) ? ptr : nullptr;
  }

  AudioOutputStreamId stream_id_{};
  AudioSampleFormat format_{};
  ipc::RpcClient control_rpc_{};
  system::SharedMemory ring_vmo_{};
  system::MemoryMappedRegion mapped_ring_{};
  system::EventPairEndpoint wakeup_bell_{};
};

}  // namespace gbx::api::media
