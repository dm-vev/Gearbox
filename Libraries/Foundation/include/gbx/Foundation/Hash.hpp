#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace gbx::foundation {

// Fast deterministic 64-bit FNV-1a (used in .gbdl/.gbsl symbol tables and compile-time IDs).
[[nodiscard]] constexpr std::uint64_t hash_fnv1a_64(std::string_view text) noexcept {
  std::uint64_t h = 14695981039346656037ULL;
  for (char c : text) {
    h ^= static_cast<std::uint8_t>(c);
    h *= 1099511628211ULL;
  }
  return h;
}

[[nodiscard]] constexpr std::uint64_t hash_bytes_fnv1a_64(
    std::span<const std::uint8_t> data) noexcept {
  std::uint64_t h = 14695981039346656037ULL;
  for (std::uint8_t b : data) {
    h ^= b;
    h *= 1099511628211ULL;
  }
  return h;
}

// SplitMix64 integer avalanching hash for pointers, handles, and numeric keys.
[[nodiscard]] constexpr std::uint64_t hash_u64(std::uint64_t x) noexcept {
  x += 0x9E3779B97F4A7C15ULL;
  x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
  x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
  return x ^ (x >> 31U);
}

template <typename Key>
struct DefaultHasher;

template <>
struct DefaultHasher<std::uint32_t> {
  static constexpr std::uint64_t hash(std::uint32_t k) noexcept { return hash_u64(k); }
};

template <>
struct DefaultHasher<std::uint64_t> {
  static constexpr std::uint64_t hash(std::uint64_t k) noexcept { return hash_u64(k); }
};

template <>
struct DefaultHasher<std::string_view> {
  static constexpr std::uint64_t hash(std::string_view k) noexcept { return hash_fnv1a_64(k); }
};

}  // namespace gbx::foundation
