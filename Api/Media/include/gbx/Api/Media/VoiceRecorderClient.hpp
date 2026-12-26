/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMedia
 * File:   VoiceRecorderClient.hpp
 *
 * Layer 2 audio streaming, codecs, playback, and alert-tone API header for voice recorder client.
 * Primary types: RecordingProfile, VoiceRecorderState, VoiceRecorderStatus, VoiceInputLevelMeter.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/EventTopic.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Media/AudioCodecKind.hpp"
#include "gbx/Api/Media/AudioInputStream.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::media {

enum class RecordingProfile : std::uint8_t {
  VoiceNoteOpus16kbps = 0,      // 16 kHz mono Ogg Opus @ 16 kbps (~7.2 MB / hour)
  VoiceWidebandOpus24kbps = 1,  // 16 kHz mono Ogg Opus @ 24 kbps (~10.8 MB / hour)
  FieldMemoImaAdpcm16kHz = 2,   // 16 kHz mono 4-bit IMA ADPCM WAV (~28.8 MB / hour)
  HighQualityWav16kHz = 3,      // 16 kHz mono 16-bit PCM WAV (~115.2 MB / hour)
  ArchiveWav44kHz = 4,          // 44.1 kHz mono 16-bit PCM WAV
};

[[nodiscard]] constexpr AudioCodecKind codec_for_recording_profile(
    RecordingProfile profile) noexcept {
  switch (profile) {
    case RecordingProfile::VoiceNoteOpus16kbps:
    case RecordingProfile::VoiceWidebandOpus24kbps:
      return AudioCodecKind::OpusVoice;
    case RecordingProfile::FieldMemoImaAdpcm16kHz:
      return AudioCodecKind::ImaAdpcm;
    case RecordingProfile::HighQualityWav16kHz:
    case RecordingProfile::ArchiveWav44kHz:
      return AudioCodecKind::PcmWav;
  }
  return AudioCodecKind::OpusVoice;
}

[[nodiscard]] constexpr std::uint32_t approx_bytes_per_second_for_profile(
    RecordingProfile profile) noexcept {
  switch (profile) {
    case RecordingProfile::VoiceNoteOpus16kbps:
      return 2'000U;
    case RecordingProfile::VoiceWidebandOpus24kbps:
      return 3'000U;
    case RecordingProfile::FieldMemoImaAdpcm16kHz:
      return 8'000U;
    case RecordingProfile::HighQualityWav16kHz:
      return 32'000U;
    case RecordingProfile::ArchiveWav44kHz:
      return 88'200U;
  }
  return 2'000U;
}

enum class VoiceRecorderState : std::uint8_t {
  Idle = 0,
  Recording = 1,
  Paused = 2,
  Finalizing = 3,
  Faulted = 4,
};

struct VoiceRecorderStatus {
  VoiceRecorderState state{VoiceRecorderState::Idle};
  RecordingProfile active_profile{RecordingProfile::VoiceNoteOpus16kbps};
  storage::Path target_sd_path{};
  std::uint64_t elapsed_duration_ms{0ULL};
  std::uint64_t bytes_committed_on_sd{0ULL};
  std::uint64_t estimated_remaining_ms{0ULL};
  std::uint16_t vu_peak_permille{0U};
  std::uint16_t vu_rms_permille{0U};
  bool noise_gate_open{true};
  bool clipping_detected{false};
  foundation::Status last_error{foundation::Status::ok()};

  [[nodiscard]] constexpr bool is_recording() const noexcept {
    return state == VoiceRecorderState::Recording;
  }
};

// Lightweight periodic live ES7210 microphone peak / RMS VU-meter frame published over EventBus
// (`15..25 Hz`) for smooth 320x240 dictaphone level-bar rendering without polling RPCs.
struct VoiceInputLevelMeter {
  VoiceRecorderState state{VoiceRecorderState::Idle};
  std::uint16_t vu_peak_permille{0U};
  std::uint16_t vu_rms_permille{0U};
  std::uint16_t peak_hold_permille{0U};
  bool noise_gate_open{false};
  bool clipping_detected{false};
  std::uint64_t elapsed_duration_ms{0ULL};
  std::uint64_t bytes_committed_on_sd{0ULL};
  foundation::MonotonicTime timestamp{};

  // Quantizes `vu_peak_permille` (`0..1000`) onto `total_segments` (`1..32`) for communicator UI bars.
  [[nodiscard]] constexpr std::uint8_t lit_bar_segments(
      std::uint8_t total_segments = 16U) const noexcept {
    if (total_segments == 0U || vu_peak_permille == 0U) {
      return 0U;
    }
    const std::uint32_t clamped = (vu_peak_permille > 1000U) ? 1000U : vu_peak_permille;
    const std::uint32_t scaled =
        (clamped * static_cast<std::uint32_t>(total_segments) + 999U) / 1000U;
    return static_cast<std::uint8_t>(scaled > total_segments ? total_segments : scaled);
  }
};

struct FinalizedVoiceRecording {
  storage::Path saved_sd_path{};
  RecordingProfile profile{RecordingProfile::VoiceNoteOpus16kbps};
  AudioCodecKind codec{AudioCodecKind::OpusVoice};
  std::uint64_t total_duration_ms{0ULL};
  std::uint64_t file_size_bytes{0ULL};
  system::UtcTimestamp completed_utc{};
};

inline constexpr std::string_view kVoiceRecorderStatusTopicName =
    "gbx.media.voice_recorder.status";
inline constexpr auto kVoiceRecorderStatusTopic =
    ipc::TypedEventTopic<VoiceRecorderStatus, 1U, ipc::DeliveryQos::DropOldest,
                         ipc::RetainedStatePolicy::RetainLatestPerTopic>::
        from_name(kVoiceRecorderStatusTopicName);

inline constexpr std::string_view kVoiceVuMeterTopicName = "gbx.media.voice_recorder.vu_meter";
inline constexpr auto kVoiceVuMeterTopic =
    ipc::TypedEventTopic<VoiceInputLevelMeter, 1U, ipc::DeliveryQos::DropOldest,
                         ipc::RetainedStatePolicy::Volatile>::from_name(kVoiceVuMeterTopicName);

static_assert(ipc::detail::WireSafeEventPayload<VoiceRecorderStatus>);
static_assert(ipc::detail::WireSafeEventPayload<VoiceInputLevelMeter>);

// Move-only RAII subscription decoding live `VoiceInputLevelMeter` VU-meter samples.
class VoiceVuMeterSubscription {
 public:
  VoiceVuMeterSubscription() noexcept = default;
  explicit VoiceVuMeterSubscription(ipc::TopicSubscription inner) noexcept
      : subscription_(std::move(inner)) {}

  VoiceVuMeterSubscription(const VoiceVuMeterSubscription&) = delete;
  VoiceVuMeterSubscription& operator=(const VoiceVuMeterSubscription&) = delete;
  VoiceVuMeterSubscription(VoiceVuMeterSubscription&&) noexcept = default;
  VoiceVuMeterSubscription& operator=(VoiceVuMeterSubscription&&) noexcept = default;
  ~VoiceVuMeterSubscription() noexcept = default;

  [[nodiscard]] bool is_active() const noexcept { return subscription_.is_active(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return subscription_.handle(); }
  void unsubscribe() noexcept { subscription_.unsubscribe(); }

  [[nodiscard]] foundation::Expected<VoiceInputLevelMeter> try_next_level() noexcept {
    const auto ev = subscription_.try_next_event();
    if (!ev.has_value()) {
      return foundation::unexpected(ev.error());
    }
    return ev.value().decode_struct<VoiceInputLevelMeter>();
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<VoiceInputLevelMeter>> async_next_level(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    const auto ev = co_await subscription_.async_next_event(executor, deadline);
    if (!ev.has_value()) {
      co_return foundation::unexpected(ev.error());
    }
    co_return ev.value().decode_struct<VoiceInputLevelMeter>();
  }

 private:
  ipc::TopicSubscription subscription_{};
};

// Move-only RAII subscription decoding `VoiceRecorderStatus` lifecycle transitions.
class VoiceRecorderStatusSubscription {
 public:
  VoiceRecorderStatusSubscription() noexcept = default;
  explicit VoiceRecorderStatusSubscription(ipc::TopicSubscription inner) noexcept
      : subscription_(std::move(inner)) {}

  VoiceRecorderStatusSubscription(const VoiceRecorderStatusSubscription&) = delete;
  VoiceRecorderStatusSubscription& operator=(const VoiceRecorderStatusSubscription&) = delete;
  VoiceRecorderStatusSubscription(VoiceRecorderStatusSubscription&&) noexcept = default;
  VoiceRecorderStatusSubscription& operator=(VoiceRecorderStatusSubscription&&) noexcept = default;
  ~VoiceRecorderStatusSubscription() noexcept = default;

  [[nodiscard]] bool is_active() const noexcept { return subscription_.is_active(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return subscription_.handle(); }
  void unsubscribe() noexcept { subscription_.unsubscribe(); }

  [[nodiscard]] foundation::Expected<VoiceRecorderStatus> try_next_status() noexcept {
    const auto ev = subscription_.try_next_event();
    if (!ev.has_value()) {
      return foundation::unexpected(ev.error());
    }
    return ev.value().decode_struct<VoiceRecorderStatus>();
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<VoiceRecorderStatus>> async_next_status(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    const auto ev = co_await subscription_.async_next_event(executor, deadline);
    if (!ev.has_value()) {
      co_return foundation::unexpected(ev.error());
    }
    co_return ev.value().decode_struct<VoiceRecorderStatus>();
  }

 private:
  ipc::TopicSubscription subscription_{};
};

// One-key dictaphone & field voice-note client recording I2S/ES7210 microphone audio directly
// onto `/sd/media/voice/` with crash-safe periodic WAV/Ogg header checkpointing and live VU-meter
// EventBus telemetry.
class VoiceRecorderClient {
 public:
  static constexpr std::string_view kServiceName = "gbx.media.voice_recorder";
  static constexpr std::string_view kDefaultVoiceDirectory = "/sd/media/voice";

  VoiceRecorderClient() noexcept = default;
  explicit VoiceRecorderClient(ipc::RpcClient rpc_connection) noexcept
      : rpc_(std::move(rpc_connection)) {}

  VoiceRecorderClient(const VoiceRecorderClient&) = delete;
  VoiceRecorderClient& operator=(const VoiceRecorderClient&) = delete;
  VoiceRecorderClient(VoiceRecorderClient&&) noexcept = default;
  VoiceRecorderClient& operator=(VoiceRecorderClient&&) noexcept = default;
  ~VoiceRecorderClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<VoiceRecorderClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<VoiceRecorderClient>> async_connect(
      const ipc::ServiceDirectory& directory,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto ep = co_await directory.async_connect_service(
        kServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!ep.has_value()) {
      co_return foundation::unexpected(ep.error());
    }
    co_return VoiceRecorderClient{
        ipc::RpcClient{std::move(ep.value()), ipc::protocol_id_from_name(kServiceName)}};
  }

  [[nodiscard]] static coroutines::Task<foundation::Expected<VoiceRecorderClient>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  // Allocates a timestamped voice memo path under `/sd/media/voice/` (using `title_slug` if given)
  // and immediately begins low-jitter background capture.
  [[nodiscard]] foundation::Expected<storage::Path> start_recording_to_sd(
      RecordingProfile profile = RecordingProfile::VoiceNoteOpus16kbps,
      std::string_view title_slug = "",
      const AutomaticLevelControlConfig& alc = AutomaticLevelControlConfig{},
      const NoiseGateConfig& noise_gate = NoiseGateConfig{},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<storage::Path>> async_start_recording_to_sd(
      RecordingProfile profile = RecordingProfile::VoiceNoteOpus16kbps,
      foundation::StaticString<63U> title_slug = {},
      AutomaticLevelControlConfig alc = AutomaticLevelControlConfig{},
      NoiseGateConfig noise_gate = NoiseGateConfig{},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status start_recording_at_path(
      const storage::Path& destination_sd_path,
      RecordingProfile profile = RecordingProfile::VoiceNoteOpus16kbps,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status pause(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status resume(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Flushes trailing Opus/WAV frames, patches final RIFF/Ogg duration headers, fsyncs `/sd`,
  // and returns the finalized recording receipt.
  [[nodiscard]] foundation::Expected<FinalizedVoiceRecording> stop_and_finalize(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-blocking WaitSet-backed coroutine awaiting final Opus/WAV flush and `/sd` fsync.
  [[nodiscard]] coroutines::Task<foundation::Expected<FinalizedVoiceRecording>>
  async_stop_and_finalize(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status discard_active_recording(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<VoiceRecorderStatus> query_status(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Queries an immediate snapshot of live ES7210 microphone input peak/RMS VU levels.
  [[nodiscard]] foundation::Expected<VoiceInputLevelMeter> query_input_level(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Subscribes to live periodic (`15..25 Hz`) VU-meter frames over `EventBusClient`.
  [[nodiscard]] foundation::Expected<VoiceVuMeterSubscription> subscribe_vu_meter(
      const ipc::EventBusClient& event_bus,
      std::uint16_t queue_depth = 8U) const noexcept {
    auto sub = event_bus.subscribe_typed(kVoiceVuMeterTopic, queue_depth, false);
    if (!sub.has_value()) {
      return foundation::unexpected(sub.error());
    }
    return VoiceVuMeterSubscription{std::move(sub.value())};
  }

  // Subscribes to retained `VoiceRecorderStatus` lifecycle transitions over `EventBusClient`.
  [[nodiscard]] foundation::Expected<VoiceRecorderStatusSubscription> subscribe_recorder_status(
      const ipc::EventBusClient& event_bus,
      std::uint16_t queue_depth = 8U,
      bool receive_retained = true) const noexcept {
    auto sub = event_bus.subscribe_typed(kVoiceRecorderStatusTopic, queue_depth, receive_retained);
    if (!sub.has_value()) {
      return foundation::unexpected(sub.error());
    }
    return VoiceRecorderStatusSubscription{std::move(sub.value())};
  }

 private:
  ipc::RpcClient rpc_{};
};

static_assert(VoiceInputLevelMeter{VoiceRecorderState::Recording, 500U, 300U, 500U, true, false,
                                   1000ULL, 2000ULL, {}}
                  .lit_bar_segments(16U) == 8U);

}  // namespace gbx::api::media
