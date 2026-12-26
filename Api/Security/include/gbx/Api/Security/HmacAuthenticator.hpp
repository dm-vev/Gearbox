/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   HmacAuthenticator.hpp
 *
 * Layer 2 cryptographic primitives, vault, TOTP, and keystore API header for hmac authenticator.
 * Primary types: EfuseHmacKeySlot, HmacSha256, HmacSha512, HardwareEfuseHmacClient.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Security/HashDigest.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::security {

// Hardware eFuse HMAC key slots (0..5) burned into one-time-programmable physical key blocks whose
// raw bits are permanently read-protected from software and accessible exclusively to the hardware
// HMAC accelerator engine.
enum class EfuseHmacKeySlot : std::uint8_t {
  KeyBlock0 = 0,
  KeyBlock1 = 1,
  KeyBlock2 = 2,
  KeyBlock3 = 3,
  KeyBlock4 = 4,
  KeyBlock5 = 5,
};

// RFC 2104 streaming & one-shot HMAC-SHA-256 authenticator with constant-time tag verification.
class HmacSha256 {
 public:
  static constexpr std::size_t kBlockBytes = Sha256::kBlockBytes;
  static constexpr std::size_t kTagBytes = Sha256::kDigestBytes;

  HmacSha256() noexcept = default;
  HmacSha256(const HmacSha256&) = delete;
  HmacSha256& operator=(const HmacSha256&) = delete;

  HmacSha256(HmacSha256&& other) noexcept
      : inner_hasher_(std::move(other.inner_hasher_)),
        outer_key_pad_(other.outer_key_pad_),
        initialized_(std::exchange(other.initialized_, false)) {
    secure_zero_memory(other.outer_key_pad_.data(), other.outer_key_pad_.size());
  }

  HmacSha256& operator=(HmacSha256&& other) noexcept {
    if (this != &other) {
      zeroize();
      inner_hasher_ = std::move(other.inner_hasher_);
      outer_key_pad_ = other.outer_key_pad_;
      initialized_ = std::exchange(other.initialized_, false);
      secure_zero_memory(other.outer_key_pad_.data(), other.outer_key_pad_.size());
    }
    return *this;
  }

  ~HmacSha256() noexcept { zeroize(); }

  [[nodiscard]] foundation::Status initialize(std::span<const std::uint8_t> secret_key) noexcept;

  [[nodiscard]] foundation::Status update(std::span<const std::uint8_t> message_chunk) noexcept;

  [[nodiscard]] foundation::Expected<Sha256DigestValue> finalize() noexcept;

  // Finalizes and compares against `expected_tag` (supports truncated tags >= 16 bytes) in
  // constant time, returning `StatusCode::AuthenticationFailed` on mismatch.
  [[nodiscard]] foundation::Status finalize_verify(
      std::span<const std::uint8_t> expected_tag) noexcept {
    if (expected_tag.size() < 16U || expected_tag.size() > kTagBytes) {
      zeroize();
      return foundation::StatusCode::InvalidArgument;
    }
    const auto computed = finalize();
    if (!computed.has_value()) {
      return computed.error();
    }
    const auto prefix = std::span<const std::uint8_t>{computed.value().bytes.data(),
                                                      expected_tag.size()};
    return constant_time_equals(prefix, expected_tag)
               ? foundation::Status::ok()
               : foundation::Status{foundation::StatusCode::AuthenticationFailed};
  }

  void zeroize() noexcept {
    inner_hasher_.reset();
    secure_zero_memory(outer_key_pad_.data(), outer_key_pad_.size());
    initialized_ = false;
  }

  [[nodiscard]] static foundation::Expected<Sha256DigestValue> compute(
      std::span<const std::uint8_t> secret_key,
      std::span<const std::uint8_t> message) noexcept {
    HmacSha256 mac{};
    const foundation::Status init_st = mac.initialize(secret_key);
    if (!init_st.is_ok()) {
      return foundation::unexpected(init_st);
    }
    const foundation::Status upd_st = mac.update(message);
    if (!upd_st.is_ok()) {
      return foundation::unexpected(upd_st);
    }
    return mac.finalize();
  }

  [[nodiscard]] static foundation::Status verify(
      std::span<const std::uint8_t> secret_key,
      std::span<const std::uint8_t> message,
      std::span<const std::uint8_t> expected_tag) noexcept {
    HmacSha256 mac{};
    const foundation::Status init_st = mac.initialize(secret_key);
    if (!init_st.is_ok()) {
      return init_st;
    }
    const foundation::Status upd_st = mac.update(message);
    if (!upd_st.is_ok()) {
      return upd_st;
    }
    return mac.finalize_verify(expected_tag);
  }

 private:
  Sha256 inner_hasher_{};
  std::array<std::uint8_t, kBlockBytes> outer_key_pad_{};
  bool initialized_{false};
};

// RFC 2104 streaming & one-shot HMAC-SHA-512 authenticator (used by BIP-39 seeds & TOTP-SHA512).
class HmacSha512 {
 public:
  static constexpr std::size_t kBlockBytes = Sha512::kBlockBytes;
  static constexpr std::size_t kTagBytes = Sha512::kDigestBytes;

  HmacSha512() noexcept = default;
  HmacSha512(const HmacSha512&) = delete;
  HmacSha512& operator=(const HmacSha512&) = delete;

  HmacSha512(HmacSha512&& other) noexcept
      : inner_hasher_(std::move(other.inner_hasher_)),
        outer_key_pad_(other.outer_key_pad_),
        initialized_(std::exchange(other.initialized_, false)) {
    secure_zero_memory(other.outer_key_pad_.data(), other.outer_key_pad_.size());
  }

  HmacSha512& operator=(HmacSha512&& other) noexcept {
    if (this != &other) {
      zeroize();
      inner_hasher_ = std::move(other.inner_hasher_);
      outer_key_pad_ = other.outer_key_pad_;
      initialized_ = std::exchange(other.initialized_, false);
      secure_zero_memory(other.outer_key_pad_.data(), other.outer_key_pad_.size());
    }
    return *this;
  }

  ~HmacSha512() noexcept { zeroize(); }

  [[nodiscard]] foundation::Status initialize(std::span<const std::uint8_t> secret_key) noexcept;

  [[nodiscard]] foundation::Status update(std::span<const std::uint8_t> message_chunk) noexcept;

  [[nodiscard]] foundation::Expected<Sha512DigestValue> finalize() noexcept;

  [[nodiscard]] foundation::Status finalize_verify(
      std::span<const std::uint8_t> expected_tag) noexcept {
    if (expected_tag.size() < 16U || expected_tag.size() > kTagBytes) {
      zeroize();
      return foundation::StatusCode::InvalidArgument;
    }
    const auto computed = finalize();
    if (!computed.has_value()) {
      return computed.error();
    }
    const auto prefix = std::span<const std::uint8_t>{computed.value().bytes.data(),
                                                      expected_tag.size()};
    return constant_time_equals(prefix, expected_tag)
               ? foundation::Status::ok()
               : foundation::Status{foundation::StatusCode::AuthenticationFailed};
  }

  void zeroize() noexcept {
    inner_hasher_.reset();
    secure_zero_memory(outer_key_pad_.data(), outer_key_pad_.size());
    initialized_ = false;
  }

  [[nodiscard]] static foundation::Expected<Sha512DigestValue> compute(
      std::span<const std::uint8_t> secret_key,
      std::span<const std::uint8_t> message) noexcept {
    HmacSha512 mac{};
    const foundation::Status init_st = mac.initialize(secret_key);
    if (!init_st.is_ok()) {
      return foundation::unexpected(init_st);
    }
    const foundation::Status upd_st = mac.update(message);
    if (!upd_st.is_ok()) {
      return foundation::unexpected(upd_st);
    }
    return mac.finalize();
  }

 private:
  Sha512 inner_hasher_{};
  std::array<std::uint8_t, kBlockBytes> outer_key_pad_{};
  bool initialized_{false};
};

// Capability-gated client requesting an upstream hardware eFuse HMAC-SHA-256 computation from the
// Security service (for hardware-bound device identity and Vault root key salting).
class HardwareEfuseHmacClient {
 public:
  static constexpr std::string_view kServiceName = "gbx.env.security_vault";

  HardwareEfuseHmacClient() noexcept = default;
  explicit HardwareEfuseHmacClient(system::DescriptorHandle service_endpoint) noexcept
      : service_endpoint_(std::move(service_endpoint)) {}

  HardwareEfuseHmacClient(const HardwareEfuseHmacClient&) = delete;
  HardwareEfuseHmacClient& operator=(const HardwareEfuseHmacClient&) = delete;
  HardwareEfuseHmacClient(HardwareEfuseHmacClient&&) noexcept = default;
  HardwareEfuseHmacClient& operator=(HardwareEfuseHmacClient&&) noexcept = default;
  ~HardwareEfuseHmacClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<HardwareEfuseHmacClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] bool is_connected() const noexcept { return service_endpoint_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept {
    return service_endpoint_.borrow();
  }

  [[nodiscard]] foundation::Expected<Sha256DigestValue> compute_with_efuse_slot(
      EfuseHmacKeySlot efuse_slot, std::span<const std::uint8_t> challenge_payload,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<Sha256DigestValue>>
  async_compute_with_efuse_slot(
      EfuseHmacKeySlot efuse_slot, std::span<const std::uint8_t> challenge_payload,
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr) const noexcept;

 private:
  system::DescriptorHandle service_endpoint_{};
};

}  // namespace gbx::api::security
