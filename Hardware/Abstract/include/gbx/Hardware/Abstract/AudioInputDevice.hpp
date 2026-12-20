#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/AudioStreamFormat.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract {

struct MicrophoneAlcConfiguration {
  bool enabled{false};
  std::int8_t target_level_dbfs{-12};
  std::int8_t min_gain_db{0};
  std::int8_t max_gain_db{24};
  bool noise_gate_enabled{true};
  std::int8_t noise_gate_threshold_dbfs{-65};
};

struct AudioInputStatistics {
  std::uint64_t frames_captured{0};
  std::uint32_t dma_overrun_count{0};
  std::uint16_t peak_amplitude_permille{0};
};

class IAudioInputDevice : public IHardwareComponent {
 public:
  [[nodiscard]] HardwareClass hardware_class() const noexcept final {
    return HardwareClass::AudioInput;
  }

  [[nodiscard]] virtual foundation::Status configure_stream(
      const PcmStreamFormat& format) noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_microphone_gain_db(std::int8_t gain_db) noexcept = 0;
  [[nodiscard]] virtual std::int8_t microphone_gain_db() const noexcept = 0;
  [[nodiscard]] virtual foundation::Status configure_alc(
      const MicrophoneAlcConfiguration& alc_config) noexcept = 0;

  [[nodiscard]] virtual foundation::Expected<std::size_t> read_samples(
      std::span<std::int16_t> out_samples) noexcept = 0;
  [[nodiscard]] virtual AudioInputStatistics input_statistics() const noexcept = 0;
};

}  // namespace gbx::hardware::abstract
