#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <span>

namespace gbx::foundation {

// Lock-free Single-Producer Single-Consumer ring buffer with acquire/release ordering
// and zero-copy contiguous bulk spans for DMA streams (I2S audio, UART/GPS, input, LoRa).
template <typename T, std::size_t Capacity>
class LockFreeRingBuffer {
  static_assert(Capacity > 1 && ((Capacity & (Capacity - 1)) == 0),
                "LockFreeRingBuffer Capacity must be a power of two >= 2");

 public:
  [[nodiscard]] static constexpr std::size_t capacity() noexcept { return Capacity; }

  [[nodiscard]] std::size_t available_to_read() const noexcept {
    const std::size_t w = write_idx_.load(std::memory_order_acquire);
    const std::size_t r = read_idx_.load(std::memory_order_relaxed);
    return w - r;
  }

  [[nodiscard]] std::size_t available_to_write() const noexcept {
    const std::size_t w = write_idx_.load(std::memory_order_relaxed);
    const std::size_t r = read_idx_.load(std::memory_order_acquire);
    return Capacity - (w - r);
  }

  [[nodiscard]] bool empty() const noexcept { return available_to_read() == 0; }
  [[nodiscard]] bool full() const noexcept { return available_to_write() == 0; }

  bool try_push(const T& item) noexcept {
    const std::size_t w = write_idx_.load(std::memory_order_relaxed);
    const std::size_t r = read_idx_.load(std::memory_order_acquire);
    if ((w - r) >= Capacity) {
      return false;
    }
    buffer_[w & kMask] = item;
    write_idx_.store(w + 1, std::memory_order_release);
    return true;
  }

  bool try_pop(T& out) noexcept {
    const std::size_t r = read_idx_.load(std::memory_order_relaxed);
    const std::size_t w = write_idx_.load(std::memory_order_acquire);
    if (w == r) {
      return false;
    }
    out = buffer_[r & kMask];
    read_idx_.store(r + 1, std::memory_order_release);
    return true;
  }

  // Zero-copy contiguous write span (up to ring wrap boundary).
  [[nodiscard]] std::span<T> acquire_write_span() noexcept {
    const std::size_t w = write_idx_.load(std::memory_order_relaxed);
    const std::size_t r = read_idx_.load(std::memory_order_acquire);
    const std::size_t free_slots = Capacity - (w - r);
    const std::size_t pos = w & kMask;
    const std::size_t to_end = Capacity - pos;
    const std::size_t count = (free_slots < to_end) ? free_slots : to_end;
    return std::span<T>{buffer_.data() + pos, count};
  }

  void commit_write(std::size_t count) noexcept {
    const std::size_t w = write_idx_.load(std::memory_order_relaxed);
    write_idx_.store(w + count, std::memory_order_release);
  }

  // Zero-copy contiguous read span (up to ring wrap boundary).
  [[nodiscard]] std::span<const T> acquire_read_span() const noexcept {
    const std::size_t r = read_idx_.load(std::memory_order_relaxed);
    const std::size_t w = write_idx_.load(std::memory_order_acquire);
    const std::size_t avail = w - r;
    const std::size_t pos = r & kMask;
    const std::size_t to_end = Capacity - pos;
    const std::size_t count = (avail < to_end) ? avail : to_end;
    return std::span<const T>{buffer_.data() + pos, count};
  }

  void commit_read(std::size_t count) noexcept {
    const std::size_t r = read_idx_.load(std::memory_order_relaxed);
    read_idx_.store(r + count, std::memory_order_release);
  }

 private:
  static constexpr std::size_t kMask = Capacity - 1;
  alignas(64) std::atomic<std::size_t> write_idx_{0};
  alignas(64) std::atomic<std::size_t> read_idx_{0};
  std::array<T, Capacity> buffer_{};
};

}  // namespace gbx::foundation
