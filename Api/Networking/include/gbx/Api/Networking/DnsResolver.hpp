/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   DnsResolver.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for dns resolver.
 * Primary types: DnsAddressPreference, DnsAddressRecord, DnsResolutionResult, DnsTtlCache.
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

#include "gbx/Api/Networking/IpAddress.hpp"
#include "gbx/Api/Networking/NetworkingError.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Hash.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::networking {

enum class DnsAddressPreference : std::uint8_t {
  Ipv4Preferred = 0,
  Ipv6Preferred = 1,
  Ipv4Only = 2,
  Ipv6Only = 3,
};

struct DnsAddressRecord {
  IpAddress address{};
  foundation::Duration remaining_ttl{foundation::Duration::zero()};
  foundation::MonotonicTime expires_at{};
  bool served_from_cache{false};
};

// Zero-heap resolution bundle returning up to 4 candidate A/AAAA records plus canonical CNAME target.
struct DnsResolutionResult {
  static constexpr std::size_t kMaxHostnameBytes = 127U;
  static constexpr std::size_t kMaxRecords = 4U;

  std::uint8_t record_count{0U};
  foundation::StaticString<kMaxHostnameBytes> canonical_name{};
  std::array<DnsAddressRecord, kMaxRecords> records{};

  [[nodiscard]] std::span<const DnsAddressRecord> resolved_records() const noexcept {
    const std::size_t clamped =
        (record_count <= kMaxRecords) ? static_cast<std::size_t>(record_count) : kMaxRecords;
    return std::span<const DnsAddressRecord>{records.data(), clamped};
  }

  [[nodiscard]] foundation::Optional<IpAddress> primary_address() const noexcept {
    if (record_count == 0U) {
      return foundation::kNullOpt;
    }
    return records[0].address;
  }
};

// Deterministic bounded TTL cache (`Capacity` entries, zero heap) avoiding redundant DNS UDP
// round-trips across multi-request HTTPS/IMAP/RSS sync bursts.
template <std::size_t Capacity = 16U>
class DnsTtlCache {
  static_assert(Capacity >= 2U, "DnsTtlCache Capacity must be >= 2");

 public:
  static constexpr foundation::Duration kMinClampedTtl = foundation::Duration::from_seconds(10);
  static constexpr foundation::Duration kMaxClampedTtl = foundation::Duration::from_seconds(3'600);

  constexpr DnsTtlCache() noexcept = default;

  [[nodiscard]] foundation::Optional<DnsResolutionResult> lookup(
      std::string_view hostname, foundation::MonotonicTime now) noexcept {
    if (!validate_hostname_syntax(hostname)) {
      return foundation::kNullOpt;
    }
    const std::uint64_t key_hash = lowercase_fnv1a_64(hostname);
    for (auto& slot : entries_) {
      if (!slot.occupied || slot.hostname_hash != key_hash) {
        continue;
      }
      if (!equals_ascii_ci(slot.hostname.view(), hostname)) {
        continue;
      }
      if (now >= slot.expires_at) {
        slot.occupied = false;
        return foundation::kNullOpt;
      }
      slot.last_used_generation = ++generation_counter_;
      DnsResolutionResult hit = slot.cached_result;
      const foundation::Duration rem = slot.expires_at - now;
      for (std::uint8_t idx = 0U;
           idx < hit.record_count && idx < DnsResolutionResult::kMaxRecords; ++idx) {
        hit.records[idx].remaining_ttl = rem;
        hit.records[idx].expires_at = slot.expires_at;
        hit.records[idx].served_from_cache = true;
      }
      return hit;
    }
    return foundation::kNullOpt;
  }

  void insert(std::string_view hostname, const DnsResolutionResult& result,
              foundation::Duration raw_ttl, foundation::MonotonicTime now) noexcept {
    if (!validate_hostname_syntax(hostname) || result.record_count == 0U) {
      return;
    }
    foundation::Duration clamped_ttl = raw_ttl;
    if (clamped_ttl < kMinClampedTtl) {
      clamped_ttl = kMinClampedTtl;
    } else if (clamped_ttl > kMaxClampedTtl) {
      clamped_ttl = kMaxClampedTtl;
    }

    const std::uint64_t key_hash = lowercase_fnv1a_64(hostname);
    std::size_t target_idx = 0U;
    std::uint64_t oldest_gen = 0xFFFF'FFFF'FFFF'FFFFULL;

    for (std::size_t idx = 0U; idx < Capacity; ++idx) {
      if (entries_[idx].occupied && entries_[idx].hostname_hash == key_hash &&
          equals_ascii_ci(entries_[idx].hostname.view(), hostname)) {
        target_idx = idx;
        break;
      }
      if (!entries_[idx].occupied || now >= entries_[idx].expires_at) {
        target_idx = idx;
        break;
      }
      if (entries_[idx].last_used_generation < oldest_gen) {
        oldest_gen = entries_[idx].last_used_generation;
        target_idx = idx;
      }
    }

    auto& slot = entries_[target_idx];
    if (!slot.hostname.assign(hostname)) {
      return;
    }
    slot.occupied = true;
    slot.hostname_hash = key_hash;
    slot.last_used_generation = ++generation_counter_;
    slot.expires_at = now + clamped_ttl;
    slot.cached_result = result;
  }

  void clear() noexcept {
    for (auto& slot : entries_) {
      slot.occupied = false;
      slot.hostname.clear();
    }
  }

  [[nodiscard]] static constexpr bool validate_hostname_syntax(
      std::string_view hostname) noexcept {
    if (hostname.empty() || hostname.size() > DnsResolutionResult::kMaxHostnameBytes ||
        hostname.front() == '.' || hostname.front() == '-' || hostname.back() == '-') {
      return false;
    }
    std::size_t label_len = 0U;
    for (const char ch : hostname) {
      if (ch == '.') {
        if (label_len == 0U || label_len > 63U) {
          return false;
        }
        label_len = 0U;
        continue;
      }
      const bool valid_char = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                              (ch >= '0' && ch <= '9') || ch == '-';
      if (!valid_char) {
        return false;
      }
      ++label_len;
      if (label_len > 63U) {
        return false;
      }
    }
    return true;
  }

 private:
  struct CacheSlot {
    bool occupied{false};
    std::uint64_t hostname_hash{0ULL};
    std::uint64_t last_used_generation{0ULL};
    foundation::MonotonicTime expires_at{};
    foundation::StaticString<DnsResolutionResult::kMaxHostnameBytes> hostname{};
    DnsResolutionResult cached_result{};
  };

  [[nodiscard]] static constexpr char ascii_lower(char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : ch;
  }

  [[nodiscard]] static constexpr bool equals_ascii_ci(std::string_view lhs,
                                                      std::string_view rhs) noexcept {
    if (lhs.size() != rhs.size()) {
      return false;
    }
    for (std::size_t idx = 0U; idx < lhs.size(); ++idx) {
      if (ascii_lower(lhs[idx]) != ascii_lower(rhs[idx])) {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] static constexpr std::uint64_t lowercase_fnv1a_64(
      std::string_view hostname) noexcept {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const char ch : hostname) {
      hash ^= static_cast<std::uint8_t>(ascii_lower(ch));
      hash *= 1099511628211ULL;
    }
    return hash;
  }

  std::array<CacheSlot, Capacity> entries_{};
  std::uint64_t generation_counter_{0ULL};
};

// Synchronous and C++20 coroutine asynchronous DNS + mDNS (`.local`) resolver client.
// Automatically short-circuits numeric IPv4/IPv6 literals locally with zero IPC traffic.
class DnsResolver {
 public:
  static constexpr std::string_view kServiceName = kNetworkManagerServiceName;

  DnsResolver() noexcept = default;
  explicit DnsResolver(system::DescriptorHandle resolver_endpoint) noexcept
      : endpoint_(std::move(resolver_endpoint)) {}

  DnsResolver(const DnsResolver&) = delete;
  DnsResolver& operator=(const DnsResolver&) = delete;
  DnsResolver(DnsResolver&&) noexcept = default;
  DnsResolver& operator=(DnsResolver&&) noexcept = default;
  ~DnsResolver() noexcept = default;

  [[nodiscard]] static foundation::Expected<DnsResolver> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static DnsResolver adopt(system::DescriptorHandle resolver_endpoint) noexcept {
    return DnsResolver{std::move(resolver_endpoint)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return endpoint_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return endpoint_.borrow(); }

  // Resolves a DNS hostname, `.local` mDNS name (e.g. `gearbox-bridge.local`), or numeric IP
  // literal into up to 4 TTL-annotated IP addresses.
  [[nodiscard]] foundation::Expected<DnsResolutionResult> resolve_host(
      std::string_view host_or_literal,
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      DnsAddressPreference preference = DnsAddressPreference::Ipv4Preferred) const noexcept;

  // Non-coroutine thin wrapper eagerly capturing `host_or_literal` before lazy `Task` suspension
  // so temporary `string_view` slices never dangle if the returned `Task` is stored, moved, or
  // spawned via `DetachedTask::spawn`.
  [[nodiscard]] coroutines::Task<foundation::Expected<DnsResolutionResult>> async_resolve_host(
      std::string_view host_or_literal,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      DnsAddressPreference preference = DnsAddressPreference::Ipv4Preferred) const noexcept {
    if (const auto literal = try_resolve_ip_literal(host_or_literal); literal.has_value()) {
      return complete_immediate_literal_resolution(literal.value(), executor);
    }
    auto pending = begin_async_resolve_host(host_or_literal, preference, deadline);
    return complete_async_resolve_host(std::move(pending), executor, deadline);
  }

  // Flushes shared daemon-side DNS TTL cache entries (e.g. upon Wi-Fi SSID roaming).
  [[nodiscard]] foundation::Status flush_cache(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Pure local fast-path helper converting an IP literal (`"192.168.1.10"`, `"[::1]"`, or
  // `"[fe80::1%2]"`) directly into a single-record `DnsResolutionResult` if valid.
  [[nodiscard]] static foundation::Optional<DnsResolutionResult> try_resolve_ip_literal(
      std::string_view candidate) noexcept {
    std::string_view unbracketed = candidate;
    if (unbracketed.size() >= 2U && unbracketed.front() == '[' && unbracketed.back() == ']') {
      unbracketed = unbracketed.substr(1U, unbracketed.size() - 2U);
    }
    const std::size_t zone_pos = unbracketed.find('%');
    if (zone_pos != std::string_view::npos && unbracketed.find(':') != std::string_view::npos) {
      unbracketed = unbracketed.substr(0U, zone_pos);
    }
    IpAddress parsed{};
    if (!IpAddress::try_parse(unbracketed, parsed).is_ok()) {
      return foundation::kNullOpt;
    }
    DnsResolutionResult res{};
    res.record_count = 1U;
    (void)res.canonical_name.assign(unbracketed);
    res.records[0] = DnsAddressRecord{parsed, foundation::Duration::infinite(),
                                      foundation::MonotonicTime{}, true};
    return res;
  }

 private:
  [[nodiscard]] foundation::Expected<system::DescriptorHandle> begin_async_resolve_host(
      std::string_view host_or_literal,
      DnsAddressPreference preference,
      foundation::Deadline deadline) const noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<DnsResolutionResult>>
  complete_async_resolve_host(foundation::Expected<system::DescriptorHandle> pending_query,
                              coroutines::IAsyncExecutor* executor,
                              foundation::Deadline deadline) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<DnsResolutionResult>>
  complete_immediate_literal_resolution(DnsResolutionResult resolved_literal,
                                        coroutines::IAsyncExecutor* executor) noexcept {
    if (executor != nullptr) {
      co_await executor->schedule();
    }
    co_return resolved_literal;
  }

  system::DescriptorHandle endpoint_{};
};

static_assert(DnsTtlCache<8U>::validate_hostname_syntax("gearbox-bridge.local"));
static_assert(DnsTtlCache<8U>::validate_hostname_syntax("api.openai.com"));
static_assert(!DnsTtlCache<8U>::validate_hostname_syntax("-bad..host"));

}  // namespace gbx::api::networking
