/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Messaging)
 * Module: GbxKernelMessaging
 * File:   AsyncChannelObject.hpp
 *
 * Asynchronous buffered IPC channel backed by fixed slab pools and intrusive
 * packet queues. Inline payloads avoid extra allocation; larger messages up
 * to GBX_CHANNEL_MAX_ASYNC_MESSAGE_BYTES draw from KernelSlabAllocator.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/Status.h"
#include "gbx/Kernel/Abi/Core/WaitSet.h"
#include "gbx/Kernel/Abi/Messaging/MessageChannel.h"
#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/ReferenceCounted.hpp"
#include "gbx/Foundation/ScatterBuffer.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/Architecture/SystemCallTrampoline.hpp"
#include "gbx/Kernel/Messaging/SynchronousEndpoint.hpp"
#include "gbx/Kernel/ProcessManagement/HandleTable.hpp"
#include "gbx/Kernel/ProcessManagement/KernelObject.hpp"
#include "gbx/Kernel/ProcessManagement/Process.hpp"
#include "gbx/MemoryManagement/KernelObjectPool.hpp"

namespace gbx::kernel::messaging {

struct AsyncPacketQueueTag {};

/// Slab-backed queued message node inside an AsyncChannelObject directional queue.
/// Small payloads (<= 64 bytes) reside inline with zero extra slab allocation; larger payloads
/// up to GBX_CHANNEL_MAX_ASYNC_MESSAGE_BYTES (2048 bytes) use a KernelSlabAllocator block.
struct AsyncMessagePacket : public foundation::IntrusiveListNode<AsyncPacketQueueTag> {
  static constexpr std::size_t kInlinePayloadBytes = 64;

  GbxMessageHeader header{};
  GbxProcessId sender_process_id{0};
  GbxMonotonicNanoseconds timestamp_ns{0};
  std::uint32_t payload_bytes{0};
  std::uint16_t handle_count{0};
  void* external_slab_payload{nullptr};
  std::array<std::uint8_t, kInlinePayloadBytes> inline_payload{};
  std::array<process::ResolvedHandle, GBX_CHANNEL_MAX_TRANSFERRED_HANDLES> handles{};

  [[nodiscard]] std::uint8_t* writable_payload_data() noexcept {
    return (external_slab_payload != nullptr) ? static_cast<std::uint8_t*>(external_slab_payload)
                                              : inline_payload.data();
  }

  [[nodiscard]] const std::uint8_t* payload_data() const noexcept {
    return (external_slab_payload != nullptr)
               ? static_cast<const std::uint8_t*>(external_slab_payload)
               : inline_payload.data();
  }

  void release_handles() noexcept {
    for (std::size_t index = 0; index < handle_count; ++index) {
      handles[index].object.reset();
      handles[index].rights = GBX_RIGHT_NONE;
    }
    handle_count = 0;
  }
};

class AsyncChannelObject;
class AsyncChannelSharedCore;

// Type-erased deterministic SRAM allocator interface backing AsyncChannelObject pairs so channel
// objects remain non-templated KernelObjects regardless of configured pool capacities.
class IAsyncChannelSlabPool {
 public:
  virtual ~IAsyncChannelSlabPool() = default;

  [[nodiscard]] virtual AsyncMessagePacket* allocate_packet(std::size_t payload_bytes) noexcept = 0;
  virtual void free_packet(AsyncMessagePacket* packet) noexcept = 0;

  [[nodiscard]] virtual AsyncChannelSharedCore* create_shared_core(
      const GbxAsyncChannelCreateOptions& options) noexcept = 0;
  virtual void destroy_shared_core(AsyncChannelSharedCore* core) noexcept = 0;

  [[nodiscard]] virtual AsyncChannelObject* create_endpoint_object(
      GbxKernelObjectId object_id, std::uint8_t side,
      foundation::ReferencePointer<AsyncChannelSharedCore> shared_core) noexcept = 0;
  virtual void destroy_endpoint_object(AsyncChannelObject* endpoint) noexcept = 0;
};

// Shared bidirectional coordination core held by both peer endpoints of a Zircon-style Channel.
// Uses a single InterruptSafeSpinLock for both directional queues to eliminate AB-BA lock
// inversion during simultaneous cross-core writes and peer closure.
class AsyncChannelSharedCore final
    : public foundation::ReferenceCounted<AsyncChannelSharedCore> {
 public:
  struct DirectionQueue {
    foundation::IntrusiveList<AsyncMessagePacket, AsyncPacketQueueTag> packets{};
    std::uint32_t queued_messages{0};
    std::uint32_t queued_bytes{0};
    std::uint32_t queued_handles{0};
    std::uint64_t total_messages_sent{0};
    std::uint64_t total_messages_received{0};
    std::uint64_t quota_rejections{0};
  };

  AsyncChannelSharedCore(IAsyncChannelSlabPool& pool,
                         const GbxAsyncChannelCreateOptions& options) noexcept
      : pool_(pool), options_(normalize_options(options)) {}

  [[nodiscard]] static GbxAsyncChannelCreateOptions normalize_options(
      const GbxAsyncChannelCreateOptions& raw) noexcept {
    GbxAsyncChannelCreateOptions out = raw;
    out.struct_size = sizeof(GbxAsyncChannelCreateOptions);
    if (out.max_queued_messages == 0U) {
      out.max_queued_messages = GBX_CHANNEL_DEFAULT_ASYNC_MAX_MESSAGES;
    }
    if (out.max_queued_bytes == 0U) {
      out.max_queued_bytes = GBX_CHANNEL_DEFAULT_ASYNC_MAX_BYTES;
    }
    if (out.max_queued_handles == 0U) {
      out.max_queued_handles = GBX_CHANNEL_DEFAULT_ASYNC_MAX_HANDLES;
    }
    return out;
  }

  [[nodiscard]] IAsyncChannelSlabPool& pool() noexcept { return pool_; }
  [[nodiscard]] const GbxAsyncChannelCreateOptions& options() const noexcept { return options_; }
  [[nodiscard]] foundation::InterruptSafeSpinLock& lock() noexcept { return lock_; }

  [[nodiscard]] DirectionQueue& inbound_for(std::uint8_t side) noexcept {
    return inbound_queues_[side & 1U];
  }
  [[nodiscard]] const DirectionQueue& inbound_for(std::uint8_t side) const noexcept {
    return inbound_queues_[side & 1U];
  }

  [[nodiscard]] bool is_side_open(std::uint8_t side) const noexcept {
    return side_open_[side & 1U];
  }
  void set_side_endpoint(std::uint8_t side, AsyncChannelObject* endpoint, bool open) noexcept {
    endpoints_[side & 1U] = endpoint;
    side_open_[side & 1U] = open;
  }
  [[nodiscard]] AsyncChannelObject* endpoint_for(std::uint8_t side) const noexcept {
    return endpoints_[side & 1U];
  }

  [[nodiscard]] bool queue_has_write_headroom(const DirectionQueue& queue) const noexcept {
    return queue.queued_messages < options_.max_queued_messages &&
           queue.queued_bytes < options_.max_queued_bytes &&
           queue.queued_handles < options_.max_queued_handles;
  }

  void drain_direction_locked(std::uint8_t side) noexcept {
    DirectionQueue& queue = inbound_queues_[side & 1U];
    while (!queue.packets.empty()) {
      AsyncMessagePacket* packet = queue.packets.pop_front();
      if (packet != nullptr) {
        packet->release_handles();
        pool_.free_packet(packet);
      }
    }
    queue.queued_messages = 0;
    queue.queued_bytes = 0;
    queue.queued_handles = 0;
  }

  void destroy_self() noexcept {
    {
      foundation::ScopedInterruptLock guard(lock_);
      drain_direction_locked(0U);
      drain_direction_locked(1U);
    }
    pool_.destroy_shared_core(this);
  }

 private:
  mutable foundation::InterruptSafeSpinLock lock_{};
  IAsyncChannelSlabPool& pool_;
  GbxAsyncChannelCreateOptions options_{};
  std::array<DirectionQueue, 2> inbound_queues_{};
  std::array<AsyncChannelObject*, 2> endpoints_{nullptr, nullptr};
  std::array<bool, 2> side_open_{false, false};
};

// Zircon-style bidirectional asynchronous buffered Channel endpoint KernelObject.
// Maintains WaitSet-compatible GBX_SIGNAL_READABLE, GBX_SIGNAL_WRITABLE, and
// GBX_SIGNAL_PEER_CLOSED signals, bounded message/byte/handle quotas, and transactional
// capability handle transfer across process HandleTables.
class AsyncChannelObject final : public process::KernelObject {
 public:
  struct EndpointPair {
    foundation::ReferencePointer<AsyncChannelObject> first{};
    foundation::ReferencePointer<AsyncChannelObject> second{};
  };

  [[nodiscard]] static constexpr GbxAsyncChannelCreateOptions default_options() noexcept {
    GbxAsyncChannelCreateOptions options{};
    options.struct_size = sizeof(GbxAsyncChannelCreateOptions);
    options.max_queued_messages = GBX_CHANNEL_DEFAULT_ASYNC_MAX_MESSAGES;
    options.max_queued_bytes = GBX_CHANNEL_DEFAULT_ASYNC_MAX_BYTES;
    options.max_queued_handles = GBX_CHANNEL_DEFAULT_ASYNC_MAX_HANDLES;
    options.flags = GBX_ASYNC_CHANNEL_FLAG_NONE;
    return options;
  }

  static constexpr GbxHandleRights kDefaultEndpointRights =
      GBX_RIGHT_DUPLICATE | GBX_RIGHT_TRANSFER | GBX_RIGHT_READ | GBX_RIGHT_WRITE |
      GBX_RIGHT_WAIT | GBX_RIGHT_INSPECT;

  AsyncChannelObject(GbxKernelObjectId object_id, std::uint8_t side,
                     foundation::ReferencePointer<AsyncChannelSharedCore> shared_core) noexcept
      : KernelObject(object_id, GBX_OBJ_CHANNEL),
        side_(static_cast<std::uint8_t>(side & 1U)),
        shared_core_(std::move(shared_core)) {}

  ~AsyncChannelObject() override { close_endpoint(); }

  [[nodiscard]] static foundation::Expected<EndpointPair> create_pair(
      IAsyncChannelSlabPool& pool, GbxKernelObjectId first_object_id,
      GbxKernelObjectId second_object_id,
      const GbxAsyncChannelCreateOptions& options = default_options()) noexcept {
    if (first_object_id == 0U || second_object_id == 0U || first_object_id == second_object_id) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }

    AsyncChannelSharedCore* raw_core = pool.create_shared_core(options);
    if (raw_core == nullptr) {
      return foundation::Status{foundation::StatusCode::OutOfMemory};
    }
    auto core = foundation::ReferencePointer<AsyncChannelSharedCore>::adopt(raw_core);

    AsyncChannelObject* raw_first = pool.create_endpoint_object(first_object_id, 0U, core);
    if (raw_first == nullptr) {
      return foundation::Status{foundation::StatusCode::OutOfMemory};
    }
    auto first = foundation::ReferencePointer<AsyncChannelObject>::adopt(raw_first);

    AsyncChannelObject* raw_second = pool.create_endpoint_object(second_object_id, 1U, core);
    if (raw_second == nullptr) {
      first->detached_from_pair_ = true;
      return foundation::Status{foundation::StatusCode::OutOfMemory};
    }
    auto second = foundation::ReferencePointer<AsyncChannelObject>::adopt(raw_second);

    {
      foundation::ScopedInterruptLock guard(core->lock());
      core->set_side_endpoint(0U, first.get(), true);
      core->set_side_endpoint(1U, second.get(), true);
    }

    first->update_signals(GBX_SIGNAL_NONE, GBX_SIGNAL_WRITABLE);
    second->update_signals(GBX_SIGNAL_NONE, GBX_SIGNAL_WRITABLE);

    return EndpointPair{std::move(first), std::move(second)};
  }

  [[nodiscard]] static foundation::Expected<GbxChannelPairHandles> create_pair_in_process(
      process::Process& owner_process, IAsyncChannelSlabPool& pool,
      GbxKernelObjectId first_object_id, GbxKernelObjectId second_object_id,
      const GbxAsyncChannelCreateOptions& options = default_options(),
      GbxHandleRights rights = kDefaultEndpointRights) noexcept {
    auto pair = create_pair(pool, first_object_id, second_object_id, options);
    if (!pair) {
      return pair.error();
    }

    auto first_handle = owner_process.handle_table().insert(
        foundation::ReferencePointer<process::KernelObject>::adopt(pair->first.leak_raw()), rights);
    if (!first_handle) {
      pair->second->close_endpoint();
      return first_handle.error();
    }

    auto second_handle = owner_process.handle_table().insert(
        foundation::ReferencePointer<process::KernelObject>::adopt(pair->second.leak_raw()),
        rights);
    if (!second_handle) {
      (void)owner_process.handle_table().close(first_handle.value());
      return second_handle.error();
    }

    return GbxChannelPairHandles{first_handle.value(), second_handle.value()};
  }

  [[nodiscard]] std::uint8_t side() const noexcept { return side_; }
  [[nodiscard]] std::uint8_t peer_side() const noexcept {
    return static_cast<std::uint8_t>(1U - side_);
  }

  [[nodiscard]] bool is_peer_closed() const noexcept {
    if (!shared_core_) {
      return true;
    }
    foundation::ScopedInterruptLock guard(shared_core_->lock());
    return !shared_core_->is_side_open(peer_side());
  }

  // Enqueues an asynchronous message with scatter-gather payload and up to 8 attenuated capability
  // handles into the peer endpoint's inbound slab queue.
  [[nodiscard]] foundation::Status write_async(
      process::Process& sender_process, const GbxMessageHeader& header,
      std::span<const GbxConstScatterBuffer> scatter_buffers,
      std::span<const GbxTransferredHandle> handles, foundation::MonotonicTime now,
      const architecture::IUserMemoryAccess* sender_user_access = nullptr) noexcept {
    if (!shared_core_) {
      return foundation::StatusCode::InvalidState;
    }
    if (header.struct_size != sizeof(GbxMessageHeader)) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (handles.size() > GBX_CHANNEL_MAX_TRANSFERRED_HANDLES) {
      return foundation::StatusCode::TooManyHandles;
    }

    const auto total_bytes = ScatterTransferEngine::compute_total_bytes(scatter_buffers);
    if (!total_bytes) {
      return total_bytes.error();
    }
    if (*total_bytes > GBX_CHANNEL_MAX_ASYNC_MESSAGE_BYTES) {
      return foundation::StatusCode::MessageTooLarge;
    }

    {
      foundation::ScopedInterruptLock precheck_guard(shared_core_->lock());
      if (!shared_core_->is_side_open(side_) || !shared_core_->is_side_open(peer_side())) {
        return foundation::StatusCode::PeerClosed;
      }
      auto& peer_queue = shared_core_->inbound_for(peer_side());
      if (!can_enqueue_into_locked(peer_queue, *total_bytes, handles.size())) {
        ++peer_queue.quota_rejections;
        update_signals(GBX_SIGNAL_WRITABLE, GBX_SIGNAL_NONE);
        return foundation::StatusCode::QueueFull;
      }
    }

    HandleTransferEngine::ExtractedBatch extracted_handles{};
    if (!handles.empty()) {
      const foundation::Status extract_status = HandleTransferEngine::extract_from_sender(
          sender_process.handle_table(), handles, object_id(), extracted_handles);
      if (!extract_status) {
        return extract_status;
      }
      // Also prevent transferring the peer endpoint handle into itself.
      for (std::size_t index = 0; index < extracted_handles.count; ++index) {
        const auto* candidate = extracted_handles.items[index].object.get();
        if (candidate == this) {
          rollback_extracted_handles(sender_process, handles, extracted_handles);
          return foundation::StatusCode::InvalidArgument;
        }
      }
    }

    AsyncMessagePacket* packet = shared_core_->pool().allocate_packet(*total_bytes);
    if (packet == nullptr) {
      rollback_extracted_handles(sender_process, handles, extracted_handles);
      return foundation::StatusCode::OutOfMemory;
    }

    if (*total_bytes > 0) {
      const GbxScatterBuffer packet_destination{packet->writable_payload_data(), *total_bytes};
      const auto copied = ScatterTransferEngine::copy_window(
          scatter_buffers, 0U, std::span<const GbxScatterBuffer>{&packet_destination, 1U}, 0U,
          sender_user_access, nullptr);
      if (!copied) {
        shared_core_->pool().free_packet(packet);
        rollback_extracted_handles(sender_process, handles, extracted_handles);
        return copied.error();
      }
    }

    packet->header = header;
    packet->header.payload_bytes = static_cast<std::uint32_t>(*total_bytes);
    packet->header.handle_count = static_cast<std::uint16_t>(extracted_handles.count);
    packet->sender_process_id = sender_process.process_id();
    packet->timestamp_ns = now.nanoseconds();
    packet->payload_bytes = static_cast<std::uint32_t>(*total_bytes);
    packet->handle_count = static_cast<std::uint16_t>(extracted_handles.count);
    for (std::size_t index = 0; index < extracted_handles.count; ++index) {
      packet->handles[index] = std::move(extracted_handles.items[index]);
    }
    extracted_handles.count = 0;

    return commit_packet_to_peer(packet);
  }

  // Kernel-internal direct message & ResolvedHandle handoff (used by ServiceRegistry to deliver
  // a newly minted server endpoint handle into a service's accept channel without transiently
  // exposing the server handle inside the client process's HandleTable).
  [[nodiscard]] foundation::Status write_kernel_message(
      GbxProcessId sender_process_id, const GbxMessageHeader& header,
      foundation::ConstByteSpan payload, std::span<process::ResolvedHandle> kernel_handles,
      foundation::MonotonicTime now) noexcept {
    if (!shared_core_) {
      return foundation::StatusCode::InvalidState;
    }
    if (payload.size() > GBX_CHANNEL_MAX_ASYNC_MESSAGE_BYTES) {
      return foundation::StatusCode::MessageTooLarge;
    }
    if (kernel_handles.size() > GBX_CHANNEL_MAX_TRANSFERRED_HANDLES) {
      return foundation::StatusCode::TooManyHandles;
    }

    AsyncMessagePacket* packet = shared_core_->pool().allocate_packet(payload.size());
    if (packet == nullptr) {
      return foundation::StatusCode::OutOfMemory;
    }

    if (!payload.empty()) {
      std::memcpy(packet->writable_payload_data(), payload.data(), payload.size());
    }
    packet->header = header;
    packet->header.struct_size = sizeof(GbxMessageHeader);
    packet->header.payload_bytes = static_cast<std::uint32_t>(payload.size());
    packet->header.handle_count = static_cast<std::uint16_t>(kernel_handles.size());
    packet->sender_process_id = sender_process_id;
    packet->timestamp_ns = now.nanoseconds();
    packet->payload_bytes = static_cast<std::uint32_t>(payload.size());
    packet->handle_count = static_cast<std::uint16_t>(kernel_handles.size());
    for (std::size_t index = 0; index < kernel_handles.size(); ++index) {
      packet->handles[index] = std::move(kernel_handles[index]);
    }

    const foundation::Status status = commit_packet_to_peer(packet);
    if (!status) {
      // Restore handles back to caller span before freeing packet on failure.
      for (std::size_t index = 0; index < kernel_handles.size(); ++index) {
        kernel_handles[index] = std::move(packet->handles[index]);
      }
      packet->handle_count = 0;
      shared_core_->pool().free_packet(packet);
    }
    return status;
  }

  // Dequeues the next buffered packet, copies bytes into destination_buffers, installs transferred
  // handles into receiver_process.handle_table(), and updates READABLE/WRITABLE WaitSet signals.
  [[nodiscard]] foundation::Status read_async(
      process::Process& receiver_process, GbxMessageHeader* out_header,
      std::span<const GbxScatterBuffer> destination_buffers,
      std::span<GbxTransferredHandle> out_handles, GbxAsyncReadFlags flags,
      GbxAsyncReadResult& out_result,
      const architecture::IUserMemoryAccess* receiver_user_access = nullptr) noexcept {
    std::memset(&out_result, 0, sizeof(GbxAsyncReadResult));
    out_result.struct_size = sizeof(GbxAsyncReadResult);

    if (!shared_core_) {
      return foundation::StatusCode::InvalidState;
    }

    const auto destination_capacity = ScatterTransferEngine::compute_total_bytes(destination_buffers);
    if (!destination_capacity) {
      return destination_capacity.error();
    }

    AsyncMessagePacket* packet = nullptr;
    {
      foundation::ScopedInterruptLock guard(shared_core_->lock());
      if (!shared_core_->is_side_open(side_)) {
        return foundation::StatusCode::InvalidState;
      }

      auto& my_queue = shared_core_->inbound_for(side_);
      if (my_queue.packets.empty()) {
        return shared_core_->is_side_open(peer_side())
                   ? foundation::Status{foundation::StatusCode::QueueEmpty}
                   : foundation::Status{foundation::StatusCode::PeerClosed};
      }

      AsyncMessagePacket* front = my_queue.packets.front();
      out_result.actual_bytes = front->payload_bytes;
      out_result.actual_handles = front->handle_count;
      out_result.sender_process_id = front->sender_process_id;
      out_result.timestamp_ns = front->timestamp_ns;

      if ((flags & GBX_ASYNC_READ_FLAG_PEEK) != 0U) {
        out_result.remaining_messages = my_queue.queued_messages;
        if (out_header != nullptr) {
          *out_header = front->header;
        }
        return foundation::Status::ok();
      }

      const bool insufficient_space = (*destination_capacity < front->payload_bytes) ||
                                      (out_handles.size() < front->handle_count);
      if (insufficient_space && (flags & GBX_ASYNC_READ_FLAG_MAY_DISCARD) == 0U) {
        out_result.remaining_messages = my_queue.queued_messages;
        return foundation::StatusCode::BufferTooSmall;
      }

      packet = my_queue.packets.pop_front();
      if (my_queue.queued_messages > 0U) {
        --my_queue.queued_messages;
      }
      if (my_queue.queued_bytes >= packet->payload_bytes) {
        my_queue.queued_bytes -= packet->payload_bytes;
      } else {
        my_queue.queued_bytes = 0U;
      }
      if (my_queue.queued_handles >= packet->handle_count) {
        my_queue.queued_handles -= packet->handle_count;
      } else {
        my_queue.queued_handles = 0U;
      }
      ++my_queue.total_messages_received;
      out_result.remaining_messages = my_queue.queued_messages;

      if (my_queue.packets.empty()) {
        update_signals(GBX_SIGNAL_READABLE, GBX_SIGNAL_NONE);
      }

      if (shared_core_->is_side_open(peer_side()) &&
          shared_core_->queue_has_write_headroom(my_queue)) {
        AsyncChannelObject* peer_endpoint = shared_core_->endpoint_for(peer_side());
        if (peer_endpoint != nullptr) {
          peer_endpoint->update_signals(GBX_SIGNAL_NONE, GBX_SIGNAL_WRITABLE);
        }
      }
    }

    const bool allow_discard = (flags & GBX_ASYNC_READ_FLAG_MAY_DISCARD) != 0U;
    std::size_t copied_bytes = 0;
    if (packet->payload_bytes > 0 && *destination_capacity > 0) {
      const GbxConstScatterBuffer packet_source{packet->payload_data(), packet->payload_bytes};
      const auto copy_res = ScatterTransferEngine::copy_window(
          std::span<const GbxConstScatterBuffer>{&packet_source, 1U}, 0U, destination_buffers, 0U,
          nullptr, receiver_user_access);
      if (!copy_res) {
        packet->release_handles();
        shared_core_->pool().free_packet(packet);
        return copy_res.error();
      }
      copied_bytes = copy_res.value();
    }

    std::size_t installed_handles = 0;
    if (packet->handle_count > 0) {
      auto install_res = HandleTransferEngine::install_into_receiver(
          receiver_process.handle_table(),
          std::span<process::ResolvedHandle>{packet->handles.data(), packet->handle_count},
          out_handles, allow_discard);
      if (!install_res) {
        packet->release_handles();
        shared_core_->pool().free_packet(packet);
        return install_res.error();
      }
      installed_handles = install_res.value();
    }

    GbxMessageHeader delivered_header = packet->header;
    if (copied_bytes < packet->payload_bytes || installed_handles < packet->handle_count) {
      delivered_header.flags =
          static_cast<GbxMessageFlags>(delivered_header.flags | GBX_MESSAGE_FLAG_TRUNCATED);
    }
    if (out_header != nullptr) {
      *out_header = delivered_header;
    }

    out_result.copied_bytes = static_cast<std::uint32_t>(copied_bytes);
    out_result.copied_handles = static_cast<std::uint16_t>(installed_handles);

    packet->release_handles();
    shared_core_->pool().free_packet(packet);
    return foundation::Status::ok();
  }

  [[nodiscard]] GbxChannelStats query_stats() const noexcept {
    GbxChannelStats stats{};
    stats.struct_size = sizeof(GbxChannelStats);
    stats.mode = GBX_CHANNEL_MODE_ASYNC_BUFFERED;
    if (!shared_core_) {
      stats.peer_closed = 1U;
      return stats;
    }
    foundation::ScopedInterruptLock guard(shared_core_->lock());
    const auto& my_queue = shared_core_->inbound_for(side_);
    const auto& opts = shared_core_->options();
    stats.peer_closed = shared_core_->is_side_open(peer_side()) ? 0U : 1U;
    stats.queued_messages = my_queue.queued_messages;
    stats.queued_bytes = my_queue.queued_bytes;
    stats.queued_handles = my_queue.queued_handles;
    stats.max_queued_messages = opts.max_queued_messages;
    stats.max_queued_bytes = opts.max_queued_bytes;
    stats.max_queued_handles = opts.max_queued_handles;
    stats.total_messages_sent = shared_core_->inbound_for(peer_side()).total_messages_sent;
    stats.total_messages_received = my_queue.total_messages_received;
    stats.quota_rejections = my_queue.quota_rejections;
    return stats;
  }

  void close_endpoint() noexcept {
    if (!shared_core_ || detached_from_pair_) {
      return;
    }
    AsyncChannelObject* surviving_peer = nullptr;
    {
      foundation::ScopedInterruptLock guard(shared_core_->lock());
      if (!shared_core_->is_side_open(side_)) {
        return;
      }
      shared_core_->set_side_endpoint(side_, nullptr, false);
      shared_core_->drain_direction_locked(side_);
      if (shared_core_->is_side_open(peer_side())) {
        surviving_peer = shared_core_->endpoint_for(peer_side());
      }
    }

    update_signals(GBX_SIGNAL_READABLE | GBX_SIGNAL_WRITABLE, GBX_SIGNAL_PEER_CLOSED);
    if (surviving_peer != nullptr) {
      // Clear WRITABLE and assert PEER_CLOSED on surviving peer while preserving READABLE
      // for any packets already queued before closure.
      surviving_peer->update_signals(GBX_SIGNAL_WRITABLE, GBX_SIGNAL_PEER_CLOSED);
    }
  }

  void destroy_self() noexcept override {
    close_endpoint();
    if (shared_core_) {
      IAsyncChannelSlabPool& owner_pool = shared_core_->pool();
      shared_core_.reset();
      owner_pool.destroy_endpoint_object(this);
    }
  }

 private:
  [[nodiscard]] bool can_enqueue_into_locked(
      const AsyncChannelSharedCore::DirectionQueue& peer_queue, std::size_t payload_bytes,
      std::size_t handle_count) const noexcept {
    const auto& opts = shared_core_->options();
    if (peer_queue.queued_messages + 1U > opts.max_queued_messages) {
      return false;
    }
    const auto next_bytes =
        foundation::checked_add<std::size_t>(peer_queue.queued_bytes, payload_bytes);
    if (!next_bytes || *next_bytes > opts.max_queued_bytes) {
      return false;
    }
    const auto next_handles =
        foundation::checked_add<std::size_t>(peer_queue.queued_handles, handle_count);
    if (!next_handles || *next_handles > opts.max_queued_handles) {
      return false;
    }
    return true;
  }

  static void rollback_extracted_handles(
      process::Process& sender_process, std::span<const GbxTransferredHandle> descriptors,
      HandleTransferEngine::ExtractedBatch& batch) noexcept {
    for (std::size_t index = 0; index < batch.count; ++index) {
      if (index < descriptors.size() && descriptors[index].mode == GBX_HANDLE_TRANSFER_MOVE &&
          batch.items[index].object) {
        (void)sender_process.handle_table().insert(std::move(batch.items[index].object),
                                                   batch.items[index].rights);
      } else {
        batch.items[index].object.reset();
      }
    }
    batch.count = 0;
  }

  [[nodiscard]] foundation::Status commit_packet_to_peer(AsyncMessagePacket* packet) noexcept {
    AsyncChannelObject* peer_endpoint = nullptr;
    bool still_writable = true;

    {
      foundation::ScopedInterruptLock guard(shared_core_->lock());
      if (!shared_core_->is_side_open(side_) || !shared_core_->is_side_open(peer_side())) {
        return foundation::StatusCode::PeerClosed;
      }
      auto& peer_queue = shared_core_->inbound_for(peer_side());
      if (!can_enqueue_into_locked(peer_queue, packet->payload_bytes, packet->handle_count)) {
        ++peer_queue.quota_rejections;
        update_signals(GBX_SIGNAL_WRITABLE, GBX_SIGNAL_NONE);
        return foundation::StatusCode::QueueFull;
      }

      peer_queue.packets.push_back(*packet);
      ++peer_queue.queued_messages;
      peer_queue.queued_bytes += packet->payload_bytes;
      peer_queue.queued_handles += packet->handle_count;
      ++peer_queue.total_messages_sent;

      still_writable = shared_core_->queue_has_write_headroom(peer_queue);
      peer_endpoint = shared_core_->endpoint_for(peer_side());
    }

    if (!still_writable) {
      update_signals(GBX_SIGNAL_WRITABLE, GBX_SIGNAL_NONE);
    }
    if (peer_endpoint != nullptr) {
      peer_endpoint->update_signals(GBX_SIGNAL_NONE, GBX_SIGNAL_READABLE);
    }
    return foundation::Status::ok();
  }

  std::uint8_t side_{0};
  bool detached_from_pair_{false};
  foundation::ReferencePointer<AsyncChannelSharedCore> shared_core_{};
};

// Concrete deterministic SRAM slab pool backing up to MaxChannelPairs AsyncChannelObject pairs
// and MaxQueuedPackets total in-flight packets with zero heap usage.
template <std::size_t MaxChannelPairs = 32, std::size_t MaxQueuedPackets = 128>
class AsyncChannelMemoryPool final : public IAsyncChannelSlabPool {
 public:
  AsyncChannelMemoryPool() noexcept = default;
  AsyncChannelMemoryPool(const AsyncChannelMemoryPool&) = delete;
  AsyncChannelMemoryPool& operator=(const AsyncChannelMemoryPool&) = delete;

  [[nodiscard]] AsyncMessagePacket* allocate_packet(std::size_t payload_bytes) noexcept override {
    if (payload_bytes > GBX_CHANNEL_MAX_ASYNC_MESSAGE_BYTES) {
      return nullptr;
    }
    void* slab_block = nullptr;
    if (payload_bytes > AsyncMessagePacket::kInlinePayloadBytes) {
      slab_block = payload_slabs_.allocate_bytes(payload_bytes);
      if (slab_block == nullptr) {
        return nullptr;
      }
    }
    AsyncMessagePacket* packet = packet_pool_.create();
    if (packet == nullptr) {
      if (slab_block != nullptr) {
        (void)payload_slabs_.deallocate_bytes(slab_block);
      }
      return nullptr;
    }
    packet->external_slab_payload = slab_block;
    return packet;
  }

  void free_packet(AsyncMessagePacket* packet) noexcept override {
    if (packet == nullptr) {
      return;
    }
    packet->release_handles();
    if (packet->external_slab_payload != nullptr) {
      (void)payload_slabs_.deallocate_bytes(packet->external_slab_payload);
      packet->external_slab_payload = nullptr;
    }
    (void)packet_pool_.destroy(packet);
  }

  [[nodiscard]] AsyncChannelSharedCore* create_shared_core(
      const GbxAsyncChannelCreateOptions& options) noexcept override {
    return shared_core_pool_.create(*this, options);
  }

  void destroy_shared_core(AsyncChannelSharedCore* core) noexcept override {
    (void)shared_core_pool_.destroy(core);
  }

  [[nodiscard]] AsyncChannelObject* create_endpoint_object(
      GbxKernelObjectId object_id, std::uint8_t side,
      foundation::ReferencePointer<AsyncChannelSharedCore> shared_core) noexcept override {
    return endpoint_pool_.create(object_id, side, std::move(shared_core));
  }

  void destroy_endpoint_object(AsyncChannelObject* endpoint) noexcept override {
    (void)endpoint_pool_.destroy(endpoint);
  }

 private:
  gbx::memory::KernelObjectPool<AsyncChannelSharedCore, MaxChannelPairs> shared_core_pool_{};
  gbx::memory::KernelObjectPool<AsyncChannelObject, MaxChannelPairs * 2> endpoint_pool_{};
  gbx::memory::KernelObjectPool<AsyncMessagePacket, MaxQueuedPackets> packet_pool_{};
  gbx::memory::KernelSlabAllocator payload_slabs_{};
};

}  // namespace gbx::kernel::messaging
