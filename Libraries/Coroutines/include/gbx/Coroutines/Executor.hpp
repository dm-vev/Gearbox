/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Coroutines)
 * Module: GbxCoroutines
 * File:   Executor.hpp
 *
 * Deterministic coroutine frame allocators (fixed-slab and external-arena pools),
 * promise allocation mixin, and cooperative zero-heap executor for World0/World1.
 * Pools and executor ready queue use InterruptSafeSpinLock (SMP and ISR-safe).
 */

#pragma once

#include <array>
#include <atomic>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/LockFreeRingBuffer.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"

namespace gbx::coroutines {

struct CoroutineFramePoolTelemetry {
  std::size_t total_capacity_bytes{0};
  std::size_t active_frames{0};
  std::size_t peak_active_frames{0};
  std::size_t active_bytes{0};
  std::uint64_t total_allocations{0};
  std::uint64_t allocation_failures{0};
};

/// @brief Abstract deterministic allocator for C++20 stackless coroutine frames.
/// Prevents coroutines in World0 and World1 from ever invoking global `::operator new`.
class ICoroutineFrameAllocator {
 public:
  virtual ~ICoroutineFrameAllocator() = default;

  [[nodiscard]] virtual void* allocate_frame(std::size_t requested_bytes) noexcept = 0;
  virtual void deallocate_frame(void* frame_ptr, std::size_t allocated_bytes) noexcept = 0;
  [[nodiscard]] virtual bool owns_frame(const void* frame_ptr) const noexcept = 0;
  [[nodiscard]] virtual CoroutineFramePoolTelemetry telemetry() const noexcept = 0;
};

namespace detail {

struct alignas(std::max_align_t) FrameAllocationHeader {
  ICoroutineFrameAllocator* owner_allocator{nullptr};
  std::size_t total_allocated_bytes{0};
};

inline constexpr std::size_t kFrameHeaderBytes = sizeof(FrameAllocationHeader);

inline std::atomic<ICoroutineFrameAllocator*>& default_allocator_slot() noexcept {
  static std::atomic<ICoroutineFrameAllocator*> slot{nullptr};
  return slot;
}

[[nodiscard]] inline void* allocate_from_pool(ICoroutineFrameAllocator* pool,
                                              std::size_t frame_bytes) noexcept {
  if (pool == nullptr) {
    return nullptr;
  }
  const std::size_t total_bytes =
      foundation::align_up(frame_bytes + kFrameHeaderBytes, alignof(std::max_align_t));
  if (total_bytes < frame_bytes) {
    return nullptr;
  }
  void* raw_block = pool->allocate_frame(total_bytes);
  if (raw_block == nullptr) {
    return nullptr;
  }
  auto* header = static_cast<FrameAllocationHeader*>(raw_block);
  header->owner_allocator = pool;
  header->total_allocated_bytes = total_bytes;
  return static_cast<void*>(static_cast<std::byte*>(raw_block) + kFrameHeaderBytes);
}

inline void deallocate_to_origin_pool(void* user_frame_ptr) noexcept {
  if (user_frame_ptr == nullptr) {
    return;
  }
  void* raw_block = static_cast<void*>(static_cast<std::byte*>(user_frame_ptr) - kFrameHeaderBytes);
  auto* header = static_cast<FrameAllocationHeader*>(raw_block);
  ICoroutineFrameAllocator* pool = header->owner_allocator;
  const std::size_t total_bytes = header->total_allocated_bytes;
  header->owner_allocator = nullptr;
  header->total_allocated_bytes = 0;
  if (pool != nullptr) {
    pool->deallocate_frame(raw_block, total_bytes);
  }
}

}  // namespace detail

inline void set_default_coroutine_frame_allocator(ICoroutineFrameAllocator* pool) noexcept {
  detail::default_allocator_slot().store(pool, std::memory_order_release);
}

[[nodiscard]] inline ICoroutineFrameAllocator* default_coroutine_frame_allocator() noexcept {
  return detail::default_allocator_slot().load(std::memory_order_acquire);
}

/// @brief RAII scope binding an `ICoroutineFrameAllocator` as the active default frame pool.
class ScopedCoroutineFrameAllocator {
 public:
  explicit ScopedCoroutineFrameAllocator(ICoroutineFrameAllocator& pool) noexcept
      : previous_(detail::default_allocator_slot().exchange(&pool, std::memory_order_acq_rel)) {}

  ScopedCoroutineFrameAllocator(const ScopedCoroutineFrameAllocator&) = delete;
  ScopedCoroutineFrameAllocator& operator=(const ScopedCoroutineFrameAllocator&) = delete;

  ~ScopedCoroutineFrameAllocator() noexcept {
    detail::default_allocator_slot().store(previous_, std::memory_order_release);
  }

 private:
  ICoroutineFrameAllocator* previous_{nullptr};
};

/// @brief Promise mixin routing coroutine frame allocation through `ICoroutineFrameAllocator`.
template <typename ReturnObjectType>
struct CoroutinePromiseAllocatorBase {
  [[nodiscard]] static void* operator new(std::size_t frame_bytes) noexcept {
    return detail::allocate_from_pool(default_coroutine_frame_allocator(), frame_bytes);
  }

  template <typename... OtherArgs>
  [[nodiscard]] static void* operator new(std::size_t frame_bytes,
                                          ICoroutineFrameAllocator& explicit_pool,
                                          [[maybe_unused]] const OtherArgs&... rest) noexcept {
    return detail::allocate_from_pool(&explicit_pool, frame_bytes);
  }

  template <typename... OtherArgs>
  [[nodiscard]] static void* operator new(std::size_t frame_bytes,
                                          [[maybe_unused]] std::allocator_arg_t tag,
                                          ICoroutineFrameAllocator& explicit_pool,
                                          [[maybe_unused]] const OtherArgs&... rest) noexcept {
    return detail::allocate_from_pool(&explicit_pool, frame_bytes);
  }

  template <typename InstanceType, typename... OtherArgs>
  [[nodiscard]] static void* operator new(std::size_t frame_bytes,
                                          [[maybe_unused]] const InstanceType& self_instance,
                                          ICoroutineFrameAllocator& explicit_pool,
                                          [[maybe_unused]] const OtherArgs&... rest) noexcept {
    return detail::allocate_from_pool(&explicit_pool, frame_bytes);
  }

  template <typename InstanceType, typename... OtherArgs>
  [[nodiscard]] static void* operator new(std::size_t frame_bytes,
                                          [[maybe_unused]] const InstanceType& self_instance,
                                          [[maybe_unused]] std::allocator_arg_t tag,
                                          ICoroutineFrameAllocator& explicit_pool,
                                          [[maybe_unused]] const OtherArgs&... rest) noexcept {
    return detail::allocate_from_pool(&explicit_pool, frame_bytes);
  }

  static void operator delete(void* frame_ptr, [[maybe_unused]] std::size_t frame_bytes) noexcept {
    detail::deallocate_to_origin_pool(frame_ptr);
  }

  [[nodiscard]] static ReturnObjectType get_return_object_on_allocation_failure() noexcept {
    return ReturnObjectType::from_allocation_failure();
  }
};

/// @brief Fixed-slab multi-size-class coroutine frame pool (O(1), zero fragmentation, IRQ-safe).
template <std::size_t SmallSlotBytes = 128, std::size_t SmallSlotCount = 64,
          std::size_t MediumSlotBytes = 256, std::size_t MediumSlotCount = 32,
          std::size_t LargeSlotBytes = 512, std::size_t LargeSlotCount = 16>
class CoroutineFramePool final : public ICoroutineFrameAllocator {
  static_assert((SmallSlotBytes % alignof(std::max_align_t)) == 0 && SmallSlotBytes >= 64);
  static_assert((MediumSlotBytes % alignof(std::max_align_t)) == 0 &&
                MediumSlotBytes > SmallSlotBytes);
  static_assert((LargeSlotBytes % alignof(std::max_align_t)) == 0 &&
                LargeSlotBytes > MediumSlotBytes);
  static_assert(SmallSlotCount > 0 && MediumSlotCount > 0 && LargeSlotCount > 0);

 public:
  CoroutineFramePool() noexcept { reset(); }
  CoroutineFramePool(const CoroutineFramePool&) = delete;
  CoroutineFramePool& operator=(const CoroutineFramePool&) = delete;

  void reset() noexcept {
    foundation::ScopedInterruptLock guard(lock_);
    small_tier_.reset();
    medium_tier_.reset();
    large_tier_.reset();
    telemetry_ = CoroutineFramePoolTelemetry{
        (SmallSlotBytes * SmallSlotCount) + (MediumSlotBytes * MediumSlotCount) +
            (LargeSlotBytes * LargeSlotCount),
        0,
        0,
        0,
        0,
        0,
    };
  }

  [[nodiscard]] void* allocate_frame(std::size_t requested_bytes) noexcept override {
    if (requested_bytes == 0) {
      return nullptr;
    }
    foundation::ScopedInterruptLock guard(lock_);
    void* slot = nullptr;
    std::size_t tier_bytes = 0;

    if (requested_bytes <= SmallSlotBytes) {
      slot = small_tier_.pop();
      tier_bytes = SmallSlotBytes;
    }
    if (slot == nullptr && requested_bytes <= MediumSlotBytes) {
      slot = medium_tier_.pop();
      tier_bytes = MediumSlotBytes;
    }
    if (slot == nullptr && requested_bytes <= LargeSlotBytes) {
      slot = large_tier_.pop();
      tier_bytes = LargeSlotBytes;
    }

    if (slot == nullptr) {
      ++telemetry_.allocation_failures;
      return nullptr;
    }

    ++telemetry_.active_frames;
    ++telemetry_.total_allocations;
    telemetry_.active_bytes += tier_bytes;
    if (telemetry_.active_frames > telemetry_.peak_active_frames) {
      telemetry_.peak_active_frames = telemetry_.active_frames;
    }
    return slot;
  }

  void deallocate_frame(void* frame_ptr,
                        [[maybe_unused]] std::size_t allocated_bytes) noexcept override {
    if (frame_ptr == nullptr) {
      return;
    }
    foundation::ScopedInterruptLock guard(lock_);
    std::size_t released_bytes = 0;
    if (small_tier_.owns(frame_ptr)) {
      small_tier_.push(frame_ptr);
      released_bytes = SmallSlotBytes;
    } else if (medium_tier_.owns(frame_ptr)) {
      medium_tier_.push(frame_ptr);
      released_bytes = MediumSlotBytes;
    } else if (large_tier_.owns(frame_ptr)) {
      large_tier_.push(frame_ptr);
      released_bytes = LargeSlotBytes;
    } else {
      return;
    }

    if (telemetry_.active_frames > 0) {
      --telemetry_.active_frames;
    }
    if (telemetry_.active_bytes >= released_bytes) {
      telemetry_.active_bytes -= released_bytes;
    }
  }

  [[nodiscard]] bool owns_frame(const void* frame_ptr) const noexcept override {
    return small_tier_.owns(frame_ptr) || medium_tier_.owns(frame_ptr) ||
           large_tier_.owns(frame_ptr);
  }

  [[nodiscard]] CoroutineFramePoolTelemetry telemetry() const noexcept override {
    foundation::ScopedInterruptLock guard(lock_);
    return telemetry_;
  }

 private:
  struct FreeSlotNode {
    FreeSlotNode* next{nullptr};
  };

  template <std::size_t SlotBytes, std::size_t SlotCount>
  struct FixedSlabTier {
    alignas(std::max_align_t) std::array<std::array<std::byte, SlotBytes>, SlotCount> storage{};
    FreeSlotNode* free_head{nullptr};

    void reset() noexcept {
      free_head = nullptr;
      for (std::size_t idx = SlotCount; idx > 0; --idx) {
        auto* node = reinterpret_cast<FreeSlotNode*>(storage[idx - 1].data());
        node->next = free_head;
        free_head = node;
      }
    }

    [[nodiscard]] void* pop() noexcept {
      if (free_head == nullptr) {
        return nullptr;
      }
      FreeSlotNode* node = free_head;
      free_head = node->next;
      node->next = nullptr;
      return static_cast<void*>(node);
    }

    void push(void* raw) noexcept {
      auto* node = static_cast<FreeSlotNode*>(raw);
      node->next = free_head;
      free_head = node;
    }

    [[nodiscard]] bool owns(const void* raw) const noexcept {
      const auto base = reinterpret_cast<std::uintptr_t>(storage.data());
      const auto addr = reinterpret_cast<std::uintptr_t>(raw);
      const std::size_t span_bytes = SlotBytes * SlotCount;
      return addr >= base && addr < (base + span_bytes) && ((addr - base) % SlotBytes) == 0;
    }
  };

  mutable foundation::InterruptSafeSpinLock lock_{};
  FixedSlabTier<SmallSlotBytes, SmallSlotCount> small_tier_{};
  FixedSlabTier<MediumSlotBytes, MediumSlotCount> medium_tier_{};
  FixedSlabTier<LargeSlotBytes, LargeSlotCount> large_tier_{};
  CoroutineFramePoolTelemetry telemetry_{};
};

/// @brief External-buffer fixed-block coroutine arena (e.g., backed by a World1 PSRAM slice).
class CoroutineArenaPool final : public ICoroutineFrameAllocator {
 public:
  CoroutineArenaPool() noexcept = default;
  CoroutineArenaPool(const CoroutineArenaPool&) = delete;
  CoroutineArenaPool& operator=(const CoroutineArenaPool&) = delete;

  [[nodiscard]] foundation::Status initialize(std::span<std::byte> backing_buffer,
                                              std::size_t slot_size_bytes) noexcept {
    if (backing_buffer.empty() || slot_size_bytes < 64 ||
        (slot_size_bytes % alignof(std::max_align_t)) != 0) {
      return foundation::StatusCode::InvalidAlignment;
    }
    const auto raw_addr = reinterpret_cast<std::uintptr_t>(backing_buffer.data());
    const auto aligned_addr = foundation::align_up(raw_addr, alignof(std::max_align_t));
    const std::size_t align_pad = aligned_addr - raw_addr;
    if (backing_buffer.size() <= align_pad + slot_size_bytes) {
      return foundation::StatusCode::BufferTooSmall;
    }

    foundation::ScopedInterruptLock guard(lock_);
    base_ptr_ = backing_buffer.data() + align_pad;
    slot_bytes_ = slot_size_bytes;
    slot_count_ = (backing_buffer.size() - align_pad) / slot_size_bytes;
    free_head_ = nullptr;
    for (std::size_t idx = slot_count_; idx > 0; --idx) {
      auto* node = reinterpret_cast<FreeNode*>(base_ptr_ + ((idx - 1) * slot_bytes_));
      node->next = free_head_;
      free_head_ = node;
    }
    telemetry_ = CoroutineFramePoolTelemetry{slot_count_ * slot_bytes_, 0, 0, 0, 0, 0};
    return foundation::Status::ok();
  }

  [[nodiscard]] void* allocate_frame(std::size_t requested_bytes) noexcept override {
    foundation::ScopedInterruptLock guard(lock_);
    if (requested_bytes == 0 || requested_bytes > slot_bytes_ || free_head_ == nullptr) {
      ++telemetry_.allocation_failures;
      return nullptr;
    }
    FreeNode* node = free_head_;
    free_head_ = node->next;
    node->next = nullptr;
    ++telemetry_.active_frames;
    ++telemetry_.total_allocations;
    telemetry_.active_bytes += slot_bytes_;
    if (telemetry_.active_frames > telemetry_.peak_active_frames) {
      telemetry_.peak_active_frames = telemetry_.active_frames;
    }
    return static_cast<void*>(node);
  }

  void deallocate_frame(void* frame_ptr,
                        [[maybe_unused]] std::size_t allocated_bytes) noexcept override {
    if (!owns_frame(frame_ptr)) {
      return;
    }
    foundation::ScopedInterruptLock guard(lock_);
    auto* node = static_cast<FreeNode*>(frame_ptr);
    node->next = free_head_;
    free_head_ = node;
    if (telemetry_.active_frames > 0) {
      --telemetry_.active_frames;
    }
    if (telemetry_.active_bytes >= slot_bytes_) {
      telemetry_.active_bytes -= slot_bytes_;
    }
  }

  [[nodiscard]] bool owns_frame(const void* frame_ptr) const noexcept override {
    if (base_ptr_ == nullptr || slot_bytes_ == 0 || frame_ptr == nullptr) {
      return false;
    }
    const auto base = reinterpret_cast<std::uintptr_t>(base_ptr_);
    const auto addr = reinterpret_cast<std::uintptr_t>(frame_ptr);
    const std::size_t total_span = slot_bytes_ * slot_count_;
    return addr >= base && addr < (base + total_span) && ((addr - base) % slot_bytes_) == 0;
  }

  [[nodiscard]] CoroutineFramePoolTelemetry telemetry() const noexcept override {
    foundation::ScopedInterruptLock guard(lock_);
    return telemetry_;
  }

 private:
  struct FreeNode {
    FreeNode* next{nullptr};
  };

  mutable foundation::InterruptSafeSpinLock lock_{};
  std::byte* base_ptr_{nullptr};
  std::size_t slot_bytes_{0};
  std::size_t slot_count_{0};
  FreeNode* free_head_{nullptr};
  CoroutineFramePoolTelemetry telemetry_{};
};

struct ExecutorContinuationTag {};

/// @brief Intrusive zero-allocation continuation node embedded directly in coroutine awaiters.
struct ScheduledContinuationNode : public foundation::IntrusiveListNode<ExecutorContinuationTag> {
  std::coroutine_handle<> continuation{};
  std::uint8_t priority{0};
};

/// @brief Abstract cooperative event-loop executor driving stackless C++20 coroutines.
class IAsyncExecutor {
 public:
  virtual ~IAsyncExecutor() = default;

  virtual void enqueue_node(ScheduledContinuationNode& node) noexcept = 0;

  [[nodiscard]] virtual foundation::Status post_handle(
      std::coroutine_handle<> continuation_handle) noexcept = 0;

  [[nodiscard]] virtual ICoroutineFrameAllocator& frame_allocator() noexcept = 0;

  [[nodiscard]] virtual std::size_t drain_ready(std::size_t max_continuations = 64) noexcept = 0;

  [[nodiscard]] virtual std::size_t pending_continuations() const noexcept = 0;

  virtual void request_stop() noexcept = 0;
  [[nodiscard]] virtual bool is_stop_requested() const noexcept = 0;

  // Awaitable yielding execution back to this executor's ready queue (zero heap allocation).
  class YieldAwaitable {
   public:
    explicit constexpr YieldAwaitable(IAsyncExecutor& target_executor,
                                      std::uint8_t target_priority = 0) noexcept
        : executor_(target_executor), priority_(target_priority) {}

    [[nodiscard]] constexpr bool await_ready() const noexcept { return false; }

    void await_suspend(std::coroutine_handle<> awaiting_coroutine) noexcept {
      node_.continuation = awaiting_coroutine;
      node_.priority = priority_;
      executor_.enqueue_node(node_);
    }

    constexpr void await_resume() const noexcept {}

   private:
    IAsyncExecutor& executor_;
    std::uint8_t priority_{0};
    ScheduledContinuationNode node_{};
  };

  [[nodiscard]] constexpr YieldAwaitable schedule(std::uint8_t priority = 0) noexcept {
    return YieldAwaitable{*this, priority};
  }
};

inline void resume_or_enqueue(IAsyncExecutor* target_executor,
                              ScheduledContinuationNode& intrusive_node,
                              std::coroutine_handle<> handle_to_resume) noexcept {
  if (!handle_to_resume) {
    return;
  }
  if (target_executor != nullptr) {
    intrusive_node.continuation = handle_to_resume;
    target_executor->enqueue_node(intrusive_node);
  } else {
    handle_to_resume.resume();
  }
}

/// @brief Zero-heap cooperative executor pairing an intrusive queue and lock-free handle ring.
template <std::size_t PostedHandleCapacity = 64>
class CooperativeExecutor final : public IAsyncExecutor {
 public:
  explicit CooperativeExecutor(ICoroutineFrameAllocator& backing_pool) noexcept
      : frame_pool_(backing_pool) {}

  CooperativeExecutor(const CooperativeExecutor&) = delete;
  CooperativeExecutor& operator=(const CooperativeExecutor&) = delete;

  void enqueue_node(ScheduledContinuationNode& node) noexcept override {
    foundation::ScopedInterruptLock guard(queue_lock_);
    intrusive_ready_queue_.push_back(node);
  }

  [[nodiscard]] foundation::Status post_handle(
      std::coroutine_handle<> continuation_handle) noexcept override {
    if (!continuation_handle) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (stop_requested_.load(std::memory_order_acquire)) {
      return foundation::StatusCode::Canceled;
    }
    if (!posted_handles_.try_push(continuation_handle.address())) {
      return foundation::StatusCode::QueueFull;
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] ICoroutineFrameAllocator& frame_allocator() noexcept override {
    return frame_pool_;
  }

  [[nodiscard]] std::size_t drain_ready(std::size_t max_continuations = 64) noexcept override {
    ScopedCoroutineFrameAllocator active_pool_guard(frame_pool_);
    std::size_t executed = 0;

    while (executed < max_continuations && !stop_requested_.load(std::memory_order_acquire)) {
      std::coroutine_handle<> next_handle{};
      {
        foundation::ScopedInterruptLock guard(queue_lock_);
        ScheduledContinuationNode* node = intrusive_ready_queue_.pop_front();
        if (node != nullptr) {
          next_handle = node->continuation;
          node->continuation = nullptr;
        }
      }

      if (!next_handle) {
        void* raw_addr = nullptr;
        if (posted_handles_.try_pop(raw_addr) && raw_addr != nullptr) {
          next_handle = std::coroutine_handle<>::from_address(raw_addr);
        }
      }

      if (!next_handle) {
        break;
      }

      if (!next_handle.done()) {
        next_handle.resume();
      }
      ++executed;
    }
    return executed;
  }

  [[nodiscard]] std::size_t pending_continuations() const noexcept override {
    foundation::ScopedInterruptLock guard(queue_lock_);
    return intrusive_ready_queue_.size() + posted_handles_.available_to_read();
  }

  void request_stop() noexcept override {
    stop_requested_.store(true, std::memory_order_release);
  }

  [[nodiscard]] bool is_stop_requested() const noexcept override {
    return stop_requested_.load(std::memory_order_acquire);
  }

 private:
  ICoroutineFrameAllocator& frame_pool_;
  mutable foundation::InterruptSafeSpinLock queue_lock_{};
  foundation::IntrusiveList<ScheduledContinuationNode, ExecutorContinuationTag>
      intrusive_ready_queue_{};
  foundation::LockFreeRingBuffer<void*, PostedHandleCapacity> posted_handles_{};
  std::atomic<bool> stop_requested_{false};
};

}  // namespace gbx::coroutines
