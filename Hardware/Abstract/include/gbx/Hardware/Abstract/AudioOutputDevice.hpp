#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Hardware/Abstract/AudioStreamFormat.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract {

struct AudioOutputStatistics {
  std::uint64_t frames_rendered{0};
  std::uint32_t dma_underrun_count{0};
  std::uint32_t limiter_clip_events{0};
  std::uint16_t buffered_latency_ms{0};
};

class IAudioOutputDevice : public IHardwareComponent {
 public:
  [[nodiscard]] HardwareClass hardware_class() const noexcept final {
    return HardwareClass::AudioOutput;
  }

  [[nodiscard]] virtual foundation::Status configure_stream(
      const PcmStreamFormat& format) noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_volume_permille(std::uint16_t permille) noexcept = 0;
  [[nodiscard]] virtual std::uint16_t volume_permille() const noexcept = 0;

  // Ramps digital envelope to zero before deasserting Class-D amplifier shutdown pin to prevent
  // audible speaker clicks or pops during power-state transitions.
  [[nodiscard]] virtual foundation::Status set_amplifier_muted(
      bool muted, bool ramp_for_pop_suppression = true) noexcept = 0;
  [[nodiscard]] virtual bool is_amplifier_muted() const noexcept = 0;

  [[nodiscard]] virtual foundation::Expected<std::size_t> write_samples(
      std::span<const std::int16_t> samples) noexcept = 0;
  [[nodiscard]] virtual foundation::Status drain_playback(
      foundation::Duration timeout) noexcept = 0;

  [[nodiscard]] virtual AudioOutputStatistics output_statistics() const noexcept = 0;
  virtual void reset_underrun_counter() noexcept = 0;
};

}  // namespace gbx::hardware::abstract
