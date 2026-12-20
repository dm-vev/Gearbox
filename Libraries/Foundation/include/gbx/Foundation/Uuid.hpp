#pragma once

#include <array>
#include <compare>
#include <cstdint>

namespace gbx::foundation {

struct Uuid128 {
  std::uint64_t high{0};
  std::uint64_t low{0};

  [[nodiscard]] constexpr bool is_nil() const noexcept { return high == 0 && low == 0; }
  [[nodiscard]] constexpr auto operator<=>(const Uuid128&) const noexcept = default;
};

struct Sha256Digest {
  std::array<std::uint8_t, 32> bytes{};
  [[nodiscard]] constexpr bool operator==(const Sha256Digest&) const noexcept = default;
};

}  // namespace gbx::foundation
