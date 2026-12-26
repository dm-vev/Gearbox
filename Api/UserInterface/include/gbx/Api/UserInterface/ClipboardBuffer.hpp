/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   ClipboardBuffer.hpp
 *
 * Fixed-capacity text clipboard buffer for UI copy/paste without heap allocation.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <string_view>

#include "gbx/Foundation/Utf8.hpp"

namespace gbx::api::user_interface {

// Zero-heap process-local UTF-8 clipboard buffer providing out-of-the-box `Sym+C/X/V` support
// across `TextField` and `TextArea` instances even when an application has not installed custom
// RPC `ClipboardClient` hooks, with deterministic volatile zero-scrubbing upon screen lock
// (`DESIGN_SYSTEM.md` §5 & §7).
class ClipboardBuffer {
 public:
  static constexpr std::size_t kMaxBytes = 1023U;

  ClipboardBuffer() = delete;

  static void write(std::string_view utf8_text) noexcept {
    Storage& st = storage();
    const std::size_t safe_len = foundation::utf8::safe_prefix_length(utf8_text, kMaxBytes);
    if (safe_len > 0U) {
      std::memcpy(st.bytes.data(), utf8_text.data(), safe_len);
    }
    st.bytes[safe_len] = '\0';
    st.length = safe_len;
  }

  [[nodiscard]] static std::string_view read() noexcept {
    const Storage& st = storage();
    return std::string_view{st.bytes.data(), st.length};
  }

  [[nodiscard]] static bool empty() noexcept { return storage().length == 0U; }

  static void clear() noexcept {
    Storage& st = storage();
    st.bytes[0] = '\0';
    st.length = 0U;
  }

  static void scrub_zero() noexcept {
    Storage& st = storage();
    volatile char* dst = st.bytes.data();
    for (std::size_t i = 0U; i < st.bytes.size(); ++i) {
      dst[i] = '\0';
    }
    st.length = 0U;
    std::atomic_signal_fence(std::memory_order_seq_cst);
  }

 private:
  struct Storage {
    std::array<char, kMaxBytes + 1U> bytes{};
    std::size_t length{0U};
  };

  [[nodiscard]] static Storage& storage() noexcept {
    static Storage instance{};
    return instance;
  }
};

}  // namespace gbx::api::user_interface
