/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMedia
 * File:   AudioInputStream.hpp
 *
 * Layer 2 audio streaming, codecs, playback, and alert-tone API header for audio input stream.
 * Primary types: AudioInputStreamIdTag, AutomaticLevelControlConfig, NoiseGateConfig, AudioInputStreamConfig.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>

#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Media/AudioOutputStream.hpp"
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

struct AudioInputStreamIdTag {};
using AudioInputStreamId = foundation::StrongId<AudioInputStreamIdTag, std::uint32_t>;

// ES7210 / DSP Automatic Level Control (ALC) configuration for consistent voice loudness.
struct AutomaticLevelControlConfig {
  bool enabled{true};
  std::int16_t target_level_dbfs{-14};
  std::uint16_t max_gain_db{24U};
  std::uint16_t min_gain_db{0U};
  std::uint16_t attack_ms{15U};
  std::uint16_t decay_ms{220U};

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (target_level_dbfs < -42 || target_level_dbfs > -3) {
      return foundation::StatusCode::OutOfRange;
    }
    if (max_gain_db > 36U || min_gain_db > max_gain_db) {
      return foundation::StatusCode::OutOfRange;
    }
    if (attack_ms == 0U || decay_ms == 0U) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }
};

// Hysteresis-guarded noise gate & high-pass DC blocker suppressing handling rumble on T-Deck Plus.
struct NoiseGateConfig {
  bool enabled{true};
  std::int16_t open_threshold_dbfs{-45};
  std::int16_t close_threshold_dbfs{-51};
  std::uint16_t hold_ms{80U};
  bool high_pass_dc_filter{true};

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (open_threshold_dbfs < -72 || open_threshold_dbfs > -18) {
      return foundation::StatusCode::OutOfRange;
    }
    if (close_threshold_dbfs > open_threshold_dbfs || close_threshold_dbfs < -84) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }
};

class AudioInputStreamConfig {
 public:
  static constexpr std::uint32_t kMinRingFrames = 256U;
  static constexpr std::uint32_t kMaxRingFrames = 32'768U;

  constexpr AudioInputStreamConfig() noexcept = default;

  constexpr AudioInputStreamConfig& set_format(AudioSampleFormat capture_format) noexcept {
    format_ = capture_format;
    return *this;
  }

  constexpr AudioInputStreamConfig& set_ring_capacity_frames(std::uint32_t frames_pow2) noexcept {
    ring_capacity_frames_ = frames_pow2;
    return *this;
  }

  constexpr AudioInputStreamConfig& set_alc(const AutomaticLevelControlConfig& alc_cfg) noexcept {
    alc_ = alc_cfg;
    return *this;
  }

  constexpr AudioInputStreamConfig& set_noise_gate(const NoiseGateConfig& gate_cfg) noexcept {
    noise_gate_ = gate_cfg;
    return *this;
  }

  [[nodiscard]] constexpr const AudioSampleFormat& format() const noexcept { return format_; }
  [[nodiscard]] constexpr std::uint32_t ring_capacity_frames() const noexcept {
    return ring_capacity_frames_;
  }
  [[nodiscard]] constexpr const AutomaticLevelControlConfig& alc() const noexcept { return alc_; }
  [[nodiscard]] constexpr const NoiseGateConfig& noise_gate() const noexcept { return noise_gate_; }

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (const auto st = format_.validate(); !st.is_ok()) {
      return st;
    }
    if (ring_capacity_frames_ < kMinRingFrames || ring_capacity_frames_ > kMaxRingFrames ||
        !foundation::is_power_of_two(ring_capacity_frames_)) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (const auto st = alc_.validate(); !st.is_ok()) {
      return st;
    }
    return noise_gate_.validate();
  }

 private:
  AudioSampleFormat format_{AudioSampleFormat::voice_mono_16khz()};
  std::uint32_t ring_capacity_frames_{4096U};
  AutomaticLevelControlConfig alc_{};
  NoiseGateConfig noise_gate_{};
};

struct AudioInputStreamStats {
  AudioInputStreamId stream_id{};
  std::uint64_t total_frames_captured{0ULL};
  std::uint64_t total_frames_read{0ULL};
  std::uint32_t available_frames{0U};
  std::uint32_t overrun_count{0U};
  std::uint16_t peak_level_permille{0U};
};

// Move-only RAII I2S / ES7210 microphone capture stream backed by a shared-memory SPSC ring buffer.
class AudioInputStream {
 public:
  AudioInputStream() noexcept = default;

  AudioInputStream(AudioInputStreamId id, AudioSampleFormat capture_format,
                   ipc::RpcClient control_rpc, system::SharedMemory ring_vmo,
                   system::MemoryMappedRegion mapped_ring,
                   system::EventPairEndpoint data_ready_bell) noexcept
      : stream_id_(id),
        format_(capture_format),
        control_rpc_(std::move(control_rpc)),
        ring_vmo_(std::move(ring_vmo)),
        mapped_ring_(std::move(mapped_ring)),
        data_ready_bell_(std::move(data_ready_bell)) {}

  AudioInputStream(const AudioInputStream&) = delete;
  AudioInputStream& operator=(const AudioInputStream&) = delete;
  AudioInputStream(AudioInputStream&&) noexcept = default;
  AudioInputStream& operator=(AudioInputStream&&) noexcept = default;
  ~AudioInputStream() noexcept = default;

  [[nodiscard]] static foundation::Expected<AudioInputStream> open(
      const AudioInputStreamConfig& config = AudioInputStreamConfig{},
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Non-blocking WaitSet-backed coroutine negotiating and mapping an ES7210 capture ring VMO.
  [[nodiscard]] static coroutines::Task<foundation::Expected<AudioInputStream>> async_open(
      AudioInputStreamConfig config = AudioInputStreamConfig{},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Computes full-scale `[0..1000]` permille peak amplitude across signed 16-bit PCM samples.
  [[nodiscard]] static constexpr std::uint16_t compute_s16_peak_permille(
      std::span<const std::int16_t> samples) noexcept {
    std::uint32_t max_mag = 0U;
    for (const std::int16_t s : samples) {
      const std::uint32_t mag = (s == -32768) ? 32768U
                                              : static_cast<std::uint32_t>(s < 0 ? -s : s);
      if (mag > max_mag) {
        max_mag = mag;
      }
    }
    const std::uint32_t scaled = (max_mag * 1000U + 16384U) / 32768U;
    return static_cast<std::uint16_t>(scaled > 1000U ? 1000U : scaled);
  }

  [[nodiscard]] bool is_open() const noexcept {
    return stream_id_.is_valid() && mapped_ring_.is_writable() &&
           mapped_ring_.size_bytes() > sizeof(AudioSharedRingControl);
  }
  [[nodiscard]] explicit operator bool() const noexcept { return is_open(); }

  [[nodiscard]] AudioInputStreamId id() const noexcept { return stream_id_; }
  [[nodiscard]] const AudioSampleFormat& format() const noexcept { return format_; }
  [[nodiscard]] system::BorrowedHandle data_ready_handle() const noexcept {
    return data_ready_bell_.handle();
  }

  [[nodiscard]] std::uint16_t peak_level_permille() const noexcept { return last_peak_permille_; }

  [[nodiscard]] std::size_t available_read_frames() const noexcept {
    const AudioSharedRingControl* hdr = ring_header();
    if (hdr == nullptr) {
      return 0U;
    }
    const std::uint64_t produced = hdr->producer_write_frames.load(std::memory_order_acquire);
    const std::uint64_t consumed = hdr->consumer_read_frames.load(std::memory_order_relaxed);
    return (produced >= consumed) ? static_cast<std::size_t>(produced - consumed) : 0U;
  }

  // Non-blocking dequeue of captured PCM frames from the shared-memory capture ring buffer.
  // Updates `peak_level_permille()` and returns the number of frames copied into `out_pcm_bytes`.
  [[nodiscard]] foundation::Expected<std::size_t> read_frames(
      std::span<std::uint8_t> out_pcm_bytes) noexcept {
    if (!is_open()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    const std::uint32_t frame_bytes = format_.bytes_per_frame();
    if (frame_bytes == 0U || (out_pcm_bytes.size() % frame_bytes) != 0U) {
      return foundation::unexpected(make_media_error(MediaError::FrameAlignmentViolation));
    }
    const std::size_t max_frames = out_pcm_bytes.size() / frame_bytes;
    if (max_frames == 0U) {
      return std::size_t{0U};
    }

    AudioSharedRingControl* hdr = ring_header_mut();
    if (hdr == nullptr || hdr->capacity_frames == 0U ||
        !foundation::is_power_of_two(hdr->capacity_frames)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }

    const std::uint64_t produced = hdr->producer_write_frames.load(std::memory_order_acquire);
    const std::uint64_t r_pos = hdr->consumer_read_frames.load(std::memory_order_relaxed);
    if (produced <= r_pos) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::WouldBlock});
    }

    const std::size_t avail = static_cast<std::size_t>(produced - r_pos);
    const std::size_t to_read = (max_frames < avail) ? max_frames : avail;

    const std::uint8_t* ring_data =
        mapped_ring_.const_bytes().data() + sizeof(AudioSharedRingControl);
    const std::size_t mask = static_cast<std::size_t>(hdr->capacity_frames) - 1U;
    const std::size_t start_slot = static_cast<std::size_t>(r_pos) & mask;
    const std::size_t first_chunk_frames =
        ((hdr->capacity_frames - start_slot) < to_read) ? (hdr->capacity_frames - start_slot)
                                                        : to_read;
    const std::size_t first_bytes = first_chunk_frames * frame_bytes;
    std::memcpy(out_pcm_bytes.data(), ring_data + (start_slot * frame_bytes), first_bytes);

    const std::size_t second_chunk_frames = to_read - first_chunk_frames;
    if (second_chunk_frames > 0U) {
      std::memcpy(out_pcm_bytes.data() + first_bytes, ring_data,
                  second_chunk_frames * frame_bytes);
    }

    hdr->consumer_read_frames.store(r_pos + to_read, std::memory_order_release);

    if (format_.encoding == SampleEncoding::Signed16LittleEndian) {
      const std::size_t sample_count = (to_read * frame_bytes) / sizeof(std::int16_t);
      const auto s16_span = std::span<const std::int16_t>{
          reinterpret_cast<const std::int16_t*>(out_pcm_bytes.data()), sample_count};
      last_peak_permille_ = compute_s16_peak_permille(s16_span);
    }
    return to_read;
  }

  // C++20 coroutine awaiting captured microphone frames with `seq_cst` consumer-sleep fencing.
  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_read_frames(
      std::span<std::uint8_t> out_pcm_bytes,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (!is_open()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    AudioSharedRingControl* hdr = ring_header_mut();
    if (hdr == nullptr) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    for (;;) {
      const auto res = read_frames(out_pcm_bytes);
      if (res.has_value() || res.error().code() != foundation::StatusCode::WouldBlock) {
        co_return res;
      }
      hdr->consumer_arm_sleep();
      (void)data_ready_bell_.clear_local();
      const auto retry = read_frames(out_pcm_bytes);
      if (retry.has_value() || retry.error().code() != foundation::StatusCode::WouldBlock) {
        hdr->consumer_disarm_sleep();
        co_return retry;
      }
      const auto sig = co_await data_ready_bell_.async_wait(
          system::SignalMask{system::WaitSignal::Signaled} |
              system::SignalMask{system::WaitSignal::PeerClosed},
          deadline, executor);
      hdr->consumer_disarm_sleep();
      if (!sig.has_value()) {
        co_return foundation::unexpected(sig.error());
      }
      if (sig.value().has(system::WaitSignal::PeerClosed)) {
        co_return foundation::unexpected(foundation::Status{foundation::StatusCode::PeerClosed});
      }
    }
  }

  [[nodiscard]] foundation::Status set_alc_config(
      const AutomaticLevelControlConfig& alc_cfg) noexcept;

  [[nodiscard]] foundation::Status set_noise_gate_config(
      const NoiseGateConfig& gate_cfg) noexcept;

  [[nodiscard]] AudioInputStreamStats snapshot_stats() const noexcept {
    AudioInputStreamStats stats{};
    stats.stream_id = stream_id_;
    stats.peak_level_permille = last_peak_permille_;
    const AudioSharedRingControl* hdr = ring_header();
    if (hdr != nullptr) {
      stats.total_frames_captured = hdr->producer_write_frames.load(std::memory_order_acquire);
      stats.total_frames_read = hdr->consumer_read_frames.load(std::memory_order_relaxed);
      stats.available_frames = static_cast<std::uint32_t>(available_read_frames());
      stats.overrun_count = hdr->underrun_count.load(std::memory_order_relaxed);
    }
    return stats;
  }

  foundation::Status close() noexcept {
    stream_id_ = AudioInputStreamId::invalid();
    last_peak_permille_ = 0U;
    (void)mapped_ring_.unmap();
    (void)ring_vmo_.release_handle().reset();
    (void)data_ready_bell_.release_handle().reset();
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

  AudioInputStreamId stream_id_{};
  AudioSampleFormat format_{};
  ipc::RpcClient control_rpc_{};
  system::SharedMemory ring_vmo_{};
  system::MemoryMappedRegion mapped_ring_{};
  system::EventPairEndpoint data_ready_bell_{};
  std::uint16_t last_peak_permille_{0U};
};

static_assert(AudioInputStream::compute_s16_peak_permille(
                  std::array<std::int16_t, 3>{0, -16384, 8192}) == 500U);

}  // namespace gbx::api::media
