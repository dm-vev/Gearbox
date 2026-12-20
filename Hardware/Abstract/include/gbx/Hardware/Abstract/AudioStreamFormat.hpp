#pragma once

#include <cstdint>

namespace gbx::hardware::abstract {

struct PcmStreamFormat {
  std::uint32_t sample_rate_hz{22'050U};
  std::uint8_t channels{1};
  std::uint8_t bits_per_sample{16};
};

}  // namespace gbx::hardware::abstract
