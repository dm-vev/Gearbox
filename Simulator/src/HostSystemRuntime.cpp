/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: GbxHostSystemRuntime
 * File:   HostSystemRuntime.cpp
 *
 * POSIX/Linux host runtime backing `Api/System` handles, clocks, wait sets,
 * and shared-memory regions for deterministic host tests and `gbx_sim`.
 */

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <span>
#include <string_view>

#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/MemoryMappedRegion.hpp"
#include "gbx/Api/System/SharedMemory.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Foundation/LockFreeRingBuffer.hpp"
#include "gbx/Foundation/Synchronization.hpp"

namespace gbx::api::system {

namespace {

inline constexpr std::size_t kHostHandleTableCapacity = 128U;
inline constexpr std::size_t kHostPulseQueueCapacity = 64U;

struct HostWaitSetState {
  foundation::LockFreeRingBuffer<ReadyEvent, kHostPulseQueueCapacity> pulse_queue{};
};

struct HostSharedMemoryState {
  std::uint8_t* buffer{nullptr};
  std::size_t size_bytes{0U};
  MemoryPlacement placement{MemoryPlacement::PsramDefault};
  MemoryCachePolicy cache_policy{MemoryCachePolicy::WriteBack};
  SealPermissions seals{};
  bool dma_pinned{false};
};

struct HostHandleSlot {
  bool occupied{false};
  std::uint16_t generation{1U};
  KernelObjectId object_id{};
  ObjectKind kind{ObjectKind::None};
  HandleRights rights{};
  std::uint32_t ref_count{0U};
  HostWaitSetState* wait_set{nullptr};
  HostSharedMemoryState* shared_memory{nullptr};
};

struct HostRuntimeTable {
  foundation::SpinLock lock{};
  std::array<HostHandleSlot, kHostHandleTableCapacity> slots{};
  std::uint32_t next_object_id{1U};
  std::atomic<std::int64_t> utc_offset_sec{0LL};
};

HostRuntimeTable& host_runtime() noexcept {
  static HostRuntimeTable table{};
  return table;
}

[[nodiscard]] HostHandleSlot* lookup_slot_locked(HostRuntimeTable& rt,
                                                 RawHandleValue raw) noexcept {
  if (raw == kInvalidRawHandle) {
    return nullptr;
  }
  const BorrowedHandle bh{raw};
  const std::uint16_t idx = bh.slot_index();
  if (idx >= kHostHandleTableCapacity) {
    return nullptr;
  }
  HostHandleSlot& slot = rt.slots[idx];
  if (!slot.occupied || slot.generation != bh.generation()) {
    return nullptr;
  }
  return &slot;
}

[[nodiscard]] RawHandleValue encode_slot_handle(std::uint16_t idx,
                                                std::uint16_t gen) noexcept {
  return BorrowedHandle::compose_for_testing(idx, gen, 0U).raw_value();
}

}  // namespace

// --- SystemClock host Linux implementation ---

foundation::MonotonicTime SystemClock::now_monotonic() noexcept {
  struct timespec ts {};
  if (::clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
    const auto ns = (static_cast<std::uint64_t>(ts.tv_sec) * 1'000'000'000ULL) +
                    static_cast<std::uint64_t>(ts.tv_nsec);
    return foundation::MonotonicTime{ns};
  }
  static std::atomic<std::uint64_t> fallback_ns{1'000'000ULL};
  return foundation::MonotonicTime{fallback_ns.fetch_add(1'000ULL, std::memory_order_relaxed)};
}

foundation::MonotonicTime SystemClock::now_boottime() noexcept { return now_monotonic(); }

foundation::Expected<UtcTimestamp> SystemClock::now_utc() noexcept {
  struct timespec ts {};
  if (::clock_gettime(CLOCK_REALTIME, &ts) == 0) {
    const std::int64_t sec =
        static_cast<std::int64_t>(ts.tv_sec) +
        host_runtime().utc_offset_sec.load(std::memory_order_acquire);
    return UtcTimestamp{sec, static_cast<std::uint32_t>(ts.tv_nsec), TimeSyncSource::Network, 1U};
  }
  return UtcTimestamp::from_unix_seconds(1'797'760'000LL, TimeSyncSource::Network, 1U);
}

foundation::Expected<foundation::Duration> SystemClock::now_process_cpu() noexcept {
  return foundation::Duration::from_nanoseconds(static_cast<std::int64_t>(now_monotonic().nanoseconds()));
}

foundation::Expected<foundation::Duration> SystemClock::now_thread_cpu() noexcept {
  return now_process_cpu();
}

foundation::Expected<foundation::Duration> SystemClock::read_clock(ClockKind kind) noexcept {
  switch (kind) {
    case ClockKind::Monotonic:
    case ClockKind::BootTimeIncludingSleep:
    case ClockKind::ProcessCpu:
    case ClockKind::ThreadCpu:
      return foundation::Duration::from_nanoseconds(
          static_cast<std::int64_t>(now_monotonic().nanoseconds()));
    case ClockKind::WallUtc: {
      const auto utc = now_utc();
      if (!utc.has_value()) {
        return foundation::unexpected(utc.error());
      }
      return foundation::Duration::from_seconds(utc.value().unix_seconds);
    }
  }
  return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
}

foundation::Status SystemClock::set_utc(const UtcTimestamp& timestamp) noexcept {
  struct timespec ts {};
  if (::clock_gettime(CLOCK_REALTIME, &ts) == 0) {
    host_runtime().utc_offset_sec.store(timestamp.unix_seconds - static_cast<std::int64_t>(ts.tv_sec),
                                        std::memory_order_release);
  }
  return foundation::Status::ok();
}

// --- DescriptorHandle / BorrowedHandle host Linux implementation ---

foundation::Expected<HandleDescriptorInfo> BorrowedHandle::inspect() const noexcept {
  HostRuntimeTable& rt = host_runtime();
  foundation::ScopedLock guard(rt.lock);
  HostHandleSlot* slot = lookup_slot_locked(rt, raw_);
  if (slot == nullptr) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
  }
  return HandleDescriptorInfo{raw_, slot->object_id, slot->kind, slot->rights};
}

foundation::Expected<DescriptorHandle> BorrowedHandle::duplicate(
    HandleRights attenuated_rights) const noexcept {
  HostRuntimeTable& rt = host_runtime();
  foundation::ScopedLock guard(rt.lock);
  HostHandleSlot* src = lookup_slot_locked(rt, raw_);
  if (src == nullptr) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
  }
  if (!attenuated_rights.is_attenuation_of(src->rights)) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::InsufficientRights});
  }
  const HandleRights effective_rights =
      (attenuated_rights == HandleRights::same_rights()) ? src->rights : attenuated_rights;

  for (std::uint16_t idx = 0U; idx < kHostHandleTableCapacity; ++idx) {
    HostHandleSlot& dst = rt.slots[idx];
    if (!dst.occupied) {
      dst.occupied = true;
      dst.generation = static_cast<std::uint16_t>((dst.generation % 4094U) + 1U);
      dst.object_id = src->object_id;
      dst.kind = src->kind;
      dst.rights = effective_rights;
      dst.wait_set = src->wait_set;
      dst.shared_memory = src->shared_memory;
      ++src->ref_count;
      dst.ref_count = src->ref_count;
      return DescriptorHandle::adopt_raw(encode_slot_handle(idx, dst.generation));
    }
  }
  return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfMemory});
}

foundation::Status DescriptorHandle::close_raw_handle(RawHandleValue raw) noexcept {
  HostRuntimeTable& rt = host_runtime();
  HostWaitSetState* ws_to_delete = nullptr;
  HostSharedMemoryState* shm_to_delete = nullptr;
  {
    foundation::ScopedLock guard(rt.lock);
    HostHandleSlot* slot = lookup_slot_locked(rt, raw);
    if (slot == nullptr) {
      return foundation::StatusCode::InvalidHandle;
    }
    const KernelObjectId closing_obj = slot->object_id;
    HostWaitSetState* ws = slot->wait_set;
    HostSharedMemoryState* shm = slot->shared_memory;
    slot->occupied = false;
    slot->object_id = KernelObjectId{};
    slot->kind = ObjectKind::None;
    slot->rights = HandleRights{};
    slot->wait_set = nullptr;
    slot->shared_memory = nullptr;
    slot->ref_count = 0U;

    bool still_referenced = false;
    for (const auto& other : rt.slots) {
      if (other.occupied && other.object_id == closing_obj) {
        still_referenced = true;
        break;
      }
    }
    if (!still_referenced) {
      ws_to_delete = ws;
      shm_to_delete = shm;
    }
  }

  if (ws_to_delete != nullptr) {
    ws_to_delete->~HostWaitSetState();
    std::free(ws_to_delete);
  }
  if (shm_to_delete != nullptr) {
    if (shm_to_delete->buffer != nullptr) {
      std::free(shm_to_delete->buffer);
    }
    shm_to_delete->~HostSharedMemoryState();
    std::free(shm_to_delete);
  }
  return foundation::Status::ok();
}

foundation::Expected<DescriptorHandle> DescriptorHandle::replace_rights(
    HandleRights attenuated_rights) && noexcept {
  auto dup = borrow().duplicate(attenuated_rights);
  if (!dup.has_value()) {
    return dup;
  }
  (void)reset();
  return dup;
}

foundation::Status DescriptorHandle::attenuate_in_place(HandleRights attenuated_rights) noexcept {
  auto replaced = std::move(*this).replace_rights(attenuated_rights);
  if (!replaced.has_value()) {
    return replaced.error();
  }
  *this = std::move(replaced).value();
  return foundation::Status::ok();
}

// --- WaitSet host Linux implementation ---

foundation::Expected<WaitSet> WaitSet::create() noexcept {
  void* raw_ws = std::calloc(1U, sizeof(HostWaitSetState));
  if (raw_ws == nullptr) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfMemory});
  }
  auto* ws = ::new (raw_ws) HostWaitSetState{};

  HostRuntimeTable& rt = host_runtime();
  foundation::ScopedLock guard(rt.lock);
  for (std::uint16_t idx = 0U; idx < kHostHandleTableCapacity; ++idx) {
    HostHandleSlot& slot = rt.slots[idx];
    if (!slot.occupied) {
      slot.occupied = true;
      slot.generation = static_cast<std::uint16_t>((slot.generation % 4094U) + 1U);
      slot.object_id = KernelObjectId{rt.next_object_id++};
      slot.kind = ObjectKind::WaitSet;
      slot.rights = HandleRights{HandleRight::Wait} | HandleRights{HandleRight::Signal} |
                    HandleRights{HandleRight::Inspect} | HandleRights{HandleRight::Control};
      slot.ref_count = 1U;
      slot.wait_set = ws;
      slot.shared_memory = nullptr;
      return WaitSet{DescriptorHandle::adopt_raw(encode_slot_handle(idx, slot.generation))};
    }
  }
  ws->~HostWaitSetState();
  std::free(ws);
  return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfMemory});
}

foundation::Status WaitSet::attach(BorrowedHandle target, std::uint64_t, SignalMask,
                                   WaitTriggerMode) const noexcept {
  if (!is_valid() || !target.is_valid()) {
    return foundation::StatusCode::InvalidHandle;
  }
  return foundation::Status::ok();
}

foundation::Status WaitSet::detach(BorrowedHandle target) const noexcept {
  if (!is_valid() || !target.is_valid()) {
    return foundation::StatusCode::InvalidHandle;
  }
  return foundation::Status::ok();
}

foundation::Status WaitSet::detach_by_key(std::uint64_t) const noexcept {
  if (!is_valid()) {
    return foundation::StatusCode::InvalidHandle;
  }
  return foundation::Status::ok();
}

foundation::Status WaitSet::post_pulse(std::uint64_t registration_key, std::uint16_t pulse_code,
                                       std::uint32_t pulse_value) const noexcept {
  HostRuntimeTable& rt = host_runtime();
  foundation::ScopedLock guard(rt.lock);
  HostHandleSlot* slot = lookup_slot_locked(rt, handle_.raw_value());
  if (slot == nullptr || slot->kind != ObjectKind::WaitSet || slot->wait_set == nullptr) {
    return foundation::StatusCode::InvalidHandle;
  }
  ReadyEvent ev{};
  ev.registration_key = registration_key;
  ev.observed_signals = SignalMask{WaitSignal::Readable};
  ev.pulse_code = pulse_code;
  ev.pulse_value = pulse_value;
  if (!slot->wait_set->pulse_queue.try_push(ev)) {
    return foundation::StatusCode::QueueFull;
  }
  return foundation::Status::ok();
}

foundation::Expected<std::size_t> WaitSet::wait(std::span<ReadyEvent> out_events,
                                                foundation::Deadline) const noexcept {
  HostRuntimeTable& rt = host_runtime();
  foundation::ScopedLock guard(rt.lock);
  HostHandleSlot* slot = lookup_slot_locked(rt, handle_.raw_value());
  if (slot == nullptr || slot->kind != ObjectKind::WaitSet || slot->wait_set == nullptr) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
  }
  std::size_t count = 0U;
  while (count < out_events.size()) {
    ReadyEvent ev{};
    if (!slot->wait_set->pulse_queue.try_pop(ev)) {
      break;
    }
    out_events[count++] = ev;
  }
  if (count == 0U) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::TimedOut});
  }
  return count;
}

// --- SharedMemory & MemoryMappedRegion host Linux implementation ---

foundation::Expected<SharedMemory> SharedMemory::create(std::size_t size_bytes,
                                                        MemoryPlacement placement,
                                                        SharedMemoryFlags,
                                                        MemoryCachePolicy cache_policy) noexcept {
  if (size_bytes == 0U) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
  }
  const std::size_t alloc_bytes = ((size_bytes + 63U) / 64U) * 64U;
  auto* mem_buf = static_cast<std::uint8_t*>(std::calloc(1U, alloc_bytes));
  if (mem_buf == nullptr) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfMemory});
  }
  void* raw_state = std::calloc(1U, sizeof(HostSharedMemoryState));
  if (raw_state == nullptr) {
    std::free(mem_buf);
    return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfMemory});
  }
  auto* shm = ::new (raw_state) HostSharedMemoryState{};
  shm->buffer = mem_buf;
  shm->size_bytes = size_bytes;
  shm->placement = placement;
  shm->cache_policy = cache_policy;

  HostRuntimeTable& rt = host_runtime();
  foundation::ScopedLock guard(rt.lock);
  for (std::uint16_t idx = 0U; idx < kHostHandleTableCapacity; ++idx) {
    HostHandleSlot& slot = rt.slots[idx];
    if (!slot.occupied) {
      slot.occupied = true;
      slot.generation = static_cast<std::uint16_t>((slot.generation % 4094U) + 1U);
      slot.object_id = KernelObjectId{rt.next_object_id++};
      slot.kind = ObjectKind::SharedMemory;
      slot.rights = HandleRights::default_memory_rights();
      slot.ref_count = 1U;
      slot.wait_set = nullptr;
      slot.shared_memory = shm;
      return SharedMemory{DescriptorHandle::adopt_raw(encode_slot_handle(idx, slot.generation)),
                          size_bytes, placement};
    }
  }
  std::free(mem_buf);
  shm->~HostSharedMemoryState();
  std::free(shm);
  return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfMemory});
}

foundation::Expected<MemorySystemGeometry> SharedMemory::query_geometry() noexcept {
  return MemorySystemGeometry{4096U, 0x42000000U, 0x3C000000U, 2048U, 142U};
}

foundation::Status SharedMemory::unpin_dma_handle(BorrowedHandle memory_handle) noexcept {
  HostRuntimeTable& rt = host_runtime();
  foundation::ScopedLock guard(rt.lock);
  HostHandleSlot* slot = lookup_slot_locked(rt, memory_handle.raw_value());
  if (slot == nullptr || slot->shared_memory == nullptr) {
    return foundation::StatusCode::InvalidHandle;
  }
  slot->shared_memory->dma_pinned = false;
  return foundation::Status::ok();
}

foundation::Status SharedMemory::flush_cache_handle(BorrowedHandle memory_handle, CacheFlushMode,
                                                    std::size_t, std::size_t) noexcept {
  HostRuntimeTable& rt = host_runtime();
  foundation::ScopedLock guard(rt.lock);
  HostHandleSlot* slot = lookup_slot_locked(rt, memory_handle.raw_value());
  if (slot == nullptr || slot->shared_memory == nullptr) {
    return foundation::StatusCode::InvalidHandle;
  }
  return foundation::Status::ok();
}

foundation::Expected<MemoryMappedRegion> MemoryMappedRegion::map_handle(
    BorrowedHandle memory_handle, std::size_t offset_bytes, std::size_t length_bytes,
    MapProtection requested_protection, MemoryMapFlags flags, std::uintptr_t) noexcept {
  if (requested_protection.violates_write_xor_execute()) {
    return foundation::unexpected(
        foundation::Status{foundation::StatusCode::WriteXorExecuteViolation});
  }
  HostRuntimeTable& rt = host_runtime();
  foundation::ScopedLock guard(rt.lock);
  HostHandleSlot* slot = lookup_slot_locked(rt, memory_handle.raw_value());
  if (slot == nullptr || slot->kind != ObjectKind::SharedMemory || slot->shared_memory == nullptr) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
  }
  if (offset_bytes > slot->shared_memory->size_bytes ||
      length_bytes > (slot->shared_memory->size_bytes - offset_bytes) || length_bytes == 0U) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
  }
  const std::uintptr_t base_addr =
      reinterpret_cast<std::uintptr_t>(slot->shared_memory->buffer + offset_bytes);
  return MemoryMappedRegion{base_addr,     length_bytes, requested_protection,
                            memory_handle, offset_bytes, flags};
}

foundation::Status MemoryMappedRegion::unmap_raw_region(std::uintptr_t, std::size_t) noexcept {
  return foundation::Status::ok();
}

}  // namespace gbx::api::system
