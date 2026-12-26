/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiIpc
 * File:   MessageHeader.hpp
 *
 * Layer 2 inter-process messaging, RPC, pulse, and event-bus API header for message header.
 * Primary types: ProtocolIdTag, TransactionIdTag, MessageFlag, MessageFlags.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Hash.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::ipc {

// Deterministic architectural bounds matching the Gearbox6 messaging subsystem.
inline constexpr std::size_t kMaxTransferredHandles = 8U;
inline constexpr std::size_t kMaxScatterBuffers = 16U;
inline constexpr std::uint32_t kMaxAsyncMessageBytes = 2048U;
inline constexpr std::uint32_t kMaxSyncInlineBytes = 65536U;
inline constexpr std::uint32_t kDefaultChannelMaxMessages = 32U;
inline constexpr std::uint32_t kDefaultChannelMaxBytes = 16384U;
inline constexpr std::uint32_t kDefaultChannelMaxHandles = 32U;

using InterfaceOrdinal = std::uint16_t;
using MethodOrdinal = std::uint16_t;
using SchemaVersion = std::uint16_t;

struct ProtocolIdTag {};
using ProtocolId = foundation::StrongId<ProtocolIdTag, InterfaceOrdinal>;

struct TransactionIdTag {};
using TransactionId = foundation::StrongId<TransactionIdTag, std::uint32_t>;

// Folds a 64-bit compile-time FNV-1a service contract name across all four 16-bit lanes
// into a non-zero 16-bit ProtocolId carried losslessly inside `MessageHeader::interface_ordinal`.
[[nodiscard]] constexpr ProtocolId protocol_id_from_name(std::string_view contract_name) noexcept {
  if (contract_name.empty()) {
    return ProtocolId::invalid();
  }
  const std::uint64_t h64 = foundation::hash_fnv1a_64(contract_name);
  const std::uint32_t folded32 =
      static_cast<std::uint32_t>((h64 >> 32U) ^ (h64 & 0xFFFF'FFFFULL));
  const auto folded16 =
      static_cast<InterfaceOrdinal>(((folded32 >> 16U) ^ folded32) & 0xFFFFU);
  return ProtocolId{folded16 != 0U ? folded16 : static_cast<InterfaceOrdinal>(1U)};
}

// Low 10 bits (`0..9`) of `MessageHeader::flags`; bits `0..4` match kernel `GbxMessageFlags` 1-to-1,
// while bits `10..15` encode the 6-bit wire `SchemaVersion` (`1..63`).
enum class MessageFlag : std::uint32_t {
  None = 0U,
  HasHandles = (1U << 0),
  Cancellable = (1U << 1),
  Urgent = (1U << 2),
  Truncated = (1U << 3),
  PartialStream = (1U << 4),
  IsReply = (1U << 5),
  IsErrorReply = (1U << 6),
  OneWay = (1U << 7),
  HasPayloadCrc32 = (1U << 8),
  RetainedEvent = (1U << 9),
};

class MessageFlags : public foundation::Flags<MessageFlag> {
 public:
  using Base = foundation::Flags<MessageFlag>;
  using Base::Base;

  constexpr MessageFlags() noexcept = default;
  constexpr MessageFlags(Base base_flags) noexcept : Base(base_flags) {}

  static constexpr MessageFlag None = MessageFlag::None;
  static constexpr MessageFlag HasHandles = MessageFlag::HasHandles;
  static constexpr MessageFlag Cancellable = MessageFlag::Cancellable;
  static constexpr MessageFlag Urgent = MessageFlag::Urgent;
  static constexpr MessageFlag Truncated = MessageFlag::Truncated;
  static constexpr MessageFlag PartialStream = MessageFlag::PartialStream;
  static constexpr MessageFlag IsReply = MessageFlag::IsReply;
  static constexpr MessageFlag IsErrorReply = MessageFlag::IsErrorReply;
  static constexpr MessageFlag OneWay = MessageFlag::OneWay;
  static constexpr MessageFlag HasPayloadCrc32 = MessageFlag::HasPayloadCrc32;
  static constexpr MessageFlag RetainedEvent = MessageFlag::RetainedEvent;

  [[nodiscard]] constexpr MessageFlags operator|(MessageFlags rhs) const noexcept {
    return MessageFlags{static_cast<Base>(*this) | static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr MessageFlags operator&(MessageFlags rhs) const noexcept {
    return MessageFlags{static_cast<Base>(*this) & static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr MessageFlags operator~() const noexcept {
    return MessageFlags{~static_cast<Base>(*this)};
  }

  constexpr MessageFlags& operator|=(MessageFlags rhs) noexcept {
    static_cast<Base&>(*this) |= static_cast<Base>(rhs);
    return *this;
  }

  constexpr MessageFlags& operator&=(MessageFlags rhs) noexcept {
    static_cast<Base&>(*this) &= static_cast<Base>(rhs);
    return *this;
  }

  [[nodiscard]] constexpr bool operator==(const MessageFlags&) const noexcept = default;
};

[[nodiscard]] constexpr MessageFlags operator|(MessageFlag lhs, MessageFlag rhs) noexcept {
  return MessageFlags{lhs} | MessageFlags{rhs};
}

[[nodiscard]] constexpr MessageFlags operator|(MessageFlags lhs, MessageFlag rhs) noexcept {
  return lhs | MessageFlags{rhs};
}

[[nodiscard]] constexpr MessageFlags operator|(MessageFlag lhs, MessageFlags rhs) noexcept {
  return MessageFlags{lhs} | rhs;
}

enum class HandleTransferMode : std::uint8_t {
  Move = 0,       // Consumes sender handle (requires HandleRight::Transfer)
  Duplicate = 1,  // Retains sender handle (requires HandleRight::Duplicate | Transfer)
};

// 12-byte wire capability transfer descriptor enforcing mandatory rights attenuation across IPC.
// `move_handle` strictly requires an rvalue `system::DescriptorHandle&&` (and explicitly deletes
// `system::BorrowedHandle`) so RAII `DescriptorHandle` lvalues can never implicitly convert into a
// non-owning move descriptor and double-close a recycled handle table slot.
// Prefer `OutboundHandleBatch` or `MessageWriter::attach_handle_move` for fail-safe RAII rollback
// when a send call may fail before kernel handle extraction.
struct TransferredHandleDescriptor {
  system::BorrowedHandle handle{};
  system::HandleRights attenuated_rights{system::HandleRights::same_rights()};
  system::ObjectKind expected_kind{system::ObjectKind::None};
  HandleTransferMode mode{HandleTransferMode::Move};
  std::uint8_t reserved{0};

  [[nodiscard]] static TransferredHandleDescriptor move_handle(
      system::DescriptorHandle&& owned_source_handle,
      system::HandleRights target_rights = system::HandleRights::same_rights(),
      system::ObjectKind required_kind = system::ObjectKind::None) noexcept {
    const system::RawHandleValue raw = owned_source_handle.release();
    return TransferredHandleDescriptor{
        system::BorrowedHandle{raw}, target_rights, required_kind, HandleTransferMode::Move, 0U};
  }

  // Deleted so lvalue `DescriptorHandle` (which converts to `BorrowedHandle`) cannot silently
  // remain owned by the caller across a consuming `HandleTransferMode::Move` transfer.
  static TransferredHandleDescriptor move_handle(
      system::BorrowedHandle,
      system::HandleRights = system::HandleRights::same_rights(),
      system::ObjectKind = system::ObjectKind::None) = delete;

  [[nodiscard]] static constexpr TransferredHandleDescriptor duplicate_handle(
      system::BorrowedHandle source_handle,
      system::HandleRights target_rights = system::HandleRights::same_rights(),
      system::ObjectKind required_kind = system::ObjectKind::None) noexcept {
    return TransferredHandleDescriptor{
        source_handle, target_rights, required_kind, HandleTransferMode::Duplicate, 0U};
  }

  [[nodiscard]] constexpr bool is_valid() const noexcept { return handle.is_valid(); }
};

// Move-only RAII staging batch pairing up to 8 `TransferredHandleDescriptor` records with owning
// `system::DescriptorHandle` slots for `HandleTransferMode::Move`.
// Guarantees zero double-close on successful sends (`release_transferred_move_handles()`) and
// zero handle leaks when a send fails before kernel extraction (`~OutboundHandleBatch()`).
class OutboundHandleBatch {
 public:
  OutboundHandleBatch() noexcept = default;
  OutboundHandleBatch(const OutboundHandleBatch&) = delete;
  OutboundHandleBatch& operator=(const OutboundHandleBatch&) = delete;

  OutboundHandleBatch(OutboundHandleBatch&& other) noexcept
      : descriptors_(other.descriptors_),
        owned_moves_(std::move(other.owned_moves_)),
        count_(std::exchange(other.count_, 0U)) {
    other.descriptors_.fill(TransferredHandleDescriptor{});
  }

  OutboundHandleBatch& operator=(OutboundHandleBatch&& other) noexcept {
    if (this != &other) {
      clear();
      descriptors_ = other.descriptors_;
      owned_moves_ = std::move(other.owned_moves_);
      count_ = std::exchange(other.count_, 0U);
      other.descriptors_.fill(TransferredHandleDescriptor{});
    }
    return *this;
  }

  ~OutboundHandleBatch() noexcept { clear(); }

  void clear() noexcept {
    for (std::size_t idx = 0U; idx < count_; ++idx) {
      (void)owned_moves_[idx].reset();
      descriptors_[idx] = TransferredHandleDescriptor{};
    }
    count_ = 0U;
  }

  [[nodiscard]] constexpr std::size_t size() const noexcept { return count_; }
  [[nodiscard]] constexpr bool empty() const noexcept { return count_ == 0U; }

  [[nodiscard]] bool has_owned_move_handles() const noexcept {
    for (std::size_t idx = 0U; idx < count_; ++idx) {
      if (owned_moves_[idx].is_valid()) {
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] std::span<const TransferredHandleDescriptor> descriptors() const noexcept {
    return std::span<const TransferredHandleDescriptor>{descriptors_.data(), count_};
  }

  [[nodiscard]] foundation::Expected<std::uint16_t> add_move(
      system::DescriptorHandle&& source_handle,
      system::HandleRights attenuated_rights = system::HandleRights::same_rights(),
      system::ObjectKind expected_kind = system::ObjectKind::None) noexcept {
    system::DescriptorHandle owned{std::move(source_handle)};
    if (!owned.is_valid()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    if (attenuated_rights.empty()) {
      return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InsufficientRights});
    }
    if (count_ >= kMaxTransferredHandles) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::TooManyHandles});
    }
    const auto slot_index = static_cast<std::uint16_t>(count_);
    descriptors_[count_] = TransferredHandleDescriptor{
        owned.borrow(), attenuated_rights, expected_kind, HandleTransferMode::Move, 0U};
    owned_moves_[count_] = std::move(owned);
    ++count_;
    return slot_index;
  }

  static foundation::Expected<std::uint16_t> add_move(
      system::BorrowedHandle,
      system::HandleRights = system::HandleRights::same_rights(),
      system::ObjectKind = system::ObjectKind::None) = delete;

  [[nodiscard]] foundation::Expected<std::uint16_t> add_duplicate(
      system::BorrowedHandle source_handle,
      system::HandleRights attenuated_rights = system::HandleRights::same_rights(),
      system::ObjectKind expected_kind = system::ObjectKind::None) noexcept {
    if (!source_handle.is_valid()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    if (attenuated_rights.empty()) {
      return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InsufficientRights});
    }
    if (count_ >= kMaxTransferredHandles) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::TooManyHandles});
    }
    const auto slot_index = static_cast<std::uint16_t>(count_);
    descriptors_[count_] = TransferredHandleDescriptor{
        source_handle, attenuated_rights, expected_kind, HandleTransferMode::Duplicate, 0U};
    owned_moves_[count_] = system::DescriptorHandle{};
    ++count_;
    return slot_index;
  }

  // Detaches RAII ownership of all `Move` handles strictly after the kernel Call Gate has
  // consumed their slots from the calling process's HandleTable.
  void release_transferred_move_handles() noexcept {
    for (std::size_t idx = 0U; idx < count_; ++idx) {
      if (descriptors_[idx].mode == HandleTransferMode::Move) {
        (void)owned_moves_[idx].release();
        descriptors_[idx].handle = system::BorrowedHandle::invalid();
      }
    }
  }

 private:
  std::array<TransferredHandleDescriptor, kMaxTransferredHandles> descriptors_{};
  std::array<system::DescriptorHandle, kMaxTransferredHandles> owned_moves_{};
  std::size_t count_{0U};
};

// 32-byte wire-safe RPC and asynchronous IPC packet header matching the frozen World0
// `GbxMessageHeader` ABI layout byte-for-byte across 32-bit Xtensa LX7 and 64-bit Linux Host:
//   [0..3]   struct_size          (must equal 32)
//   [4..7]   transaction_id       (caller-assigned correlation ID)
//   [8..9]   interface_ordinal    (16-bit ProtocolId contract selector)
//   [10..11] method_ordinal       (16-bit operation selector within interface)
//   [12..13] flags                (bits [0..9] MessageFlag mask, bits [10..15] 6-bit SchemaVersion)
//   [14..15] handle_count         (0 .. kMaxTransferredHandles)
//   [16..19] payload_bytes        (total byte length across scatter buffers)
//   [20..23] reply_capacity_bytes (client's maximum reply buffer capacity)
//   [24..27] status_code          (32-bit signed foundation::Status raw code)
//   [28..31] payload_crc32        (optional IEEE 802.3 CRC-32 over payload bytes)
struct MessageHeader {
  static constexpr std::size_t kWireSizeBytes = 32U;
  static constexpr SchemaVersion kDefaultSchemaVersion = 1U;
  static constexpr SchemaVersion kMaxWireSchemaVersion = 63U;
  static constexpr std::uint16_t kFlagBitsMask = 0x03FFU;
  static constexpr std::uint16_t kSchemaVersionShift = 10U;
  static constexpr std::uint16_t kSchemaVersionBitsMask = 0xFC00U;

  [[nodiscard]] static constexpr std::uint16_t pack_wire_flags(
      MessageFlags flag_mask, SchemaVersion version) noexcept {
    const std::uint16_t clean_flags =
        static_cast<std::uint16_t>(flag_mask.bits() & kFlagBitsMask);
    const std::uint16_t encoded_ver =
        (version >= 1U && version <= kMaxWireSchemaVersion)
            ? static_cast<std::uint16_t>(version << kSchemaVersionShift)
            : std::uint16_t{0U};
    return static_cast<std::uint16_t>(clean_flags | encoded_ver);
  }

  std::uint32_t struct_size{static_cast<std::uint32_t>(kWireSizeBytes)};
  std::uint32_t transaction_id{0U};
  InterfaceOrdinal interface_ordinal{0U};
  MethodOrdinal method_ordinal{0U};
  std::uint16_t flags{pack_wire_flags(MessageFlags{}, kDefaultSchemaVersion)};
  std::uint16_t handle_count{0U};
  std::uint32_t payload_bytes{0U};
  std::uint32_t reply_capacity_bytes{0U};
  std::int32_t status_code{0};
  std::uint32_t payload_crc32{0U};

  [[nodiscard]] static constexpr MessageHeader make_request(
      ProtocolId target_protocol, MethodOrdinal target_method, TransactionId correlation_id,
      SchemaVersion version = kDefaultSchemaVersion,
      MessageFlags initial_flags = MessageFlags{MessageFlag::Cancellable}) noexcept {
    MessageHeader hdr{};
    hdr.struct_size = static_cast<std::uint32_t>(kWireSizeBytes);
    hdr.transaction_id = correlation_id.raw();
    hdr.interface_ordinal = target_protocol.raw();
    hdr.method_ordinal = target_method;
    hdr.flags = pack_wire_flags(initial_flags, version);
    return hdr;
  }

  [[nodiscard]] static constexpr MessageHeader make_one_way(
      ProtocolId target_protocol, MethodOrdinal target_method,
      SchemaVersion version = kDefaultSchemaVersion,
      MessageFlags extra_flags = {}) noexcept {
    MessageHeader hdr{};
    hdr.struct_size = static_cast<std::uint32_t>(kWireSizeBytes);
    hdr.interface_ordinal = target_protocol.raw();
    hdr.method_ordinal = target_method;
    hdr.flags = pack_wire_flags(extra_flags | MessageFlag::OneWay, version);
    return hdr;
  }

  [[nodiscard]] static constexpr MessageHeader make_reply(
      const MessageHeader& request_header, std::uint32_t reply_payload_bytes,
      foundation::Status operation_status = foundation::Status::ok(),
      MessageFlags extra_flags = {}) noexcept {
    MessageFlags reply_flags = extra_flags | MessageFlag::IsReply;
    if (!operation_status.is_ok()) {
      reply_flags |= MessageFlag::IsErrorReply;
    }
    const SchemaVersion ver =
        (request_header.schema_version() != 0U) ? request_header.schema_version()
                                                : kDefaultSchemaVersion;
    MessageHeader hdr{};
    hdr.struct_size = static_cast<std::uint32_t>(kWireSizeBytes);
    hdr.transaction_id = request_header.transaction_id;
    hdr.interface_ordinal = request_header.interface_ordinal;
    hdr.method_ordinal = request_header.method_ordinal;
    hdr.flags = pack_wire_flags(reply_flags, ver);
    hdr.payload_bytes = reply_payload_bytes;
    hdr.status_code = operation_status.raw();
    return hdr;
  }

  [[nodiscard]] constexpr ProtocolId protocol() const noexcept {
    return ProtocolId{interface_ordinal};
  }

  constexpr void set_protocol(ProtocolId target_protocol) noexcept {
    interface_ordinal = target_protocol.raw();
  }

  [[nodiscard]] constexpr TransactionId transaction() const noexcept {
    return TransactionId{transaction_id};
  }

  [[nodiscard]] constexpr SchemaVersion schema_version() const noexcept {
    return static_cast<SchemaVersion>((flags & kSchemaVersionBitsMask) >> kSchemaVersionShift);
  }

  constexpr void set_schema_version(SchemaVersion version) noexcept {
    const std::uint16_t ver_bits =
        (version >= 1U && version <= kMaxWireSchemaVersion)
            ? static_cast<std::uint16_t>(version << kSchemaVersionShift)
            : std::uint16_t{0U};
    flags = static_cast<std::uint16_t>((flags & kFlagBitsMask) | ver_bits);
  }

  [[nodiscard]] constexpr MessageFlags flag_set() const noexcept {
    return MessageFlags{static_cast<std::uint32_t>(flags & kFlagBitsMask)};
  }

  constexpr void set_flag_set(MessageFlags updated_flags) noexcept {
    const std::uint16_t clean_flags =
        static_cast<std::uint16_t>(updated_flags.bits() & kFlagBitsMask);
    flags = static_cast<std::uint16_t>((flags & kSchemaVersionBitsMask) | clean_flags);
  }

  [[nodiscard]] constexpr foundation::Status status() const noexcept {
    return foundation::Status{status_code};
  }

  constexpr void set_status(foundation::Status operation_status) noexcept {
    status_code = operation_status.raw();
    MessageFlags current = flag_set();
    if (!operation_status.is_ok()) {
      current.set(MessageFlag::IsErrorReply);
    } else {
      current.clear(MessageFlag::IsErrorReply);
    }
    set_flag_set(current);
  }

  [[nodiscard]] constexpr bool is_reply() const noexcept {
    return flag_set().has(MessageFlag::IsReply);
  }

  [[nodiscard]] constexpr bool is_error_reply() const noexcept {
    return flag_set().has(MessageFlag::IsErrorReply) || !status().is_ok();
  }

  [[nodiscard]] constexpr bool is_one_way() const noexcept {
    return flag_set().has(MessageFlag::OneWay);
  }

  [[nodiscard]] constexpr bool has_handles() const noexcept {
    return handle_count > 0U || flag_set().has(MessageFlag::HasHandles);
  }

  [[nodiscard]] constexpr foundation::Status validate(
      std::uint32_t max_allowed_payload = kMaxSyncInlineBytes) const noexcept {
    if (struct_size != kWireSizeBytes || interface_ordinal == 0U || schema_version() == 0U) {
      return foundation::StatusCode::MalformedPayload;
    }
    if (handle_count > kMaxTransferredHandles) {
      return foundation::StatusCode::TooManyHandles;
    }
    if (payload_bytes > max_allowed_payload) {
      return foundation::StatusCode::MessageTooLarge;
    }
    if ((handle_count > 0U) && !flag_set().has(MessageFlag::HasHandles)) {
      return foundation::StatusCode::MalformedPayload;
    }
    return foundation::Status::ok();
  }

  // Endian-safe canonical little-endian wire encoding matching `GbxMessageHeader` offsets 1-to-1.
  constexpr void encode_little_endian(
      std::span<std::uint8_t, kWireSizeBytes> out_wire) const noexcept {
    foundation::write_little_endian_u32(out_wire.data() + 0U, struct_size);
    foundation::write_little_endian_u32(out_wire.data() + 4U, transaction_id);
    foundation::write_little_endian_u16(out_wire.data() + 8U, interface_ordinal);
    foundation::write_little_endian_u16(out_wire.data() + 10U, method_ordinal);
    foundation::write_little_endian_u16(out_wire.data() + 12U, flags);
    foundation::write_little_endian_u16(out_wire.data() + 14U, handle_count);
    foundation::write_little_endian_u32(out_wire.data() + 16U, payload_bytes);
    foundation::write_little_endian_u32(out_wire.data() + 20U, reply_capacity_bytes);
    foundation::write_little_endian_u32(out_wire.data() + 24U,
                                        static_cast<std::uint32_t>(status_code));
    foundation::write_little_endian_u32(out_wire.data() + 28U, payload_crc32);
  }

  [[nodiscard]] static constexpr foundation::Expected<MessageHeader> decode_little_endian(
      std::span<const std::uint8_t> wire_bytes) noexcept {
    if (wire_bytes.size() < kWireSizeBytes) {
      return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    MessageHeader decoded{};
    decoded.struct_size = foundation::read_little_endian_u32(wire_bytes.data() + 0U);
    decoded.transaction_id = foundation::read_little_endian_u32(wire_bytes.data() + 4U);
    decoded.interface_ordinal = foundation::read_little_endian_u16(wire_bytes.data() + 8U);
    decoded.method_ordinal = foundation::read_little_endian_u16(wire_bytes.data() + 10U);
    decoded.flags = foundation::read_little_endian_u16(wire_bytes.data() + 12U);
    decoded.handle_count = foundation::read_little_endian_u16(wire_bytes.data() + 14U);
    decoded.payload_bytes = foundation::read_little_endian_u32(wire_bytes.data() + 16U);
    decoded.reply_capacity_bytes = foundation::read_little_endian_u32(wire_bytes.data() + 20U);
    decoded.status_code =
        static_cast<std::int32_t>(foundation::read_little_endian_u32(wire_bytes.data() + 24U));
    decoded.payload_crc32 = foundation::read_little_endian_u32(wire_bytes.data() + 28U);
    if (decoded.struct_size != kWireSizeBytes) {
      return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return decoded;
  }

  [[nodiscard]] constexpr bool operator==(const MessageHeader&) const noexcept = default;
};

static_assert(sizeof(MessageHeader) == 32U);
static_assert(alignof(MessageHeader) == 4U);
static_assert(std::is_trivially_copyable_v<MessageHeader>);
static_assert(std::is_standard_layout_v<MessageHeader>);
static_assert(std::has_unique_object_representations_v<MessageHeader>);
static_assert(offsetof(MessageHeader, struct_size) == 0U);
static_assert(offsetof(MessageHeader, transaction_id) == 4U);
static_assert(offsetof(MessageHeader, interface_ordinal) == 8U);
static_assert(offsetof(MessageHeader, method_ordinal) == 10U);
static_assert(offsetof(MessageHeader, flags) == 12U);
static_assert(offsetof(MessageHeader, handle_count) == 14U);
static_assert(offsetof(MessageHeader, payload_bytes) == 16U);
static_assert(offsetof(MessageHeader, reply_capacity_bytes) == 20U);
static_assert(offsetof(MessageHeader, status_code) == 24U);
static_assert(offsetof(MessageHeader, payload_crc32) == 28U);

static_assert(MessageHeader::make_request(protocol_id_from_name("gbx.ipc.test"), 7U,
                                          TransactionId{42U}, 3U)
                  .struct_size == 32U);
static_assert(MessageHeader::make_request(protocol_id_from_name("gbx.ipc.test"), 7U,
                                          TransactionId{42U}, 3U)
                  .schema_version() == 3U);
static_assert(MessageHeader::make_request(protocol_id_from_name("gbx.ipc.test"), 7U,
                                          TransactionId{42U}, 3U)
                  .flag_set()
                  .has(MessageFlag::Cancellable));
static_assert(MessageHeader::make_request(protocol_id_from_name("gbx.ipc.test"), 7U,
                                          TransactionId{42U}, 3U)
                  .validate()
                  .is_ok());

static_assert(sizeof(TransferredHandleDescriptor) == 12U);
static_assert(std::is_trivially_copyable_v<TransferredHandleDescriptor>);
static_assert(protocol_id_from_name("gbx.ipc.service_directory").is_valid());
static_assert(!protocol_id_from_name("").is_valid());

}  // namespace gbx::api::ipc
