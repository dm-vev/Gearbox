/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   MessageChannel.h
 *
 * Deterministic World0 IPC channel ABI: generation-tagged reply tokens,
 * 32-byte message header, rights-attenuating handle transfer, synchronous
 * Send-Receive-Reply + partial streaming, and async buffered channel pairs.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/SecurityIdentity.h"
#include "gbx/Kernel/Abi/Core/Status.h"
#include "gbx/Kernel/Abi/Core/SystemCallGate.h"
#include "gbx/Kernel/Abi/Core/WaitSet.h"
#include "gbx/Kernel/Abi/Messaging/Pulse.h"

#ifdef __cplusplus
extern "C" {
#endif

// Architectural limits for deterministic World0 SRAM execution (zero unbounded allocations).
#define GBX_CHANNEL_MAX_TRANSFERRED_HANDLES 8U
#define GBX_CHANNEL_MAX_SCATTER_BUFFERS 16U
#define GBX_CHANNEL_DEFAULT_ASYNC_MAX_MESSAGES 32U
#define GBX_CHANNEL_DEFAULT_ASYNC_MAX_BYTES 16384U
#define GBX_CHANNEL_MAX_ASYNC_MESSAGE_BYTES 2048U
#define GBX_CHANNEL_DEFAULT_ASYNC_MAX_HANDLES 32U

// Extended Messaging SystemCallGate sub-opcodes in unoccupied 0x04xx slots (complements SystemCallGate.h).
typedef enum GbxMessagingSystemCallExtension : uint32_t {
  GBX_SYSCALL_CHANNEL_READ_ASYNC = 0x0406U,
  GBX_SYSCALL_ENDPOINT_CREATE_SYNCHRONOUS = 0x0407U,
  GBX_SYSCALL_CHANNEL_READ_MESSAGE_BYTES = 0x0409U,
  GBX_SYSCALL_CHANNEL_WRITE_REPLY_BYTES = 0x040AU,
  GBX_SYSCALL_SERVICE_HEARTBEAT = 0x0413U,
  GBX_SYSCALL_SERVICE_WATCH = 0x0414U,
  GBX_SYSCALL_TOPIC_REGISTER = 0x0423U,
} GbxMessagingSystemCallExtension;

// 64-bit generation-tagged reply capability issued to a SynchronousEndpoint server upon receive():
//   bits [15:0]  = ReplySlot index
//   bits [47:16] = 32-bit monotonic slot generation (catches double-reply or stale tokens)
//   bits [63:48] = 16-bit endpoint instance tag
typedef uint64_t GbxReplyToken;
#define GBX_REPLY_TOKEN_INVALID ((GbxReplyToken)0ULL)

static inline GbxReplyToken gbx_reply_token_make(uint16_t endpoint_tag, uint32_t generation,
                                                 uint16_t slot_index) {
  return ((GbxReplyToken)endpoint_tag << 48U) | ((GbxReplyToken)generation << 16U) |
         (GbxReplyToken)slot_index;
}

static inline uint16_t gbx_reply_token_slot(GbxReplyToken token) {
  return (uint16_t)(token & 0xFFFFULL);
}

static inline uint32_t gbx_reply_token_generation(GbxReplyToken token) {
  return (uint32_t)((token >> 16U) & 0xFFFFFFFFULL);
}

static inline uint16_t gbx_reply_token_endpoint_tag(GbxReplyToken token) {
  return (uint16_t)((token >> 48U) & 0xFFFFULL);
}

typedef enum GbxChannelMode : uint8_t {
  GBX_CHANNEL_MODE_ASYNC_BUFFERED = 0,       // Zircon-style bidirectional buffered Channel pair
  GBX_CHANNEL_MODE_SYNCHRONOUS_ENDPOINT = 1, // QNX-style zero-copy Send-Receive-Reply + Pulses
} GbxChannelMode;

typedef uint16_t GbxMessageFlags;
#define GBX_MESSAGE_FLAG_NONE ((GbxMessageFlags)0U)
#define GBX_MESSAGE_FLAG_HAS_HANDLES ((GbxMessageFlags)(1U << 0))
#define GBX_MESSAGE_FLAG_CANCELLABLE ((GbxMessageFlags)(1U << 1))
#define GBX_MESSAGE_FLAG_URGENT ((GbxMessageFlags)(1U << 2))
#define GBX_MESSAGE_FLAG_TRUNCATED ((GbxMessageFlags)(1U << 3))
#define GBX_MESSAGE_FLAG_PARTIAL_STREAM ((GbxMessageFlags)(1U << 4))

// Binary 32-byte protocol header shared across synchronous RPC calls and async Channel packets.
typedef struct GbxMessageHeader {
  uint32_t struct_size;          // Must be sizeof(GbxMessageHeader) == 32
  uint32_t transaction_id;       // Caller-assigned correlation ID
  uint16_t interface_ordinal;    // Subsystem / service contract selector
  uint16_t method_ordinal;       // Operation selector within interface
  GbxMessageFlags flags;         // GbxMessageFlags bitmask
  uint16_t handle_count;         // Attached handles (0 .. GBX_CHANNEL_MAX_TRANSFERRED_HANDLES)
  uint32_t payload_bytes;        // Total byte length across send or reply scatter buffers
  uint32_t reply_capacity_bytes; // Client's maximum reply buffer capacity (synchronous mode)
  GbxStatus status;              // Operation result code (GBX_STATUS_OK on request)
  uint32_t reserved;
} GbxMessageHeader;

typedef enum GbxHandleTransferMode : uint8_t {
  GBX_HANDLE_TRANSFER_MOVE = 0,      // Consumes sender handle (requires GBX_RIGHT_TRANSFER)
  GBX_HANDLE_TRANSFER_DUPLICATE = 1, // Retains sender handle (requires DUPLICATE | TRANSFER)
} GbxHandleTransferMode;

// Capability handle transfer descriptor with mandatory rights attenuation.
// On send: specifies source handle, narrowed attenuated_rights (or GBX_RIGHT_SAME_RIGHTS), and mode.
// On receive: populated by World0 with the newly installed handle in the receiver's HandleTable,
// the actual granted GbxHandleRights, and the kernel object's GbxObjectType.
typedef struct GbxTransferredHandle {
  GbxHandle handle;
  GbxHandleRights attenuated_rights;
  GbxObjectType expected_type;
  GbxHandleTransferMode mode;
  uint8_t reserved;
} GbxTransferredHandle;

typedef enum GbxReceiveKind : uint8_t {
  GBX_RECEIVE_KIND_NONE = 0,
  GBX_RECEIVE_KIND_MESSAGE = 1, // Synchronous client request with an active GbxReplyToken
  GBX_RECEIVE_KIND_PULSE = 2,   // Non-blocking 16-byte GbxPulse (reply_token == 0)
} GbxReceiveKind;

typedef uint8_t GbxReceiveInfoFlags;
#define GBX_RECEIVE_FLAG_NONE ((GbxReceiveInfoFlags)0U)
#define GBX_RECEIVE_FLAG_UNREAD_BYTES_REMAIN ((GbxReceiveInfoFlags)(1U << 0))
#define GBX_RECEIVE_FLAG_CLIENT_UNBLOCK_PULSE_ARMED ((GbxReceiveInfoFlags)(1U << 1))
#define GBX_RECEIVE_FLAG_PRIORITY_BOOST_APPLIED ((GbxReceiveInfoFlags)(1U << 2))

typedef enum GbxClientUnblockReason : uint8_t {
  GBX_UNBLOCK_REASON_NONE = 0,
  GBX_UNBLOCK_REASON_DEADLINE_EXPIRED = 1,
  GBX_UNBLOCK_REASON_THREAD_CANCELED = 2,
  GBX_UNBLOCK_REASON_PROCESS_TERMINATED = 3,
  GBX_UNBLOCK_REASON_ENDPOINT_CLOSED = 4,
} GbxClientUnblockReason;

// Kernel-verified sender identity and delivery envelope populated by SynchronousEndpoint::receive().
// All identity fields (sender_process_id, sender_thread_id, sender_security_context,
// sender_security_domain_id, sender_capabilities) are stamped directly by World0 and cannot be forged.
typedef struct GbxReceiveInfo {
  uint32_t struct_size;
  GbxReceiveKind receive_kind;
  uint8_t inherited_priority;
  uint16_t reserved_align;
  GbxReceiveInfoFlags flags;
  GbxProcessId sender_process_id;
  GbxThreadId sender_thread_id;
  GbxSecurityDomainId sender_security_domain_id;
  GbxReplyToken reply_token;
  GbxSecurityContext sender_security_context;
  GbxCapabilityMask sender_capabilities;
  uint32_t total_send_bytes;
  uint32_t copied_send_bytes;
  uint32_t max_reply_bytes;
  uint16_t transferred_handle_count;
  uint16_t reserved;
  GbxMessageHeader header;
  GbxPulse pulse;
} GbxReceiveInfo;

typedef uint32_t GbxSynchronousEndpointFlags;
#define GBX_ENDPOINT_FLAG_NONE ((GbxSynchronousEndpointFlags)0U)
// Emits GBX_PULSE_CODE_CLIENT_UNBLOCK (value64 = reply_token) to the server whenever a client
// blocked in REPLY state times out or cancels while the server is still processing its request.
#define GBX_ENDPOINT_FLAG_DELIVER_UNBLOCK_PULSES ((GbxSynchronousEndpointFlags)(1U << 0))
// Enables transitive Priority Inheritance from blocked clients to handling server threads.
#define GBX_ENDPOINT_FLAG_PRIORITY_INHERITANCE ((GbxSynchronousEndpointFlags)(1U << 1))
// Enforces strict numeric GbxSecurityDomainId isolation across client-server calls.
#define GBX_ENDPOINT_FLAG_ISOLATE_SECURITY_DOMAIN ((GbxSynchronousEndpointFlags)(1U << 2))

typedef struct GbxSynchronousEndpointOptions {
  uint32_t struct_size;
  GbxSynchronousEndpointFlags flags;
  uint32_t max_concurrent_replies;
  uint32_t pulse_queue_capacity;
} GbxSynchronousEndpointOptions;

// Parameters for QNX-style zero-copy synchronous Send-Receive-Reply invocation.
typedef struct GbxSynchronousCallParams {
  uint32_t struct_size;
  uint32_t flags;
  const GbxMessageHeader* request_header;
  const GbxConstScatterBuffer* send_buffers;
  size_t send_buffer_count;
  const GbxTransferredHandle* send_handles;
  size_t send_handle_count;
  GbxMessageHeader* out_reply_header;
  const GbxScatterBuffer* reply_buffers;
  size_t reply_buffer_count;
  GbxTransferredHandle* out_reply_handles;
  size_t reply_handle_capacity;
  size_t* out_reply_bytes_received;
  size_t* out_reply_handles_received;
  GbxDeadlineNanoseconds deadline_ns;
} GbxSynchronousCallParams;

// Arbitrary-offset zero-copy scatter-gather read from a blocked client's send buffers.
// Enables VirtualFileSystem / ResourceManager servers to stream large payloads directly from
// client PSRAM into SD/DMA or target arenas without intermediate staging buffers.
typedef struct GbxPartialMessageReadParams {
  uint32_t struct_size;
  uint32_t flags;
  GbxReplyToken reply_token;
  size_t source_offset_bytes;
  const GbxScatterBuffer* destination_buffers;
  size_t destination_buffer_count;
  size_t* out_bytes_copied;
} GbxPartialMessageReadParams;

// Arbitrary-offset zero-copy scatter-gather write directly into a blocked client's reply buffers
// prior to completing the transaction with reply().
typedef struct GbxPartialReplyWriteParams {
  uint32_t struct_size;
  uint32_t flags;
  GbxReplyToken reply_token;
  size_t destination_offset_bytes;
  const GbxConstScatterBuffer* source_buffers;
  size_t source_buffer_count;
  size_t* out_bytes_copied;
} GbxPartialReplyWriteParams;

typedef struct GbxClientUnblockStatus {
  uint32_t struct_size;
  GbxClientUnblockReason reason;
  uint8_t is_unblocked;
  uint16_t reserved;
  GbxReplyToken reply_token;
  GbxProcessId client_process_id;
  GbxThreadId client_thread_id;
} GbxClientUnblockStatus;

// Zircon-style bidirectional asynchronous buffered Channel pair configuration and operations.
typedef uint32_t GbxAsyncChannelFlags;
#define GBX_ASYNC_CHANNEL_FLAG_NONE ((GbxAsyncChannelFlags)0U)

typedef struct GbxAsyncChannelCreateOptions {
  uint32_t struct_size;
  uint32_t max_queued_messages; // Bounded packet count quota per direction
  uint32_t max_queued_bytes;    // Bounded aggregate payload byte quota per direction
  uint32_t max_queued_handles;  // Bounded in-flight transferred handle quota per direction
  GbxAsyncChannelFlags flags;
} GbxAsyncChannelCreateOptions;

typedef struct GbxChannelPairHandles {
  GbxHandle first_endpoint;
  GbxHandle second_endpoint;
} GbxChannelPairHandles;

typedef uint32_t GbxAsyncReadFlags;
#define GBX_ASYNC_READ_FLAG_NONE ((GbxAsyncReadFlags)0U)
// If destination buffers or handle array are too small, truncates and closes excess handles
// instead of leaving the message queued and returning BufferTooSmall.
#define GBX_ASYNC_READ_FLAG_MAY_DISCARD ((GbxAsyncReadFlags)(1U << 0))
// Inspects header and required byte/handle sizes without dequeuing the front packet.
#define GBX_ASYNC_READ_FLAG_PEEK ((GbxAsyncReadFlags)(1U << 1))

typedef struct GbxAsyncReadResult {
  uint32_t struct_size;
  uint32_t actual_bytes;
  uint32_t copied_bytes;
  uint16_t actual_handles;
  uint16_t copied_handles;
  uint32_t remaining_messages;
  GbxProcessId sender_process_id;
  GbxMonotonicNanoseconds timestamp_ns;
} GbxAsyncReadResult;

typedef struct GbxChannelStats {
  uint32_t struct_size;
  GbxChannelMode mode;
  uint8_t peer_closed;
  uint16_t reserved;
  uint32_t queued_messages;
  uint32_t queued_bytes;
  uint32_t queued_handles;
  uint32_t max_queued_messages;
  uint32_t max_queued_bytes;
  uint32_t max_queued_handles;
  uint64_t total_messages_sent;
  uint64_t total_messages_received;
  uint64_t quota_rejections;
} GbxChannelStats;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(sizeof(GbxMessageHeader) == 32);
static_assert(sizeof(GbxTransferredHandle) == 12);
static_assert(sizeof(GbxChannelPairHandles) == 8);
static_assert(std::is_trivially_copyable_v<GbxMessageHeader>);
static_assert(std::is_trivially_copyable_v<GbxTransferredHandle>);
static_assert(std::is_trivially_copyable_v<GbxReceiveInfo>);
static_assert(std::is_trivially_copyable_v<GbxSynchronousEndpointOptions>);
static_assert(std::is_trivially_copyable_v<GbxSynchronousCallParams>);
static_assert(std::is_trivially_copyable_v<GbxPartialMessageReadParams>);
static_assert(std::is_trivially_copyable_v<GbxPartialReplyWriteParams>);
static_assert(std::is_trivially_copyable_v<GbxClientUnblockStatus>);
static_assert(std::is_trivially_copyable_v<GbxAsyncChannelCreateOptions>);
static_assert(std::is_trivially_copyable_v<GbxChannelPairHandles>);
static_assert(std::is_trivially_copyable_v<GbxAsyncReadResult>);
static_assert(std::is_trivially_copyable_v<GbxChannelStats>);
#endif
