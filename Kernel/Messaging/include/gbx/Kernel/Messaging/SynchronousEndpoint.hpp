/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Messaging)
 * Module: GbxKernelMessaging
 * File:   SynchronousEndpoint.hpp
 *
 * Priority-inheriting synchronous Send-Receive-Reply IPC endpoint and zero-heap
 * scatter-gather cross-address-space transfer engine. Coordinates client/server
 * blocking, handle transfer, and caller credential stamping with no kernel heap.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>

#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/SecurityIdentity.h"
#include "gbx/Kernel/Abi/Core/Status.h"
#include "gbx/Kernel/Abi/Core/WaitSet.h"
#include "gbx/Kernel/Abi/Messaging/MessageChannel.h"
#include "gbx/Kernel/Abi/Messaging/Pulse.h"
#include "gbx/Kernel/Abi/ProcessManagement/ProcessTypes.h"
#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/ReferenceCounted.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/Architecture/SystemCallTrampoline.hpp"
#include "gbx/Kernel/ProcessManagement/HandleTable.hpp"
#include "gbx/Kernel/ProcessManagement/KernelObject.hpp"
#include "gbx/Kernel/ProcessManagement/PriorityInheritanceMutex.hpp"
#include "gbx/Kernel/ProcessManagement/Process.hpp"
#include "gbx/Kernel/ProcessManagement/Scheduler.hpp"
#include "gbx/Kernel/ProcessManagement/Thread.hpp"

namespace gbx::kernel::messaging {

/// Zero-heap cross-address-space scatter-gather copy engine supporting arbitrary source and
/// destination byte offsets so VirtualFileSystem and ResourceManager payloads stream directly
/// between client and server arenas without intermediate buffers.
class ScatterTransferEngine {
 public:
  static constexpr std::size_t kUserCopyChunkBytes = 256;

  [[nodiscard]] static foundation::Expected<std::size_t> compute_total_bytes(
      std::span<const GbxConstScatterBuffer> buffers) noexcept {
    if (buffers.size() > GBX_CHANNEL_MAX_SCATTER_BUFFERS) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    std::size_t total = 0;
    for (const auto& segment : buffers) {
      if (segment.length > 0 && segment.data == nullptr) {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
      }
      const auto next = foundation::checked_add(total, segment.length);
      if (!next) {
        return foundation::Status{foundation::StatusCode::OutOfRange};
      }
      total = *next;
    }
    return total;
  }

  [[nodiscard]] static foundation::Expected<std::size_t> compute_total_bytes(
      std::span<const GbxScatterBuffer> buffers) noexcept {
    if (buffers.size() > GBX_CHANNEL_MAX_SCATTER_BUFFERS) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    std::size_t total = 0;
    for (const auto& segment : buffers) {
      if (segment.length > 0 && segment.data == nullptr) {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
      }
      const auto next = foundation::checked_add(total, segment.length);
      if (!next) {
        return foundation::Status{foundation::StatusCode::OutOfRange};
      }
      total = *next;
    }
    return total;
  }

  [[nodiscard]] static foundation::Expected<std::size_t> copy_window(
      std::span<const GbxConstScatterBuffer> source_buffers, std::size_t source_offset_bytes,
      std::span<const GbxScatterBuffer> destination_buffers, std::size_t destination_offset_bytes,
      const architecture::IUserMemoryAccess* source_user_access = nullptr,
      const architecture::IUserMemoryAccess* destination_user_access = nullptr) noexcept {
    const auto source_total = compute_total_bytes(source_buffers);
    if (!source_total) {
      return source_total.error();
    }
    const auto destination_total = compute_total_bytes(destination_buffers);
    if (!destination_total) {
      return destination_total.error();
    }
    if (source_offset_bytes > *source_total || destination_offset_bytes > *destination_total) {
      return foundation::Status{foundation::StatusCode::OutOfRange};
    }

    std::size_t source_index = 0;
    std::size_t offset_in_source = 0;
    std::size_t skip_source = source_offset_bytes;
    while (source_index < source_buffers.size() && skip_source > 0) {
      const std::size_t segment_length = source_buffers[source_index].length;
      if (skip_source >= segment_length) {
        skip_source -= segment_length;
        ++source_index;
      } else {
        offset_in_source = skip_source;
        skip_source = 0;
      }
    }

    std::size_t destination_index = 0;
    std::size_t offset_in_destination = 0;
    std::size_t skip_destination = destination_offset_bytes;
    while (destination_index < destination_buffers.size() && skip_destination > 0) {
      const std::size_t segment_length = destination_buffers[destination_index].length;
      if (skip_destination >= segment_length) {
        skip_destination -= segment_length;
        ++destination_index;
      } else {
        offset_in_destination = skip_destination;
        skip_destination = 0;
      }
    }

    std::size_t total_copied = 0;
    std::array<std::uint8_t, kUserCopyChunkBytes> staging_buffer{};

    while (source_index < source_buffers.size() && destination_index < destination_buffers.size()) {
      const auto& source_segment = source_buffers[source_index];
      if (offset_in_source >= source_segment.length) {
        ++source_index;
        offset_in_source = 0;
        continue;
      }

      const auto& destination_segment = destination_buffers[destination_index];
      if (offset_in_destination >= destination_segment.length) {
        ++destination_index;
        offset_in_destination = 0;
        continue;
      }

      const std::size_t source_available = source_segment.length - offset_in_source;
      const std::size_t destination_available = destination_segment.length - offset_in_destination;
      std::size_t chunk_bytes =
          (source_available < destination_available) ? source_available : destination_available;

      const auto* source_bytes =
          static_cast<const std::uint8_t*>(source_segment.data) + offset_in_source;
      auto* destination_bytes =
          static_cast<std::uint8_t*>(destination_segment.data) + offset_in_destination;

      if (source_user_access == nullptr && destination_user_access == nullptr) {
        std::memcpy(destination_bytes, source_bytes, chunk_bytes);
      } else {
        if (chunk_bytes > kUserCopyChunkBytes) {
          chunk_bytes = kUserCopyChunkBytes;
        }
        if (source_user_access != nullptr) {
          const foundation::Status read_status = source_user_access->copy_from_user(
              staging_buffer.data(), reinterpret_cast<std::uintptr_t>(source_bytes), chunk_bytes);
          if (!read_status) {
            return read_status;
          }
          if (destination_user_access != nullptr) {
            const foundation::Status write_status = destination_user_access->copy_to_user(
                reinterpret_cast<std::uintptr_t>(destination_bytes), staging_buffer.data(),
                chunk_bytes);
            if (!write_status) {
              return write_status;
            }
          } else {
            std::memcpy(destination_bytes, staging_buffer.data(), chunk_bytes);
          }
        } else {
          const foundation::Status write_status = destination_user_access->copy_to_user(
              reinterpret_cast<std::uintptr_t>(destination_bytes), source_bytes, chunk_bytes);
          if (!write_status) {
            return write_status;
          }
        }
      }

      total_copied += chunk_bytes;
      offset_in_source += chunk_bytes;
      offset_in_destination += chunk_bytes;
    }

    return total_copied;
  }
};

// Transactional capability handle extraction and installation engine with rights attenuation
// and automatic rollback on partial failure.
class HandleTransferEngine {
 public:
  struct ExtractedBatch {
    std::array<process::ResolvedHandle, GBX_CHANNEL_MAX_TRANSFERRED_HANDLES> items{};
    std::array<GbxHandleTransferMode, GBX_CHANNEL_MAX_TRANSFERRED_HANDLES> modes{};
    std::size_t count{0};

    void release_all() noexcept {
      for (std::size_t index = 0; index < count; ++index) {
        items[index].object.reset();
        items[index].rights = GBX_RIGHT_NONE;
      }
      count = 0;
    }
  };

  [[nodiscard]] static foundation::Status extract_from_sender(
      process::HandleTable& sender_table, std::span<const GbxTransferredHandle> descriptors,
      GbxKernelObjectId forbidden_self_object_id, ExtractedBatch& out_batch) noexcept {
    out_batch.release_all();
    if (descriptors.size() > GBX_CHANNEL_MAX_TRANSFERRED_HANDLES) {
      return foundation::StatusCode::TooManyHandles;
    }

    for (std::size_t index = 0; index < descriptors.size(); ++index) {
      const GbxTransferredHandle& descriptor = descriptors[index];
      if (descriptor.handle == GBX_HANDLE_INVALID) {
        rollback_to_sender(sender_table, out_batch);
        return foundation::StatusCode::InvalidHandle;
      }

      process::ResolvedHandle resolved{};
      if (descriptor.mode == GBX_HANDLE_TRANSFER_MOVE) {
        auto taken = sender_table.take_for_transfer(descriptor.handle, descriptor.attenuated_rights);
        if (!taken) {
          rollback_to_sender(sender_table, out_batch);
          return taken.error();
        }
        resolved = std::move(taken.value());
      } else if (descriptor.mode == GBX_HANDLE_TRANSFER_DUPLICATE) {
        auto looked_up =
            sender_table.lookup(descriptor.handle, descriptor.expected_type,
                                GBX_RIGHT_DUPLICATE | GBX_RIGHT_TRANSFER);
        if (!looked_up) {
          rollback_to_sender(sender_table, out_batch);
          return looked_up.error();
        }
        GbxHandleRights target_rights = looked_up.value().rights;
        if (descriptor.attenuated_rights != GBX_RIGHT_SAME_RIGHTS) {
          if ((descriptor.attenuated_rights & ~looked_up.value().rights) != 0U) {
            rollback_to_sender(sender_table, out_batch);
            return foundation::StatusCode::InsufficientRights;
          }
          target_rights = descriptor.attenuated_rights;
        }
        resolved.object = std::move(looked_up.value().object);
        resolved.rights = target_rights;
      } else {
        rollback_to_sender(sender_table, out_batch);
        return foundation::StatusCode::InvalidArgument;
      }

      if (!resolved.object || resolved.object->object_id() == forbidden_self_object_id) {
        resolved.object.reset();
        rollback_to_sender(sender_table, out_batch);
        return foundation::StatusCode::InvalidArgument;
      }
      if (descriptor.expected_type != GBX_OBJ_NONE &&
          resolved.object->object_type() != descriptor.expected_type) {
        if (descriptor.mode == GBX_HANDLE_TRANSFER_MOVE) {
          (void)sender_table.insert(std::move(resolved.object), resolved.rights);
        }
        rollback_to_sender(sender_table, out_batch);
        return foundation::StatusCode::WrongObjectType;
      }

      out_batch.items[index] = std::move(resolved);
      out_batch.modes[index] = descriptor.mode;
      out_batch.count = index + 1;
    }

    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<std::size_t> install_into_receiver(
      process::HandleTable& receiver_table, std::span<process::ResolvedHandle> handles,
      std::span<GbxTransferredHandle> out_descriptors, bool allow_discard_excess) noexcept {
    if (out_descriptors.size() < handles.size() && !allow_discard_excess) {
      return foundation::Status{foundation::StatusCode::BufferTooSmall};
    }

    const std::size_t install_limit =
        (handles.size() < out_descriptors.size()) ? handles.size() : out_descriptors.size();
    std::array<GbxHandle, GBX_CHANNEL_MAX_TRANSFERRED_HANDLES> installed_handles{};
    std::size_t installed_count = 0;

    for (std::size_t index = 0; index < install_limit; ++index) {
      if (!handles[index].object) {
        continue;
      }
      const GbxObjectType actual_type = handles[index].object->object_type();
      const GbxHandleRights granted_rights = handles[index].rights;
      auto inserted = receiver_table.insert(std::move(handles[index].object), granted_rights);
      if (!inserted) {
        for (std::size_t rollback_index = 0; rollback_index < installed_count; ++rollback_index) {
          (void)receiver_table.close(installed_handles[rollback_index]);
        }
        for (std::size_t clear_index = index; clear_index < handles.size(); ++clear_index) {
          handles[clear_index].object.reset();
        }
        return inserted.error();
      }

      installed_handles[installed_count++] = inserted.value();
      out_descriptors[index] = GbxTransferredHandle{
          inserted.value(), granted_rights, actual_type, GBX_HANDLE_TRANSFER_MOVE, 0U};
    }

    for (std::size_t discard_index = install_limit; discard_index < handles.size();
         ++discard_index) {
      handles[discard_index].object.reset();
      handles[discard_index].rights = GBX_RIGHT_NONE;
    }

    return installed_count;
  }

 private:
  static void rollback_to_sender(process::HandleTable& sender_table,
                                 ExtractedBatch& batch) noexcept {
    for (std::size_t index = 0; index < batch.count; ++index) {
      if (batch.modes[index] == GBX_HANDLE_TRANSFER_MOVE && batch.items[index].object) {
        (void)sender_table.insert(std::move(batch.items[index].object), batch.items[index].rights);
      } else {
        batch.items[index].object.reset();
      }
    }
    batch.count = 0;
  }
};

// Fixed-capacity ISR-safe priority pulse queue (sorted descending by priority, FIFO within tier).
template <std::size_t Capacity>
class PriorityPulseQueue {
  static_assert(Capacity >= 4, "PriorityPulseQueue Capacity must be >= 4");

 public:
  constexpr PriorityPulseQueue() noexcept = default;

  [[nodiscard]] bool empty() const noexcept { return count_ == 0; }
  [[nodiscard]] bool full() const noexcept { return count_ >= Capacity; }
  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] static constexpr std::size_t capacity() noexcept { return Capacity; }

  [[nodiscard]] foundation::Optional<std::uint8_t> highest_priority() const noexcept {
    if (count_ == 0) {
      return foundation::kNullOpt;
    }
    return foundation::Optional<std::uint8_t>{entries_[0].priority};
  }

  [[nodiscard]] foundation::Status enqueue(const GbxPulse& pulse) noexcept {
    if (pulse.code == GBX_PULSE_CODE_NONE) {
      return foundation::StatusCode::InvalidArgument;
    }

    if ((pulse.flags & GBX_PULSE_FLAG_COALESCE_BY_CODE) != 0U) {
      for (std::size_t index = 0; index < count_; ++index) {
        if (entries_[index].code == pulse.code && entries_[index].sender_id == pulse.sender_id) {
          entries_[index].value64 = pulse.value64;
          if (pulse.priority > entries_[index].priority) {
            GbxPulse upgraded = entries_[index];
            upgraded.priority = pulse.priority;
            remove_at(index);
            insert_sorted(upgraded);
          }
          ++coalesced_count_;
          return foundation::Status::ok();
        }
      }
    }

    if (count_ >= Capacity) {
      // Allow kernel unblock/system pulses to evict the lowest-priority non-kernel user pulse
      // so client cancellation notifications are never starved by user pulse floods.
      if ((pulse.flags & GBX_PULSE_FLAG_FROM_KERNEL) != 0U) {
        for (std::size_t reverse = count_; reverse > 0; --reverse) {
          const std::size_t candidate = reverse - 1;
          if ((entries_[candidate].flags & GBX_PULSE_FLAG_FROM_KERNEL) == 0U) {
            remove_at(candidate);
            ++dropped_overflow_count_;
            insert_sorted(pulse);
            ++total_enqueued_;
            return foundation::Status::ok();
          }
        }
      }
      ++dropped_overflow_count_;
      return foundation::StatusCode::QueueFull;
    }

    insert_sorted(pulse);
    ++total_enqueued_;
    if (count_ > peak_queued_) {
      peak_queued_ = count_;
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] bool try_dequeue(GbxPulse& out_pulse) noexcept {
    if (count_ == 0) {
      return false;
    }
    out_pulse = entries_[0];
    remove_at(0);
    ++total_dequeued_;
    return true;
  }

  void clear() noexcept { count_ = 0; }

  [[nodiscard]] GbxPulseQueueStats stats() const noexcept {
    GbxPulseQueueStats snapshot{};
    snapshot.struct_size = sizeof(GbxPulseQueueStats);
    snapshot.capacity_pulses = static_cast<std::uint32_t>(Capacity);
    snapshot.queued_pulses = static_cast<std::uint32_t>(count_);
    snapshot.peak_queued_pulses = static_cast<std::uint32_t>(peak_queued_);
    snapshot.total_enqueued_pulses = total_enqueued_;
    snapshot.total_dequeued_pulses = total_dequeued_;
    snapshot.coalesced_pulses = coalesced_count_;
    snapshot.dropped_overflow_pulses = dropped_overflow_count_;
    return snapshot;
  }

 private:
  void insert_sorted(const GbxPulse& pulse) noexcept {
    std::size_t insert_pos = count_;
    while (insert_pos > 0 && entries_[insert_pos - 1].priority < pulse.priority) {
      entries_[insert_pos] = entries_[insert_pos - 1];
      --insert_pos;
    }
    entries_[insert_pos] = pulse;
    ++count_;
  }

  void remove_at(std::size_t index) noexcept {
    if (index >= count_) {
      return;
    }
    for (std::size_t pos = index; pos + 1 < count_; ++pos) {
      entries_[pos] = entries_[pos + 1];
    }
    --count_;
  }

  std::array<GbxPulse, Capacity> entries_{};
  std::size_t count_{0};
  std::size_t peak_queued_{0};
  std::uint64_t total_enqueued_{0};
  std::uint64_t total_dequeued_{0};
  std::uint64_t coalesced_count_{0};
  std::uint64_t dropped_overflow_count_{0};
};

// QNX Neutrino-inspired synchronous zero-copy Send-Receive-Reply endpoint with:
//   - Generation-tagged 64-bit ReplyToken table (O(1) lookup, stale/double-reply protection),
//   - Transitive Priority Inheritance across nested RPC servers & PriorityInheritanceMutex owners,
//   - Automatic priority restoration upon reply(), client timeout, or endpoint teardown,
//   - Client cancellation/timeout GBX_PULSE_CODE_CLIENT_UNBLOCK delivery to the server,
//   - Arbitrary-offset read_message_bytes() and write_reply_bytes() zero-copy scatter streaming,
//   - 16-byte ISR-safe priority GbxPulse delivery integrated with WaitSet readiness signals.
class SynchronousEndpoint final : public process::KernelObject {
 public:
  static constexpr std::size_t kMaxPendingSenders = 32;
  static constexpr std::size_t kMaxConcurrentReplies = 32;
  static constexpr std::size_t kPulseQueueCapacity = 32;
  static constexpr std::size_t kMaxInheritanceChainDepth = 8;

  using DestructionCallback = void (*)(void* pool_context, SynchronousEndpoint* instance) noexcept;

  struct SendTransactionTicket {
    std::uint16_t slot_index{0};
    bool in_reply_table{false};
    std::uint32_t generation{0};
  };

  [[nodiscard]] static constexpr GbxSynchronousEndpointOptions default_options() noexcept {
    GbxSynchronousEndpointOptions options{};
    options.struct_size = sizeof(GbxSynchronousEndpointOptions);
    options.flags =
        GBX_ENDPOINT_FLAG_DELIVER_UNBLOCK_PULSES | GBX_ENDPOINT_FLAG_PRIORITY_INHERITANCE;
    options.max_concurrent_replies = static_cast<std::uint32_t>(kMaxConcurrentReplies);
    options.pulse_queue_capacity = static_cast<std::uint32_t>(kPulseQueueCapacity);
    return options;
  }

  SynchronousEndpoint(GbxKernelObjectId object_id, process::Process* server_process,
                      const GbxSynchronousEndpointOptions& options = default_options(),
                      DestructionCallback destruction_callback = nullptr,
                      void* destruction_context = nullptr) noexcept
      : KernelObject(object_id, GBX_OBJ_RESOURCE_ENDPOINT),
        endpoint_tag_(static_cast<std::uint16_t>((object_id & 0xFFFFU) != 0U ? (object_id & 0xFFFFU)
                                                                             : 1U)),
        server_process_(server_process),
        options_(options),
        destruction_callback_(destruction_callback),
        destruction_context_(destruction_context) {
    update_signals(GBX_SIGNAL_NONE, GBX_SIGNAL_WRITABLE);
  }

  ~SynchronousEndpoint() override { close_endpoint(nullptr); }

  [[nodiscard]] bool is_closed() const noexcept {
    foundation::ScopedInterruptLock guard(lock_);
    return closed_;
  }

  [[nodiscard]] process::Process* server_process() const noexcept { return server_process_; }
  [[nodiscard]] const GbxSynchronousEndpointOptions& options() const noexcept { return options_; }

  void bind_primary_server_thread(process::Thread* server_thread) noexcept {
    foundation::ScopedInterruptLock guard(lock_);
    primary_server_thread_ = server_thread;
  }

  // Non-blocking ISR-safe system pulse post (callable from World0 top-half interrupt handlers
  // and TimerObject expiration callbacks with zero allocation).
  [[nodiscard]] foundation::Status post_kernel_pulse_from_isr(
      std::uint8_t priority, std::uint16_t system_code, std::uint64_t value64,
      process::Scheduler* scheduler = nullptr) noexcept {
    const std::uint8_t clamped_priority =
        (priority > GBX_PRIORITY_MAX) ? static_cast<std::uint8_t>(GBX_PRIORITY_MAX) : priority;
    const GbxPulse pulse = gbx_pulse_make_kernel(clamped_priority, system_code, value64, 1U);

    foundation::ScopedInterruptLock guard(lock_);
    if (closed_) {
      return foundation::StatusCode::PeerClosed;
    }
    const foundation::Status status = pulse_queue_.enqueue(pulse);
    if (!status) {
      return status;
    }
    refresh_signals_locked();
    wake_one_receiver_locked(clamped_priority, scheduler);
    return foundation::Status::ok();
  }

  // Non-blocking user/peer pulse post (rejects reserved kernel system pulse codes >= 0x8000).
  [[nodiscard]] foundation::Status send_pulse(const process::Process& sender_process,
                                              const process::Thread& sender_thread,
                                              GbxPulse pulse,
                                              process::Scheduler* scheduler = nullptr) noexcept {
    if (pulse.code == GBX_PULSE_CODE_NONE || gbx_pulse_is_kernel_code(pulse.code) != 0U) {
      return foundation::StatusCode::AccessDenied;
    }

    std::uint8_t effective_prio = pulse.priority;
    if (effective_prio == GBX_PULSE_PRIORITY_INHERIT_CALLER) {
      effective_prio = sender_thread.effective_priority();
    } else if (effective_prio > sender_thread.effective_priority()) {
      // Unprivileged callers cannot inject pulses above their own effective scheduling priority.
      effective_prio = sender_thread.effective_priority();
    }

    pulse.priority = effective_prio;
    pulse.flags = static_cast<GbxPulseFlags>(
        pulse.flags &
        static_cast<GbxPulseFlags>(~(GBX_PULSE_FLAG_FROM_KERNEL | GBX_PULSE_FLAG_FROM_INTERRUPT)));
    pulse.sender_id = sender_process.process_id();

    foundation::ScopedInterruptLock guard(lock_);
    if (closed_) {
      return foundation::StatusCode::PeerClosed;
    }
    if (!check_domain_compatibility_locked(sender_process)) {
      return foundation::StatusCode::AccessDenied;
    }

    const foundation::Status status = pulse_queue_.enqueue(pulse);
    if (!status) {
      return status;
    }
    refresh_signals_locked();
    wake_one_receiver_locked(effective_prio, scheduler);
    return foundation::Status::ok();
  }

  // Phase 1 of synchronous RPC: validates buffers/handles, checks for cyclic RPC deadlocks,
  // enqueues the request, applies transitive Priority Inheritance to the server thread chain,
  // and wakes a waiting receiver thread if available.
  [[nodiscard]] foundation::Expected<SendTransactionTicket> begin_send(
      process::Process& client_process, process::Thread& client_thread,
      const GbxMessageHeader& request_header,
      std::span<const GbxConstScatterBuffer> send_buffers,
      std::span<const GbxTransferredHandle> send_handles,
      std::span<const GbxScatterBuffer> reply_buffers,
      process::Scheduler* scheduler = nullptr,
      const architecture::IUserMemoryAccess* client_user_access = nullptr) noexcept {
    if (request_header.struct_size != sizeof(GbxMessageHeader)) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }

    const auto total_send = ScatterTransferEngine::compute_total_bytes(send_buffers);
    if (!total_send) {
      return total_send.error();
    }
    const auto total_reply = ScatterTransferEngine::compute_total_bytes(reply_buffers);
    if (!total_reply) {
      return total_reply.error();
    }

    HandleTransferEngine::ExtractedBatch extracted_handles{};
    if (!send_handles.empty()) {
      const foundation::Status extract_status = HandleTransferEngine::extract_from_sender(
          client_process.handle_table(), send_handles, object_id(), extracted_handles);
      if (!extract_status) {
        return extract_status;
      }
    }

    foundation::ScopedInterruptLock guard(lock_);
    if (closed_) {
      return_extracted_handles_on_abort(client_process, send_handles, extracted_handles);
      return foundation::Status{foundation::StatusCode::PeerClosed};
    }
    if (!check_domain_compatibility_locked(client_process)) {
      return_extracted_handles_on_abort(client_process, send_handles, extracted_handles);
      return foundation::Status{foundation::StatusCode::AccessDenied};
    }

    process::Thread* target_server = select_boost_target_server_locked();
    if (target_server != nullptr && would_cause_rpc_cycle_locked(client_thread, *target_server)) {
      return_extracted_handles_on_abort(client_process, send_handles, extracted_handles);
      return foundation::Status{foundation::StatusCode::DeadlockDetected};
    }

    const auto slot_index = allocate_pending_send_slot_locked();
    if (!slot_index) {
      return_extracted_handles_on_abort(client_process, send_handles, extracted_handles);
      return foundation::Status{foundation::StatusCode::QueueFull};
    }

    PendingSendSlot& slot = pending_sends_[*slot_index];
    slot.occupied = true;
    slot.enqueue_sequence = ++next_send_sequence_;
    slot.client_process = &client_process;
    slot.client_thread = &client_thread;
    slot.client_user_access = client_user_access;
    slot.donated_priority = client_thread.effective_priority();
    slot.request_header = request_header;
    slot.request_header.payload_bytes = static_cast<std::uint32_t>(*total_send);
    slot.request_header.reply_capacity_bytes = static_cast<std::uint32_t>(*total_reply);
    slot.request_header.handle_count = static_cast<std::uint16_t>(extracted_handles.count);
    slot.send_buffer_count = send_buffers.size();
    for (std::size_t index = 0; index < send_buffers.size(); ++index) {
      slot.send_buffers[index] = send_buffers[index];
    }
    slot.total_send_bytes = *total_send;
    slot.reply_buffer_count = reply_buffers.size();
    for (std::size_t index = 0; index < reply_buffers.size(); ++index) {
      slot.reply_buffers[index] = reply_buffers[index];
    }
    slot.total_reply_capacity_bytes = *total_reply;
    slot.extracted_handles = std::move(extracted_handles);
    slot.moved_to_reply_slot = false;
    slot.linked_reply_slot_index = 0;
    slot.linked_reply_generation = 0;
    slot.completed = false;
    slot.completion_status = foundation::StatusCode::WouldBlock;

    client_thread.set_state(GBX_THREAD_BLOCKED_IPC_SEND);
    if (target_server != nullptr) {
      client_thread.set_ipc_server_target(target_server);
      if ((options_.flags & GBX_ENDPOINT_FLAG_PRIORITY_INHERITANCE) != 0U) {
        propagate_transitive_priority_boost_locked(target_server, slot.donated_priority, scheduler);
      }
    }

    refresh_signals_locked();
    wake_one_receiver_locked(slot.donated_priority, scheduler);

    return SendTransactionTicket{*slot_index, false, slot.generation};
  }

  // Full blocking QNX Send-Receive-Reply call on the scheduler.
  [[nodiscard]] foundation::Status send_receive(
      process::Process& client_process, process::Thread& client_thread,
      process::Scheduler& scheduler, const GbxSynchronousCallParams& params,
      foundation::MonotonicTime now,
      const architecture::IUserMemoryAccess* client_user_access = nullptr) noexcept {
    if (params.struct_size != sizeof(GbxSynchronousCallParams) ||
        params.request_header == nullptr) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (params.send_buffer_count > 0 && params.send_buffers == nullptr) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (params.send_handle_count > 0 && params.send_handles == nullptr) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (params.reply_buffer_count > 0 && params.reply_buffers == nullptr) {
      return foundation::StatusCode::InvalidArgument;
    }

    const std::span<const GbxConstScatterBuffer> send_span{params.send_buffers,
                                                           params.send_buffer_count};
    const std::span<const GbxTransferredHandle> handle_span{params.send_handles,
                                                            params.send_handle_count};
    const std::span<const GbxScatterBuffer> reply_span{params.reply_buffers,
                                                       params.reply_buffer_count};

    auto ticket = begin_send(client_process, client_thread, *params.request_header, send_span,
                             handle_span, reply_span, &scheduler, client_user_access);
    if (!ticket) {
      return ticket.error();
    }

    const foundation::Deadline deadline{params.deadline_ns};
    if (!is_transaction_completed(*ticket)) {
      if (deadline.is_expired(now)) {
        (void)notify_client_unblock(*ticket, GBX_UNBLOCK_REASON_DEADLINE_EXPIRED, &scheduler);
      } else {
        const foundation::Status block_status =
            scheduler.block_current(client_thread, client_thread.state(), deadline);
        if (!block_status) {
          (void)notify_client_unblock(*ticket, GBX_UNBLOCK_REASON_THREAD_CANCELED, &scheduler);
          return block_status;
        }
        if (!is_transaction_completed(*ticket)) {
          const GbxClientUnblockReason reason = client_thread.is_cancellation_requested()
                                                    ? GBX_UNBLOCK_REASON_THREAD_CANCELED
                                                    : GBX_UNBLOCK_REASON_DEADLINE_EXPIRED;
          (void)notify_client_unblock(*ticket, reason, &scheduler);
        }
      }
    }

    const std::span<GbxTransferredHandle> out_reply_handles{
        params.out_reply_handles,
        params.out_reply_handles != nullptr ? params.reply_handle_capacity : 0U};

    return collect_reply(*ticket, client_process, params.out_reply_header, out_reply_handles,
                         params.out_reply_bytes_received, params.out_reply_handles_received);
  }

  [[nodiscard]] bool is_transaction_completed(const SendTransactionTicket& ticket) const noexcept {
    foundation::ScopedInterruptLock guard(lock_);
    if (ticket.slot_index >= kMaxPendingSenders) {
      return true;
    }
    const PendingSendSlot& pending = pending_sends_[ticket.slot_index];
    if (!pending.occupied || pending.generation != ticket.generation) {
      return true;
    }
    return pending.completed;
  }

  // Completes a finished synchronous call on the client side, installing any server-returned
  // reply handles into client_process.handle_table() and releasing the transaction slot.
  [[nodiscard]] foundation::Status collect_reply(
      const SendTransactionTicket& ticket, process::Process& client_process,
      GbxMessageHeader* out_reply_header, std::span<GbxTransferredHandle> out_reply_handles,
      std::size_t* out_reply_bytes_received = nullptr,
      std::size_t* out_reply_handles_received = nullptr) noexcept {
    HandleTransferEngine::ExtractedBatch reply_handles_to_install{};
    GbxMessageHeader completed_header{};
    std::size_t actual_reply_bytes = 0;
    foundation::Status final_status = foundation::Status::ok();

    {
      foundation::ScopedInterruptLock guard(lock_);
      if (ticket.slot_index >= kMaxPendingSenders) {
        return foundation::StatusCode::InvalidArgument;
      }
      PendingSendSlot& slot = pending_sends_[ticket.slot_index];
      if (!slot.occupied || slot.generation != ticket.generation) {
        return foundation::StatusCode::StaleHandle;
      }
      if (!slot.completed) {
        return foundation::StatusCode::WouldBlock;
      }

      final_status = slot.completion_status;
      completed_header = slot.reply_header;
      actual_reply_bytes = slot.actual_reply_bytes;
      reply_handles_to_install = std::move(slot.reply_handles);

      release_pending_send_slot_locked(slot);
    }

    if (!final_status) {
      reply_handles_to_install.release_all();
      if (out_reply_bytes_received != nullptr) {
        *out_reply_bytes_received = 0;
      }
      if (out_reply_handles_received != nullptr) {
        *out_reply_handles_received = 0;
      }
      return final_status;
    }

    std::size_t installed_handles = 0;
    if (reply_handles_to_install.count > 0) {
      auto install_result = HandleTransferEngine::install_into_receiver(
          client_process.handle_table(),
          std::span<process::ResolvedHandle>{reply_handles_to_install.items.data(),
                                             reply_handles_to_install.count},
          out_reply_handles, true);
      if (!install_result) {
        reply_handles_to_install.release_all();
        return install_result.error();
      }
      installed_handles = install_result.value();
    }

    if (out_reply_header != nullptr) {
      *out_reply_header = completed_header;
    }
    if (out_reply_bytes_received != nullptr) {
      *out_reply_bytes_received = actual_reply_bytes;
    }
    if (out_reply_handles_received != nullptr) {
      *out_reply_handles_received = installed_handles;
    }
    return foundation::Status::ok();
  }

  // Notifies the endpoint that a blocked client thread timed out, canceled, or terminated.
  // If the server has already dequeued the request and holds an active GbxReplyToken, clears
  // client pointers, restores the server's Priority Inheritance level, and delivers
  // GBX_PULSE_CODE_CLIENT_UNBLOCK (value64 = reply_token) to the server.
  [[nodiscard]] foundation::Status notify_client_unblock(
      const SendTransactionTicket& ticket, GbxClientUnblockReason reason,
      process::Scheduler* scheduler = nullptr) noexcept {
    for (;;) {
      foundation::ScopedInterruptLock guard(lock_);
      if (ticket.slot_index >= kMaxPendingSenders) {
        return foundation::StatusCode::InvalidArgument;
      }
      PendingSendSlot& pending = pending_sends_[ticket.slot_index];
      if (!pending.occupied || pending.generation != ticket.generation || pending.completed) {
        return foundation::Status::ok();
      }

      const foundation::Status client_error =
          (reason == GBX_UNBLOCK_REASON_DEADLINE_EXPIRED)
              ? foundation::Status{foundation::StatusCode::TimedOut}
              : foundation::Status{foundation::StatusCode::Canceled};

      if (!pending.moved_to_reply_slot) {
        process::Thread* server_target =
            (pending.client_thread != nullptr) ? pending.client_thread->ipc_server_target()
                                               : nullptr;
        if (pending.client_thread != nullptr) {
          pending.client_thread->set_ipc_server_target(nullptr);
        }
        pending.extracted_handles.release_all();
        pending.completed = true;
        pending.completion_status = client_error;

        if (server_target != nullptr &&
            (options_.flags & GBX_ENDPOINT_FLAG_PRIORITY_INHERITANCE) != 0U) {
          recompute_and_restore_server_priority_locked(*server_target, scheduler);
        }
        if (pending.client_thread != nullptr && scheduler != nullptr) {
          (void)scheduler->make_ready(*pending.client_thread);
        } else if (pending.client_thread != nullptr) {
          pending.client_thread->set_state(GBX_THREAD_READY);
        }
        refresh_signals_locked();
        return foundation::Status::ok();
      }

      ReplySlot& reply_slot = reply_slots_[pending.linked_reply_slot_index];
      if (!reply_slot.occupied || reply_slot.generation != pending.linked_reply_generation) {
        pending.completed = true;
        pending.completion_status = client_error;
        return foundation::Status::ok();
      }

      if (reply_slot.active_copy_pins > 0) {
        // Another CPU core is currently mid-copy on this exact ReplySlot; pause and retry.
        foundation::PlatformSyncHooks::cpu_pause();
        continue;
      }

      const GbxReplyToken active_token = gbx_reply_token_make(
          endpoint_tag_, reply_slot.generation, pending.linked_reply_slot_index);
      const std::uint8_t client_prio = reply_slot.donated_priority;
      process::Thread* handling_server = reply_slot.handling_server_thread;

      reply_slot.client_unblocked = true;
      reply_slot.unblock_reason = reason;
      reply_slot.send_buffer_count = 0;
      reply_slot.reply_buffer_count = 0;
      reply_slot.client_thread = nullptr;
      reply_slot.client_process = nullptr;

      if (pending.client_thread != nullptr) {
        pending.client_thread->set_ipc_server_target(nullptr);
      }
      pending.completed = true;
      pending.completion_status = client_error;

      if (handling_server != nullptr &&
          (options_.flags & GBX_ENDPOINT_FLAG_PRIORITY_INHERITANCE) != 0U) {
        recompute_and_restore_server_priority_locked(*handling_server, scheduler);
      }

      if ((options_.flags & GBX_ENDPOINT_FLAG_DELIVER_UNBLOCK_PULSES) != 0U) {
        const GbxPulse unblock_pulse =
            gbx_pulse_make_kernel(client_prio, GBX_PULSE_CODE_CLIENT_UNBLOCK, active_token, 0U);
        (void)pulse_queue_.enqueue(unblock_pulse);
        wake_one_receiver_locked(client_prio, scheduler);
      }

      if (pending.client_thread != nullptr && scheduler != nullptr) {
        (void)scheduler->make_ready(*pending.client_thread);
      } else if (pending.client_thread != nullptr) {
        pending.client_thread->set_state(GBX_THREAD_READY);
      }

      refresh_signals_locked();
      return foundation::Status::ok();
    }
  }

  // Server receive(): dequeues either the highest-priority pending GbxPulse or the highest
  // effective-priority client Send request, minting a GbxReplyToken, performing direct
  // cross-address-space scatter-gather copy, installing transferred handles, and boosting
  // server_thread via Priority Inheritance.
  [[nodiscard]] foundation::Status receive(
      process::Process& server_process, process::Thread& server_thread,
      std::span<const GbxScatterBuffer> receive_buffers,
      std::span<GbxTransferredHandle> out_received_handles, GbxReceiveInfo& out_info,
      foundation::Deadline deadline = foundation::Deadline::immediate(),
      foundation::MonotonicTime now = foundation::MonotonicTime{0},
      process::Scheduler* scheduler = nullptr,
      const architecture::IUserMemoryAccess* server_user_access = nullptr) noexcept {
    if (&server_process != server_process_ && server_process_ != nullptr) {
      return foundation::StatusCode::AccessDenied;
    }

    const auto check_dest = ScatterTransferEngine::compute_total_bytes(receive_buffers);
    if (!check_dest) {
      return check_dest.error();
    }

    for (;;) {
      std::uint16_t chosen_reply_slot_index = 0;
      GbxReplyToken minted_token = GBX_REPLY_TOKEN_INVALID;
      std::array<GbxConstScatterBuffer, GBX_CHANNEL_MAX_SCATTER_BUFFERS> client_send_copy{};
      std::size_t client_send_count = 0;
      const architecture::IUserMemoryAccess* client_user_access = nullptr;
      HandleTransferEngine::ExtractedBatch client_handles{};

      bool should_block_for_incoming = false;

      {
        foundation::ScopedInterruptLock guard(lock_);
        if (primary_server_thread_ == nullptr) {
          primary_server_thread_ = &server_thread;
        }

        const auto top_pulse_prio = pulse_queue_.highest_priority();
        const auto top_send_index = find_highest_priority_pending_send_locked();

        if (top_pulse_prio.has_value() &&
            (!top_send_index.has_value() ||
             *top_pulse_prio >= pending_sends_[*top_send_index].donated_priority)) {
          GbxPulse pulse{};
          (void)pulse_queue_.try_dequeue(pulse);
          refresh_signals_locked();

          if ((options_.flags & GBX_ENDPOINT_FLAG_PRIORITY_INHERITANCE) != 0U &&
              pulse.priority > server_thread.effective_priority()) {
            server_thread.set_effective_priority(pulse.priority);
            if (scheduler != nullptr) {
              scheduler->notify_priority_changed(server_thread, pulse.priority);
            }
          }

          std::memset(&out_info, 0, sizeof(GbxReceiveInfo));
          out_info.struct_size = sizeof(GbxReceiveInfo);
          out_info.receive_kind = GBX_RECEIVE_KIND_PULSE;
          out_info.inherited_priority = server_thread.effective_priority();
          out_info.sender_security_domain_id = GBX_SECURITY_DOMAIN_SYSTEM;
          out_info.sender_process_id = pulse.sender_id;
          out_info.reply_token = GBX_REPLY_TOKEN_INVALID;
          out_info.pulse = pulse;
          return foundation::Status::ok();
        }

        if (top_send_index.has_value()) {
          const auto reply_slot_opt = allocate_reply_slot_locked();
          if (!reply_slot_opt.has_value()) {
            return foundation::StatusCode::Busy;
          }

          chosen_reply_slot_index = *reply_slot_opt;
          PendingSendSlot& pending = pending_sends_[*top_send_index];
          ReplySlot& reply_slot = reply_slots_[chosen_reply_slot_index];

          reply_slot.occupied = true;
          reply_slot.client_unblocked = false;
          reply_slot.unblock_reason = GBX_UNBLOCK_REASON_NONE;
          reply_slot.active_copy_pins = 1;  // Pin during initial cross-address-space copy
          reply_slot.pending_send_slot_index = *top_send_index;
          reply_slot.pending_send_generation = pending.generation;
          reply_slot.client_process = pending.client_process;
          reply_slot.client_thread = pending.client_thread;
          reply_slot.client_user_access = pending.client_user_access;
          reply_slot.handling_server_thread = &server_thread;
          reply_slot.donated_priority = pending.donated_priority;
          reply_slot.request_header = pending.request_header;
          reply_slot.send_buffer_count = pending.send_buffer_count;
          reply_slot.send_buffers = pending.send_buffers;
          reply_slot.total_send_bytes = pending.total_send_bytes;
          reply_slot.reply_buffer_count = pending.reply_buffer_count;
          reply_slot.reply_buffers = pending.reply_buffers;
          reply_slot.total_reply_capacity_bytes = pending.total_reply_capacity_bytes;
          reply_slot.written_reply_high_water = 0;

          pending.moved_to_reply_slot = true;
          pending.linked_reply_slot_index = chosen_reply_slot_index;
          pending.linked_reply_generation = reply_slot.generation;

          if (pending.client_thread != nullptr) {
            pending.client_thread->set_state(GBX_THREAD_BLOCKED_IPC_REPLY);
            pending.client_thread->set_ipc_server_target(&server_thread);
          }

          bool boosted = false;
          if ((options_.flags & GBX_ENDPOINT_FLAG_PRIORITY_INHERITANCE) != 0U) {
            const std::uint8_t prev_prio = server_thread.effective_priority();
            recompute_and_restore_server_priority_locked(server_thread, scheduler);
            boosted = server_thread.effective_priority() > prev_prio;
          }

          minted_token = gbx_reply_token_make(endpoint_tag_, reply_slot.generation,
                                              chosen_reply_slot_index);
          client_send_copy = reply_slot.send_buffers;
          client_send_count = reply_slot.send_buffer_count;
          client_user_access = reply_slot.client_user_access;
          client_handles = std::move(pending.extracted_handles);

          std::memset(&out_info, 0, sizeof(GbxReceiveInfo));
          out_info.struct_size = sizeof(GbxReceiveInfo);
          out_info.receive_kind = GBX_RECEIVE_KIND_MESSAGE;
          out_info.inherited_priority = server_thread.effective_priority();
          out_info.flags = static_cast<GbxReceiveInfoFlags>(
              (((options_.flags & GBX_ENDPOINT_FLAG_DELIVER_UNBLOCK_PULSES) != 0U)
                   ? GBX_RECEIVE_FLAG_CLIENT_UNBLOCK_PULSE_ARMED
                   : 0U) |
              (boosted ? GBX_RECEIVE_FLAG_PRIORITY_BOOST_APPLIED : 0U));
          if (pending.client_process != nullptr) {
            out_info.sender_process_id = pending.client_process->process_id();
            out_info.sender_security_context = pending.client_process->security_context();
            out_info.sender_security_domain_id =
                pending.client_process->security_context().security_domain_id;
            out_info.sender_capabilities =
                pending.client_process->capabilities().effective_mask();
          }
          if (pending.client_thread != nullptr) {
            out_info.sender_thread_id = pending.client_thread->thread_id();
          }
          out_info.reply_token = minted_token;
          out_info.total_send_bytes = static_cast<std::uint32_t>(reply_slot.total_send_bytes);
          out_info.max_reply_bytes =
              static_cast<std::uint32_t>(reply_slot.total_reply_capacity_bytes);
          out_info.header = reply_slot.request_header;

          refresh_signals_locked();
        } else {
          if (closed_) {
            return foundation::StatusCode::PeerClosed;
          }
          if (deadline.is_expired(now) || scheduler == nullptr) {
            return foundation::StatusCode::WouldBlock;
          }

          receive_waiters_.push_back(server_thread);
          should_block_for_incoming = true;
        }
      }

      if (should_block_for_incoming) {
        const foundation::Status wait_status =
            scheduler->block_current(server_thread, GBX_THREAD_BLOCKED_IPC_RECEIVE, deadline);
        bool has_incoming_after_wake = false;
        {
          foundation::ScopedInterruptLock cleanup_guard(lock_);
          if (static_cast<foundation::IntrusiveListNode<process::WaitQueueListTag>&>(server_thread)
                  .is_linked()) {
            receive_waiters_.remove(server_thread);
          }
          has_incoming_after_wake =
              !pulse_queue_.empty() || find_highest_priority_pending_send_locked().has_value();
        }
        if (!wait_status) {
          return wait_status;
        }
        if (has_incoming_after_wake) {
          continue;
        }
        return foundation::StatusCode::TimedOut;
      }

      // Execute direct cross-address-space copy while ReplySlot copy pin is held.
      const auto copy_result = ScatterTransferEngine::copy_window(
          std::span<const GbxConstScatterBuffer>{client_send_copy.data(), client_send_count}, 0U,
          receive_buffers, 0U, client_user_access, server_user_access);

      {
        foundation::ScopedInterruptLock unpin_guard(lock_);
        ReplySlot& reply_slot = reply_slots_[chosen_reply_slot_index];
        if (reply_slot.active_copy_pins > 0) {
          --reply_slot.active_copy_pins;
        }
      }

      if (!copy_result) {
        client_handles.release_all();
        (void)reply_error(server_thread, minted_token, copy_result.error(), scheduler);
        return copy_result.error();
      }

      std::size_t installed_handle_count = 0;
      if (client_handles.count > 0) {
        auto installed = HandleTransferEngine::install_into_receiver(
            server_process.handle_table(),
            std::span<process::ResolvedHandle>{client_handles.items.data(), client_handles.count},
            out_received_handles, true);
        if (!installed) {
          client_handles.release_all();
          (void)reply_error(server_thread, minted_token, installed.error(), scheduler);
          return installed.error();
        }
        installed_handle_count = installed.value();
      }

      out_info.copied_send_bytes = static_cast<std::uint32_t>(copy_result.value());
      out_info.transferred_handle_count = static_cast<std::uint16_t>(installed_handle_count);
      if (copy_result.value() < out_info.total_send_bytes) {
        out_info.flags = static_cast<GbxReceiveInfoFlags>(out_info.flags |
                                                          GBX_RECEIVE_FLAG_UNREAD_BYTES_REMAIN);
      }
      return foundation::Status::ok();
    }
  }

  // Zero-copy arbitrary-offset read from a blocked client's send scatter buffers.
  [[nodiscard]] foundation::Expected<std::size_t> read_message_bytes(
      GbxReplyToken reply_token, std::size_t source_offset_bytes,
      std::span<const GbxScatterBuffer> server_destination_buffers,
      const architecture::IUserMemoryAccess* server_user_access = nullptr) noexcept {
    std::array<GbxConstScatterBuffer, GBX_CHANNEL_MAX_SCATTER_BUFFERS> source_snapshot{};
    std::size_t source_count = 0;
    const architecture::IUserMemoryAccess* client_user_access = nullptr;
    std::uint16_t slot_index = 0;

    {
      foundation::ScopedInterruptLock guard(lock_);
      auto resolved_slot = resolve_reply_slot_locked(reply_token);
      if (!resolved_slot) {
        return resolved_slot.error();
      }
      slot_index = resolved_slot.value();
      ReplySlot& slot = reply_slots_[slot_index];
      if (slot.client_unblocked) {
        return foundation::Status{foundation::StatusCode::Canceled};
      }
      ++slot.active_copy_pins;
      source_snapshot = slot.send_buffers;
      source_count = slot.send_buffer_count;
      client_user_access = slot.client_user_access;
    }

    const auto result = ScatterTransferEngine::copy_window(
        std::span<const GbxConstScatterBuffer>{source_snapshot.data(), source_count},
        source_offset_bytes, server_destination_buffers, 0U, client_user_access,
        server_user_access);

    {
      foundation::ScopedInterruptLock guard(lock_);
      if (reply_slots_[slot_index].active_copy_pins > 0) {
        --reply_slots_[slot_index].active_copy_pins;
      }
    }

    return result;
  }

  // Zero-copy arbitrary-offset write directly into a blocked client's reply scatter buffers.
  [[nodiscard]] foundation::Expected<std::size_t> write_reply_bytes(
      GbxReplyToken reply_token, std::size_t destination_offset_bytes,
      std::span<const GbxConstScatterBuffer> server_source_buffers,
      const architecture::IUserMemoryAccess* server_user_access = nullptr) noexcept {
    std::array<GbxScatterBuffer, GBX_CHANNEL_MAX_SCATTER_BUFFERS> destination_snapshot{};
    std::size_t destination_count = 0;
    const architecture::IUserMemoryAccess* client_user_access = nullptr;
    std::uint16_t slot_index = 0;

    {
      foundation::ScopedInterruptLock guard(lock_);
      auto resolved_slot = resolve_reply_slot_locked(reply_token);
      if (!resolved_slot) {
        return resolved_slot.error();
      }
      slot_index = resolved_slot.value();
      ReplySlot& slot = reply_slots_[slot_index];
      if (slot.client_unblocked) {
        return foundation::Status{foundation::StatusCode::Canceled};
      }
      ++slot.active_copy_pins;
      destination_snapshot = slot.reply_buffers;
      destination_count = slot.reply_buffer_count;
      client_user_access = slot.client_user_access;
    }

    const auto result = ScatterTransferEngine::copy_window(
        server_source_buffers, 0U,
        std::span<const GbxScatterBuffer>{destination_snapshot.data(), destination_count},
        destination_offset_bytes, server_user_access, client_user_access);

    {
      foundation::ScopedInterruptLock guard(lock_);
      ReplySlot& slot = reply_slots_[slot_index];
      if (slot.active_copy_pins > 0) {
        --slot.active_copy_pins;
      }
      if (result.has_value()) {
        const auto end_offset = foundation::checked_add(destination_offset_bytes, result.value());
        if (end_offset.has_value() && *end_offset > slot.written_reply_high_water) {
          slot.written_reply_high_water = *end_offset;
        }
      }
    }

    return result;
  }

  // Completes a synchronous Send-Receive-Reply transaction, transferring optional final reply
  // payload/handles, retiring the GbxReplyToken, restoring the server thread's effective
  // scheduling priority, and waking the blocked client thread.
  [[nodiscard]] foundation::Status reply(
      process::Process& server_process, process::Thread& server_thread, GbxReplyToken reply_token,
      const GbxMessageHeader& reply_header,
      std::span<const GbxConstScatterBuffer> reply_buffers = {},
      std::span<const GbxTransferredHandle> reply_handles = {},
      process::Scheduler* scheduler = nullptr,
      const architecture::IUserMemoryAccess* server_user_access = nullptr) noexcept {
    if (reply_header.struct_size != sizeof(GbxMessageHeader)) {
      return foundation::StatusCode::InvalidArgument;
    }

    std::size_t streamed_or_copied_bytes = 0;
    if (!reply_buffers.empty()) {
      auto copied = write_reply_bytes(reply_token, 0U, reply_buffers, server_user_access);
      if (!copied) {
        if (copied.error().code() == foundation::StatusCode::Canceled) {
          (void)acknowledge_unblocked_token(server_thread, reply_token, scheduler);
        }
        return copied.error();
      }
      streamed_or_copied_bytes = copied.value();
    }

    HandleTransferEngine::ExtractedBatch extracted_reply_handles{};
    if (!reply_handles.empty()) {
      const foundation::Status handle_status = HandleTransferEngine::extract_from_sender(
          server_process.handle_table(), reply_handles, object_id(), extracted_reply_handles);
      if (!handle_status) {
        return handle_status;
      }
    }

    foundation::ScopedInterruptLock guard(lock_);
    auto resolved_slot = resolve_reply_slot_locked(reply_token);
    if (!resolved_slot) {
      extracted_reply_handles.release_all();
      return resolved_slot.error();
    }

    ReplySlot& slot = reply_slots_[resolved_slot.value()];
    if (slot.client_unblocked) {
      extracted_reply_handles.release_all();
      process::Thread* handling_server =
          (slot.handling_server_thread != nullptr) ? slot.handling_server_thread : &server_thread;
      retire_reply_slot_locked(slot);
      if ((options_.flags & GBX_ENDPOINT_FLAG_PRIORITY_INHERITANCE) != 0U) {
        recompute_and_restore_server_priority_locked(*handling_server, scheduler);
      }
      return foundation::StatusCode::Canceled;
    }

    const std::size_t final_reply_bytes =
        (slot.written_reply_high_water > streamed_or_copied_bytes) ? slot.written_reply_high_water
                                                                   : streamed_or_copied_bytes;

    process::Thread* client_thread = slot.client_thread;
    process::Thread* handling_server =
        (slot.handling_server_thread != nullptr) ? slot.handling_server_thread : &server_thread;

    if (slot.pending_send_slot_index < kMaxPendingSenders) {
      PendingSendSlot& pending = pending_sends_[slot.pending_send_slot_index];
      if (pending.occupied && pending.generation == slot.pending_send_generation) {
        pending.reply_header = reply_header;
        pending.reply_header.payload_bytes = static_cast<std::uint32_t>(final_reply_bytes);
        pending.reply_header.handle_count =
            static_cast<std::uint16_t>(extracted_reply_handles.count);
        pending.actual_reply_bytes = final_reply_bytes;
        pending.reply_handles = std::move(extracted_reply_handles);
        pending.completion_status = foundation::Status::ok();
        pending.completed = true;
      } else {
        extracted_reply_handles.release_all();
      }
    } else {
      extracted_reply_handles.release_all();
    }

    if (client_thread != nullptr) {
      client_thread->set_ipc_server_target(nullptr);
    }

    retire_reply_slot_locked(slot);

    if ((options_.flags & GBX_ENDPOINT_FLAG_PRIORITY_INHERITANCE) != 0U) {
      recompute_and_restore_server_priority_locked(*handling_server, scheduler);
    }

    if (client_thread != nullptr && scheduler != nullptr) {
      (void)scheduler->make_ready(*client_thread);
    } else if (client_thread != nullptr) {
      client_thread->set_state(GBX_THREAD_READY);
    }

    return foundation::Status::ok();
  }

  // Fails an in-flight ReplyToken cleanly with a kernel/application error status and wakes client.
  [[nodiscard]] foundation::Status reply_error(process::Thread& server_thread,
                                               GbxReplyToken reply_token,
                                               foundation::Status error_status,
                                               process::Scheduler* scheduler = nullptr) noexcept {
    if (error_status.is_ok()) {
      error_status = foundation::StatusCode::InvalidArgument;
    }

    foundation::ScopedInterruptLock guard(lock_);
    auto resolved_slot = resolve_reply_slot_locked(reply_token);
    if (!resolved_slot) {
      return resolved_slot.error();
    }

    ReplySlot& slot = reply_slots_[resolved_slot.value()];
    process::Thread* handling_server =
        (slot.handling_server_thread != nullptr) ? slot.handling_server_thread : &server_thread;
    process::Thread* client_thread = slot.client_thread;

    if (!slot.client_unblocked && slot.pending_send_slot_index < kMaxPendingSenders) {
      PendingSendSlot& pending = pending_sends_[slot.pending_send_slot_index];
      if (pending.occupied && pending.generation == slot.pending_send_generation) {
        pending.completion_status = error_status;
        pending.completed = true;
      }
    }

    if (client_thread != nullptr) {
      client_thread->set_ipc_server_target(nullptr);
    }

    retire_reply_slot_locked(slot);

    if ((options_.flags & GBX_ENDPOINT_FLAG_PRIORITY_INHERITANCE) != 0U) {
      recompute_and_restore_server_priority_locked(*handling_server, scheduler);
    }

    if (client_thread != nullptr && scheduler != nullptr) {
      (void)scheduler->make_ready(*client_thread);
    } else if (client_thread != nullptr) {
      client_thread->set_state(GBX_THREAD_READY);
    }
    return foundation::Status::ok();
  }

  // Explicitly retires a ReplySlot after receiving GBX_PULSE_CODE_CLIENT_UNBLOCK.
  [[nodiscard]] foundation::Status acknowledge_unblocked_token(
      process::Thread& server_thread, GbxReplyToken reply_token,
      process::Scheduler* scheduler = nullptr) noexcept {
    foundation::ScopedInterruptLock guard(lock_);
    auto resolved_slot = resolve_reply_slot_locked(reply_token);
    if (!resolved_slot) {
      return resolved_slot.error();
    }
    ReplySlot& slot = reply_slots_[resolved_slot.value()];
    if (!slot.client_unblocked) {
      return foundation::StatusCode::InvalidState;
    }
    process::Thread* handling_server =
        (slot.handling_server_thread != nullptr) ? slot.handling_server_thread : &server_thread;
    retire_reply_slot_locked(slot);
    if ((options_.flags & GBX_ENDPOINT_FLAG_PRIORITY_INHERITANCE) != 0U) {
      recompute_and_restore_server_priority_locked(*handling_server, scheduler);
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Expected<GbxClientUnblockStatus> query_reply_token_status(
      GbxReplyToken reply_token) const noexcept {
    foundation::ScopedInterruptLock guard(lock_);
    auto resolved_slot = resolve_reply_slot_locked(reply_token);
    if (!resolved_slot) {
      return resolved_slot.error();
    }
    const ReplySlot& slot = reply_slots_[resolved_slot.value()];
    GbxClientUnblockStatus status{};
    status.struct_size = sizeof(GbxClientUnblockStatus);
    status.reason = slot.unblock_reason;
    status.is_unblocked = slot.client_unblocked ? 1U : 0U;
    status.reply_token = reply_token;
    status.client_process_id =
        (slot.client_process != nullptr) ? slot.client_process->process_id() : 0U;
    status.client_thread_id =
        (slot.client_thread != nullptr) ? slot.client_thread->thread_id() : 0U;
    return status;
  }

  [[nodiscard]] GbxPulseQueueStats pulse_stats() const noexcept {
    foundation::ScopedInterruptLock guard(lock_);
    return pulse_queue_.stats();
  }

  void close_endpoint(process::Scheduler* scheduler = nullptr) noexcept {
    foundation::ScopedInterruptLock guard(lock_);
    if (closed_) {
      return;
    }
    closed_ = true;
    pulse_queue_.clear();

    for (auto& reply_slot : reply_slots_) {
      if (reply_slot.occupied) {
        process::Thread* handling_server = reply_slot.handling_server_thread;
        retire_reply_slot_locked(reply_slot);
        if (handling_server != nullptr &&
            (options_.flags & GBX_ENDPOINT_FLAG_PRIORITY_INHERITANCE) != 0U) {
          recompute_and_restore_server_priority_locked(*handling_server, scheduler);
        }
      }
    }

    for (auto& pending : pending_sends_) {
      if (pending.occupied && !pending.completed) {
        pending.extracted_handles.release_all();
        pending.completion_status = foundation::StatusCode::PeerClosed;
        pending.completed = true;
        if (pending.client_thread != nullptr) {
          pending.client_thread->set_ipc_server_target(nullptr);
          if (scheduler != nullptr) {
            (void)scheduler->make_ready(*pending.client_thread);
          } else {
            pending.client_thread->set_state(GBX_THREAD_READY);
          }
        }
      }
    }

    if (primary_server_thread_ != nullptr &&
        (options_.flags & GBX_ENDPOINT_FLAG_PRIORITY_INHERITANCE) != 0U) {
      recompute_and_restore_server_priority_locked(*primary_server_thread_, scheduler);
    }

    while (!receive_waiters_.empty()) {
      process::Thread* waiter = receive_waiters_.pop_front();
      if (waiter != nullptr) {
        if (scheduler != nullptr) {
          (void)scheduler->make_ready(*waiter);
        } else {
          waiter->set_state(GBX_THREAD_READY);
        }
      }
    }

    update_signals(GBX_SIGNAL_READABLE | GBX_SIGNAL_WRITABLE, GBX_SIGNAL_PEER_CLOSED);
  }

  void destroy_self() noexcept override {
    close_endpoint(nullptr);
    if (destruction_callback_ != nullptr) {
      destruction_callback_(destruction_context_, this);
    }
  }

 private:
  struct PendingSendSlot {
    bool occupied{false};
    bool moved_to_reply_slot{false};
    bool completed{false};
    std::uint8_t donated_priority{0};
    std::uint16_t linked_reply_slot_index{0};
    std::uint32_t generation{1};
    std::uint32_t linked_reply_generation{0};
    std::uint64_t enqueue_sequence{0};
    process::Process* client_process{nullptr};
    process::Thread* client_thread{nullptr};
    const architecture::IUserMemoryAccess* client_user_access{nullptr};
    GbxMessageHeader request_header{};
    std::array<GbxConstScatterBuffer, GBX_CHANNEL_MAX_SCATTER_BUFFERS> send_buffers{};
    std::size_t send_buffer_count{0};
    std::size_t total_send_bytes{0};
    std::array<GbxScatterBuffer, GBX_CHANNEL_MAX_SCATTER_BUFFERS> reply_buffers{};
    std::size_t reply_buffer_count{0};
    std::size_t total_reply_capacity_bytes{0};
    HandleTransferEngine::ExtractedBatch extracted_handles{};
    GbxMessageHeader reply_header{};
    std::size_t actual_reply_bytes{0};
    HandleTransferEngine::ExtractedBatch reply_handles{};
    foundation::Status completion_status{foundation::StatusCode::Ok};
  };

  struct ReplySlot {
    bool occupied{false};
    bool client_unblocked{false};
    GbxClientUnblockReason unblock_reason{GBX_UNBLOCK_REASON_NONE};
    std::uint8_t donated_priority{0};
    std::uint16_t pending_send_slot_index{0};
    std::uint32_t generation{1};
    std::uint32_t pending_send_generation{0};
    std::uint32_t active_copy_pins{0};
    process::Process* client_process{nullptr};
    process::Thread* client_thread{nullptr};
    process::Thread* handling_server_thread{nullptr};
    const architecture::IUserMemoryAccess* client_user_access{nullptr};
    GbxMessageHeader request_header{};
    std::array<GbxConstScatterBuffer, GBX_CHANNEL_MAX_SCATTER_BUFFERS> send_buffers{};
    std::size_t send_buffer_count{0};
    std::size_t total_send_bytes{0};
    std::array<GbxScatterBuffer, GBX_CHANNEL_MAX_SCATTER_BUFFERS> reply_buffers{};
    std::size_t reply_buffer_count{0};
    std::size_t total_reply_capacity_bytes{0};
    std::size_t written_reply_high_water{0};
  };

  [[nodiscard]] bool check_domain_compatibility_locked(
      const process::Process& caller_process) const noexcept {
    if ((options_.flags & GBX_ENDPOINT_FLAG_ISOLATE_SECURITY_DOMAIN) == 0U ||
        server_process_ == nullptr) {
      return true;
    }
    const GbxSecurityDomainId server_domain =
        server_process_->security_context().security_domain_id;
    const GbxSecurityDomainId caller_domain =
        caller_process.security_context().security_domain_id;
    if (server_domain == GBX_SECURITY_DOMAIN_SYSTEM ||
        caller_domain == GBX_SECURITY_DOMAIN_SYSTEM) {
      return true;
    }
    return server_domain == caller_domain;
  }

  static void return_extracted_handles_on_abort(
      process::Process& client_process, std::span<const GbxTransferredHandle> original_descriptors,
      HandleTransferEngine::ExtractedBatch& batch) noexcept {
    for (std::size_t index = 0; index < batch.count; ++index) {
      if (index < original_descriptors.size() &&
          original_descriptors[index].mode == GBX_HANDLE_TRANSFER_MOVE &&
          batch.items[index].object) {
        (void)client_process.handle_table().insert(std::move(batch.items[index].object),
                                                   batch.items[index].rights);
      } else {
        batch.items[index].object.reset();
      }
    }
    batch.count = 0;
  }

  [[nodiscard]] foundation::Optional<std::uint16_t> allocate_pending_send_slot_locked() noexcept {
    for (std::uint16_t index = 0; index < kMaxPendingSenders; ++index) {
      if (!pending_sends_[index].occupied) {
        return foundation::Optional<std::uint16_t>{index};
      }
    }
    return foundation::kNullOpt;
  }

  void release_pending_send_slot_locked(PendingSendSlot& slot) noexcept {
    slot.extracted_handles.release_all();
    slot.reply_handles.release_all();
    slot.occupied = false;
    slot.moved_to_reply_slot = false;
    slot.completed = false;
    slot.client_process = nullptr;
    slot.client_thread = nullptr;
    slot.send_buffer_count = 0;
    slot.reply_buffer_count = 0;
    ++slot.generation;
    if (slot.generation == 0) {
      slot.generation = 1;
    }
  }

  [[nodiscard]] foundation::Optional<std::uint16_t> allocate_reply_slot_locked() noexcept {
    const std::size_t limit = (options_.max_concurrent_replies > 0 &&
                               options_.max_concurrent_replies < kMaxConcurrentReplies)
                                  ? options_.max_concurrent_replies
                                  : kMaxConcurrentReplies;
    for (std::size_t index = 0; index < limit; ++index) {
      if (!reply_slots_[index].occupied) {
        return foundation::Optional<std::uint16_t>{static_cast<std::uint16_t>(index)};
      }
    }
    return foundation::kNullOpt;
  }

  void retire_reply_slot_locked(ReplySlot& slot) noexcept {
    slot.occupied = false;
    slot.client_unblocked = false;
    slot.unblock_reason = GBX_UNBLOCK_REASON_NONE;
    slot.active_copy_pins = 0;
    slot.client_process = nullptr;
    slot.client_thread = nullptr;
    slot.handling_server_thread = nullptr;
    slot.send_buffer_count = 0;
    slot.reply_buffer_count = 0;
    slot.written_reply_high_water = 0;
    ++slot.generation;
    if (slot.generation == 0) {
      slot.generation = 1;
    }
  }

  [[nodiscard]] foundation::Expected<std::uint16_t> resolve_reply_slot_locked(
      GbxReplyToken token) const noexcept {
    if (token == GBX_REPLY_TOKEN_INVALID) {
      return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    if (gbx_reply_token_endpoint_tag(token) != endpoint_tag_) {
      return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    const std::uint16_t slot_index = gbx_reply_token_slot(token);
    if (slot_index >= kMaxConcurrentReplies) {
      return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    const ReplySlot& slot = reply_slots_[slot_index];
    if (!slot.occupied || slot.generation != gbx_reply_token_generation(token)) {
      return foundation::Status{foundation::StatusCode::StaleHandle};
    }
    return slot_index;
  }

  [[nodiscard]] foundation::Optional<std::uint16_t> find_highest_priority_pending_send_locked()
      const noexcept {
    foundation::Optional<std::uint16_t> best_index = foundation::kNullOpt;
    std::uint8_t best_priority = 0;
    std::uint64_t best_sequence = 0;

    for (std::uint16_t index = 0; index < kMaxPendingSenders; ++index) {
      const PendingSendSlot& slot = pending_sends_[index];
      if (!slot.occupied || slot.moved_to_reply_slot || slot.completed) {
        continue;
      }
      if (!best_index.has_value() || slot.donated_priority > best_priority ||
          (slot.donated_priority == best_priority && slot.enqueue_sequence < best_sequence)) {
        best_index.emplace(index);
        best_priority = slot.donated_priority;
        best_sequence = slot.enqueue_sequence;
      }
    }
    return best_index;
  }

  [[nodiscard]] process::Thread* select_boost_target_server_locked() noexcept {
    if (!receive_waiters_.empty()) {
      return receive_waiters_.front();
    }
    return primary_server_thread_;
  }

  // Walks transitive blocking edges across both nested SynchronousEndpoint targets and
  // PriorityInheritanceMutex owners to reject RPC cycles before deadlock can occur.
  [[nodiscard]] static bool would_cause_rpc_cycle_locked(
      const process::Thread& caller_thread, const process::Thread& target_server) noexcept {
    const process::Thread* cursor = &target_server;
    for (std::size_t depth = 0; cursor != nullptr && depth < kMaxInheritanceChainDepth; ++depth) {
      if (cursor == &caller_thread) {
        return true;
      }
      if (cursor->ipc_server_target() != nullptr) {
        cursor = cursor->ipc_server_target();
      } else if (cursor->blocked_mutex() != nullptr) {
        cursor = cursor->blocked_mutex()->owner();
      } else {
        break;
      }
    }
    return false;
  }

  // Transitively boosts `target_thread` and every downstream server or PriorityInheritanceMutex
  // owner on which `target_thread` is currently blocked.
  static void propagate_transitive_priority_boost_locked(process::Thread* target_thread,
                                                         std::uint8_t donor_priority,
                                                         process::Scheduler* scheduler) noexcept {
    process::Thread* cursor = target_thread;
    for (std::size_t depth = 0; cursor != nullptr && depth < kMaxInheritanceChainDepth; ++depth) {
      if (donor_priority <= cursor->effective_priority()) {
        break;
      }
      cursor->set_effective_priority(donor_priority);
      if (scheduler != nullptr) {
        scheduler->notify_priority_changed(*cursor, donor_priority);
      }
      if (cursor->ipc_server_target() != nullptr) {
        cursor = cursor->ipc_server_target();
      } else if (cursor->blocked_mutex() != nullptr) {
        cursor = cursor->blocked_mutex()->owner();
      } else {
        break;
      }
    }
  }

  // Recomputes the exact effective scheduling priority for `server_thread` from its base_priority
  // and all remaining active ReplySlots and queued PendingSendSlots, restoring lower priority
  // immediately once the highest-priority client transaction replies or times out.
  void recompute_and_restore_server_priority_locked(process::Thread& server_thread,
                                                    process::Scheduler* scheduler) noexcept {
    std::uint8_t required_priority = server_thread.base_priority();

    for (const auto& reply_slot : reply_slots_) {
      if (reply_slot.occupied && !reply_slot.client_unblocked &&
          reply_slot.handling_server_thread == &server_thread) {
        const std::uint8_t live_client_priority =
            (reply_slot.client_thread != nullptr) ? reply_slot.client_thread->effective_priority()
                                                  : reply_slot.donated_priority;
        if (live_client_priority > required_priority) {
          required_priority = live_client_priority;
        }
      }
    }

    if (&server_thread == primary_server_thread_) {
      for (const auto& pending : pending_sends_) {
        if (pending.occupied && !pending.moved_to_reply_slot && !pending.completed) {
          const std::uint8_t live_pending_priority =
              (pending.client_thread != nullptr) ? pending.client_thread->effective_priority()
                                                 : pending.donated_priority;
          if (live_pending_priority > required_priority) {
            required_priority = live_pending_priority;
          }
        }
      }
    }

    if (server_thread.effective_priority() != required_priority) {
      server_thread.set_effective_priority(required_priority);
      if (scheduler != nullptr) {
        scheduler->notify_priority_changed(server_thread, required_priority);
      }
    }

    if (server_thread.ipc_server_target() != nullptr && required_priority > server_thread.base_priority()) {
      propagate_transitive_priority_boost_locked(server_thread.ipc_server_target(),
                                                 required_priority, scheduler);
    }
  }

  void wake_one_receiver_locked(std::uint8_t incoming_priority,
                                process::Scheduler* scheduler) noexcept {
    process::Thread* receiver = receive_waiters_.pop_front();
    if (receiver == nullptr) {
      return;
    }
    if ((options_.flags & GBX_ENDPOINT_FLAG_PRIORITY_INHERITANCE) != 0U &&
        incoming_priority > receiver->effective_priority()) {
      receiver->set_effective_priority(incoming_priority);
      if (scheduler != nullptr) {
        scheduler->notify_priority_changed(*receiver, incoming_priority);
      }
    }
    if (scheduler != nullptr) {
      (void)scheduler->make_ready(*receiver);
    } else {
      receiver->set_state(GBX_THREAD_READY);
    }
  }

  void refresh_signals_locked() noexcept {
    if (closed_) {
      return;
    }
    const bool has_readable =
        !pulse_queue_.empty() || find_highest_priority_pending_send_locked().has_value();
    bool has_free_send_slot = false;
    for (const auto& slot : pending_sends_) {
      if (!slot.occupied) {
        has_free_send_slot = true;
        break;
      }
    }

    GbxSignalMask clear_mask = GBX_SIGNAL_NONE;
    GbxSignalMask set_mask = GBX_SIGNAL_NONE;
    if (has_readable) {
      set_mask |= GBX_SIGNAL_READABLE;
    } else {
      clear_mask |= GBX_SIGNAL_READABLE;
    }
    if (has_free_send_slot) {
      set_mask |= GBX_SIGNAL_WRITABLE;
    } else {
      clear_mask |= GBX_SIGNAL_WRITABLE;
    }
    update_signals(clear_mask, set_mask);
  }

  mutable foundation::InterruptSafeSpinLock lock_{};
  std::uint16_t endpoint_tag_{1};
  bool closed_{false};
  process::Process* server_process_{nullptr};
  process::Thread* primary_server_thread_{nullptr};
  GbxSynchronousEndpointOptions options_{};
  DestructionCallback destruction_callback_{nullptr};
  void* destruction_context_{nullptr};
  std::uint64_t next_send_sequence_{0};
  PriorityPulseQueue<kPulseQueueCapacity> pulse_queue_{};
  std::array<PendingSendSlot, kMaxPendingSenders> pending_sends_{};
  std::array<ReplySlot, kMaxConcurrentReplies> reply_slots_{};
  foundation::IntrusiveList<process::Thread, process::WaitQueueListTag> receive_waiters_{};
};

}  // namespace gbx::kernel::messaging
