/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Coroutines)
 * Module: GbxCoroutines
 * File:   AsyncChannel.hpp
 *
 * Bounded fixed-capacity MPMC coroutine channel with inline manual-lifetime ring storage
 * and zero-heap intrusive sender/receiver waiter queues. Supports move-only and
 * non-default-constructible types; SpinLock-protected (task-context safe, not ISR-safe).
 */

#pragma once

#include <coroutine>
#include <cstddef>
#include <new>
#include <type_traits>
#include <utility>

#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"

namespace gbx::coroutines {

struct AsyncChannelSenderTag {};
struct AsyncChannelReceiverTag {};

/// @brief Bounded fixed-capacity MPMC coroutine channel (`co_await send`, `co_await receive`, `close`).
/// Uses manual-lifetime inline ring storage and zero-heap intrusive waiter queues.
template <typename ElementType, std::size_t Capacity>
class AsyncChannel {
  static_assert(Capacity > 0, "AsyncChannel Capacity must be >= 1");
  static_assert(!std::is_reference_v<ElementType>, "AsyncChannel requires a value ElementType");

 public:
  struct SendWaiterNode : public foundation::IntrusiveListNode<AsyncChannelSenderTag> {
    foundation::Optional<ElementType> pending_item{};
    foundation::Status completion_status{foundation::StatusCode::Ok};
    std::coroutine_handle<> awaiting_coroutine{};
    IAsyncExecutor* resume_executor{nullptr};
    ScheduledContinuationNode executor_node{};
    bool queued{false};
  };

  struct ReceiveWaiterNode : public foundation::IntrusiveListNode<AsyncChannelReceiverTag> {
    foundation::Optional<ElementType> delivered_item{};
    foundation::Status completion_status{foundation::StatusCode::PeerClosed};
    std::coroutine_handle<> awaiting_coroutine{};
    IAsyncExecutor* resume_executor{nullptr};
    ScheduledContinuationNode executor_node{};
    bool queued{false};
  };

  /// @brief Awaitable returned by `send()`, suspending until queued or directly handed off.
  class SendAwaitable {
   public:
    SendAwaitable(AsyncChannel& target_channel, ElementType&& item_to_send,
                  IAsyncExecutor* affinity_executor = nullptr) noexcept
        : channel_(target_channel), executor_(affinity_executor) {
      waiter_.pending_item.emplace(std::move(item_to_send));
    }

    SendAwaitable(const SendAwaitable&) = delete;
    SendAwaitable& operator=(const SendAwaitable&) = delete;

    ~SendAwaitable() noexcept { channel_.cancel_send_waiter(waiter_); }

    [[nodiscard]] bool await_ready() noexcept { return channel_.try_complete_send_fast(waiter_); }

    [[nodiscard]] bool await_suspend(std::coroutine_handle<> awaiting_handle) noexcept {
      waiter_.awaiting_coroutine = awaiting_handle;
      waiter_.resume_executor = executor_;
      return channel_.enqueue_or_complete_send(waiter_);
    }

    [[nodiscard]] foundation::Status await_resume() const noexcept {
      return waiter_.completion_status;
    }

   private:
    AsyncChannel& channel_;
    IAsyncExecutor* executor_{nullptr};
    SendWaiterNode waiter_{};
  };

  /// @brief Awaitable returned by `receive()`, suspending until an item arrives or channel closes.
  class ReceiveAwaitable {
   public:
    explicit ReceiveAwaitable(AsyncChannel& target_channel,
                              IAsyncExecutor* affinity_executor = nullptr) noexcept
        : channel_(target_channel), executor_(affinity_executor) {}

    ReceiveAwaitable(const ReceiveAwaitable&) = delete;
    ReceiveAwaitable& operator=(const ReceiveAwaitable&) = delete;

    ~ReceiveAwaitable() noexcept { channel_.cancel_receive_waiter(waiter_); }

    [[nodiscard]] bool await_ready() noexcept {
      return channel_.try_complete_receive_fast(waiter_);
    }

    [[nodiscard]] bool await_suspend(std::coroutine_handle<> awaiting_handle) noexcept {
      waiter_.awaiting_coroutine = awaiting_handle;
      waiter_.resume_executor = executor_;
      return channel_.enqueue_or_complete_receive(waiter_);
    }

    [[nodiscard]] foundation::Expected<ElementType> await_resume() noexcept {
      if (waiter_.delivered_item.has_value()) {
        return std::move(waiter_.delivered_item).value();
      }
      return waiter_.completion_status;
    }

   private:
    AsyncChannel& channel_;
    IAsyncExecutor* executor_{nullptr};
    ReceiveWaiterNode waiter_{};
  };

  constexpr AsyncChannel() noexcept = default;
  AsyncChannel(const AsyncChannel&) = delete;
  AsyncChannel& operator=(const AsyncChannel&) = delete;

  ~AsyncChannel() noexcept {
    close();
    foundation::ScopedLock guard(lock_);
    while (count_ > 0) {
      slot_ptr(head_)->~ElementType();
      head_ = (head_ + 1) % Capacity;
      --count_;
    }
  }

  [[nodiscard]] static constexpr std::size_t capacity() noexcept { return Capacity; }

  [[nodiscard]] std::size_t size() const noexcept {
    foundation::ScopedLock guard(lock_);
    return count_;
  }

  [[nodiscard]] bool empty() const noexcept {
    foundation::ScopedLock guard(lock_);
    return count_ == 0;
  }

  [[nodiscard]] bool full() const noexcept {
    foundation::ScopedLock guard(lock_);
    return count_ == Capacity;
  }

  [[nodiscard]] bool is_closed() const noexcept {
    foundation::ScopedLock guard(lock_);
    return closed_;
  }

  [[nodiscard]] foundation::Status try_send(const ElementType& item_value) noexcept
      requires(std::is_copy_constructible_v<ElementType>) {
    ElementType copy(item_value);
    return try_send(std::move(copy));
  }

  /// @brief Attempts a non-blocking send, returning QueueFull or PeerClosed on failure.
  [[nodiscard]] foundation::Status try_send(ElementType&& item_value) noexcept {
    ReceiveWaiterNode* waiting_receiver = nullptr;
    {
      foundation::ScopedLock guard(lock_);
      if (closed_) {
        return foundation::StatusCode::PeerClosed;
      }
      waiting_receiver = receive_waiters_.pop_front();
      if (waiting_receiver != nullptr) {
        waiting_receiver->queued = false;
        waiting_receiver->delivered_item.emplace(std::move(item_value));
        waiting_receiver->completion_status = foundation::Status::ok();
      } else {
        if (count_ >= Capacity) {
          return foundation::StatusCode::QueueFull;
        }
        push_ring_unlocked(std::move(item_value));
      }
    }

    if (waiting_receiver != nullptr) {
      wake_receiver(*waiting_receiver);
    }
    return foundation::Status::ok();
  }

  /// @brief Attempts a non-blocking receive, returning QueueEmpty or PeerClosed when drained.
  [[nodiscard]] foundation::Expected<ElementType> try_receive() noexcept {
    SendWaiterNode* waiting_sender = nullptr;
    foundation::Optional<ElementType> extracted{};
    foundation::Status empty_status{foundation::StatusCode::QueueEmpty};

    {
      foundation::ScopedLock guard(lock_);
      if (count_ > 0) {
        extracted.emplace(pop_ring_unlocked());
        waiting_sender = send_waiters_.pop_front();
        if (waiting_sender != nullptr) {
          waiting_sender->queued = false;
          push_ring_unlocked(std::move(waiting_sender->pending_item).value());
          waiting_sender->pending_item.reset();
          waiting_sender->completion_status = foundation::Status::ok();
        }
      } else if (closed_) {
        empty_status = foundation::StatusCode::PeerClosed;
      }
    }

    if (waiting_sender != nullptr) {
      wake_sender(*waiting_sender);
    }
    if (extracted.has_value()) {
      return std::move(extracted).value();
    }
    return empty_status;
  }

  [[nodiscard]] SendAwaitable send(const ElementType& item_value,
                                   IAsyncExecutor* affinity_executor = nullptr) noexcept
      requires(std::is_copy_constructible_v<ElementType>) {
    ElementType copy(item_value);
    return SendAwaitable{*this, std::move(copy), affinity_executor};
  }

  [[nodiscard]] SendAwaitable send(ElementType&& item_value,
                                   IAsyncExecutor* affinity_executor = nullptr) noexcept {
    return SendAwaitable{*this, std::move(item_value), affinity_executor};
  }

  [[nodiscard]] ReceiveAwaitable receive(IAsyncExecutor* affinity_executor = nullptr) noexcept {
    return ReceiveAwaitable{*this, affinity_executor};
  }

  /// @brief Closes permanently; buffered items stay readable while waiters wake with PeerClosed.
  void close() noexcept {
    foundation::IntrusiveList<SendWaiterNode, AsyncChannelSenderTag> aborted_senders{};
    foundation::IntrusiveList<ReceiveWaiterNode, AsyncChannelReceiverTag> aborted_receivers{};

    {
      foundation::ScopedLock guard(lock_);
      if (closed_) {
        return;
      }
      closed_ = true;

      while (SendWaiterNode* sender = send_waiters_.pop_front()) {
        sender->queued = false;
        sender->pending_item.reset();
        sender->completion_status = foundation::StatusCode::PeerClosed;
        aborted_senders.push_back(*sender);
      }

      while (ReceiveWaiterNode* receiver = receive_waiters_.pop_front()) {
        receiver->queued = false;
        receiver->completion_status = foundation::StatusCode::PeerClosed;
        aborted_receivers.push_back(*receiver);
      }
    }

    while (SendWaiterNode* sender = aborted_senders.pop_front()) {
      wake_sender(*sender);
    }
    while (ReceiveWaiterNode* receiver = aborted_receivers.pop_front()) {
      wake_receiver(*receiver);
    }
  }

 private:
  [[nodiscard]] ElementType* slot_ptr(std::size_t slot_index) noexcept {
    return std::launder(reinterpret_cast<ElementType*>(ring_storage_) + slot_index);
  }

  void push_ring_unlocked(ElementType&& item_value) noexcept {
    ::new (slot_ptr(tail_)) ElementType(std::move(item_value));
    tail_ = (tail_ + 1) % Capacity;
    ++count_;
  }

  [[nodiscard]] ElementType pop_ring_unlocked() noexcept {
    ElementType* front_slot = slot_ptr(head_);
    ElementType moved_out(std::move(*front_slot));
    front_slot->~ElementType();
    head_ = (head_ + 1) % Capacity;
    --count_;
    return moved_out;
  }

  static void wake_sender(SendWaiterNode& sender) noexcept {
    const std::coroutine_handle<> handle_to_resume = sender.awaiting_coroutine;
    sender.awaiting_coroutine = nullptr;
    resume_or_enqueue(sender.resume_executor, sender.executor_node, handle_to_resume);
  }

  static void wake_receiver(ReceiveWaiterNode& receiver) noexcept {
    const std::coroutine_handle<> handle_to_resume = receiver.awaiting_coroutine;
    receiver.awaiting_coroutine = nullptr;
    resume_or_enqueue(receiver.resume_executor, receiver.executor_node, handle_to_resume);
  }

  [[nodiscard]] bool try_complete_send_fast(SendWaiterNode& sender) noexcept {
    ReceiveWaiterNode* waiting_receiver = nullptr;
    {
      foundation::ScopedLock guard(lock_);
      if (closed_) {
        sender.pending_item.reset();
        sender.completion_status = foundation::StatusCode::PeerClosed;
        return true;
      }
      waiting_receiver = receive_waiters_.pop_front();
      if (waiting_receiver != nullptr) {
        waiting_receiver->queued = false;
        waiting_receiver->delivered_item.emplace(std::move(sender.pending_item).value());
        sender.pending_item.reset();
        waiting_receiver->completion_status = foundation::Status::ok();
        sender.completion_status = foundation::Status::ok();
      } else if (count_ < Capacity) {
        push_ring_unlocked(std::move(sender.pending_item).value());
        sender.pending_item.reset();
        sender.completion_status = foundation::Status::ok();
        return true;
      } else {
        return false;
      }
    }

    wake_receiver(*waiting_receiver);
    return true;
  }

  [[nodiscard]] bool enqueue_or_complete_send(SendWaiterNode& sender) noexcept {
    ReceiveWaiterNode* waiting_receiver = nullptr;
    {
      foundation::ScopedLock guard(lock_);
      if (closed_) {
        sender.pending_item.reset();
        sender.completion_status = foundation::StatusCode::PeerClosed;
        return false;
      }
      waiting_receiver = receive_waiters_.pop_front();
      if (waiting_receiver != nullptr) {
        waiting_receiver->queued = false;
        waiting_receiver->delivered_item.emplace(std::move(sender.pending_item).value());
        sender.pending_item.reset();
        waiting_receiver->completion_status = foundation::Status::ok();
        sender.completion_status = foundation::Status::ok();
      } else if (count_ < Capacity) {
        push_ring_unlocked(std::move(sender.pending_item).value());
        sender.pending_item.reset();
        sender.completion_status = foundation::Status::ok();
        return false;
      } else {
        sender.queued = true;
        send_waiters_.push_back(sender);
        return true;
      }
    }

    wake_receiver(*waiting_receiver);
    return false;
  }

  [[nodiscard]] bool try_complete_receive_fast(ReceiveWaiterNode& receiver) noexcept {
    SendWaiterNode* waiting_sender = nullptr;
    {
      foundation::ScopedLock guard(lock_);
      if (count_ > 0) {
        receiver.delivered_item.emplace(pop_ring_unlocked());
        receiver.completion_status = foundation::Status::ok();
        waiting_sender = send_waiters_.pop_front();
        if (waiting_sender != nullptr) {
          waiting_sender->queued = false;
          push_ring_unlocked(std::move(waiting_sender->pending_item).value());
          waiting_sender->pending_item.reset();
          waiting_sender->completion_status = foundation::Status::ok();
        }
      } else if (closed_) {
        receiver.completion_status = foundation::StatusCode::PeerClosed;
        return true;
      } else {
        return false;
      }
    }

    if (waiting_sender != nullptr) {
      wake_sender(*waiting_sender);
    }
    return true;
  }

  [[nodiscard]] bool enqueue_or_complete_receive(ReceiveWaiterNode& receiver) noexcept {
    SendWaiterNode* waiting_sender = nullptr;
    {
      foundation::ScopedLock guard(lock_);
      if (count_ > 0) {
        receiver.delivered_item.emplace(pop_ring_unlocked());
        receiver.completion_status = foundation::Status::ok();
        waiting_sender = send_waiters_.pop_front();
        if (waiting_sender != nullptr) {
          waiting_sender->queued = false;
          push_ring_unlocked(std::move(waiting_sender->pending_item).value());
          waiting_sender->pending_item.reset();
          waiting_sender->completion_status = foundation::Status::ok();
        }
      } else if (closed_) {
        receiver.completion_status = foundation::StatusCode::PeerClosed;
        return false;
      } else {
        receiver.queued = true;
        receive_waiters_.push_back(receiver);
        return true;
      }
    }

    if (waiting_sender != nullptr) {
      wake_sender(*waiting_sender);
    }
    return false;
  }

  void cancel_send_waiter(SendWaiterNode& sender) noexcept {
    foundation::ScopedLock guard(lock_);
    if (sender.queued) {
      send_waiters_.remove(sender);
      sender.queued = false;
      sender.awaiting_coroutine = nullptr;
      sender.pending_item.reset();
    }
  }

  void cancel_receive_waiter(ReceiveWaiterNode& receiver) noexcept {
    foundation::ScopedLock guard(lock_);
    if (receiver.queued) {
      receive_waiters_.remove(receiver);
      receiver.queued = false;
      receiver.awaiting_coroutine = nullptr;
    }
  }

  mutable foundation::SpinLock lock_{};
  alignas(ElementType) std::byte ring_storage_[sizeof(ElementType) * Capacity]{};
  std::size_t head_{0};
  std::size_t tail_{0};
  std::size_t count_{0};
  bool closed_{false};
  foundation::IntrusiveList<SendWaiterNode, AsyncChannelSenderTag> send_waiters_{};
  foundation::IntrusiveList<ReceiveWaiterNode, AsyncChannelReceiverTag> receive_waiters_{};
};

}  // namespace gbx::coroutines
