/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiIpc
 * File:   MessageWriter.hpp
 *
 * Layer 2 inter-process messaging, RPC, pulse, and event-bus API header for message writer.
 * Primary types: TlvWireType, TlvGroupBookmark, MessageWriter, InlineMessageWriter.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Utf8.hpp"
#include "gbx/Foundation/Uuid.hpp"

namespace gbx::api::ipc {

// Wire type tags for schema-evolvable Tag-Length-Value (TLV) fields inside IPC payloads.
enum class TlvWireType : std::uint8_t {
  VariableBytes = 0,
  FixedU8 = 1,
  FixedU16 = 2,
  FixedU32 = 3,
  FixedU64 = 4,
  NestedGroup = 5,
  HandleAttachment = 6,
};

// Token returned by `MessageWriter::begin_tlv_group` to backpatch the nested byte length.
struct TlvGroupBookmark {
  std::size_t length_field_offset{0};
  std::size_t payload_start_offset{0};
  bool valid{false};
};

// Deterministic zero-heap binary serializer writing little-endian scalars, UTF-8 strings,
// padding-free bounded spans/arrays, TLV tagged fields, and RAII-owned attenuated handle transfers
// into a caller-supplied arena.
class MessageWriter {
 public:
  static constexpr std::size_t kTlvHeaderBytes = 8U;  // u16 tag + u8 wire_type + u8 rsv + u32 len

  MessageWriter() noexcept = default;

  explicit MessageWriter(std::span<std::uint8_t> target_arena) noexcept
      : arena_(target_arena) {}

  MessageWriter(const MessageWriter&) = delete;
  MessageWriter& operator=(const MessageWriter&) = delete;
  MessageWriter(MessageWriter&&) noexcept = default;
  MessageWriter& operator=(MessageWriter&&) noexcept = default;
  ~MessageWriter() noexcept = default;

  void bind_arena(std::span<std::uint8_t> target_arena) noexcept {
    arena_ = target_arena;
    reset();
  }

  void reset() noexcept {
    cursor_ = 0U;
    handles_.clear();
    sticky_error_ = foundation::Status::ok();
  }

  [[nodiscard]] constexpr bool is_ok() const noexcept { return sticky_error_.is_ok(); }
  [[nodiscard]] constexpr foundation::Status status() const noexcept { return sticky_error_; }
  [[nodiscard]] constexpr std::size_t written_bytes() const noexcept { return cursor_; }
  [[nodiscard]] constexpr std::size_t capacity_bytes() const noexcept { return arena_.size(); }

  [[nodiscard]] constexpr std::size_t remaining_bytes() const noexcept {
    return (cursor_ <= arena_.size()) ? (arena_.size() - cursor_) : 0U;
  }

  [[nodiscard]] std::span<const std::uint8_t> written_span() const noexcept {
    return arena_.subspan(0U, cursor_);
  }

  [[nodiscard]] std::span<const TransferredHandleDescriptor> attached_handles() const noexcept {
    return handles_.descriptors();
  }

  [[nodiscard]] constexpr std::uint16_t attached_handle_count() const noexcept {
    return static_cast<std::uint16_t>(handles_.size());
  }

  [[nodiscard]] bool has_owned_move_handles() const noexcept {
    return handles_.has_owned_move_handles();
  }

  // Detaches RAII ownership of all attached `Move` handles strictly after the kernel Call Gate
  // has atomically consumed them from the calling process's HandleTable.
  void release_transferred_move_handles() noexcept {
    handles_.release_transferred_move_handles();
  }

  // --- Scalar serializers (canonical little-endian) ---

  foundation::Status write_bool(bool flag_value) noexcept {
    return write_u8(flag_value ? 1U : 0U);
  }

  foundation::Status write_u8(std::uint8_t value) noexcept {
    std::uint8_t* dst = reserve_space(1U);
    if (dst == nullptr) {
      return sticky_error_;
    }
    dst[0] = value;
    return foundation::Status::ok();
  }

  foundation::Status write_i8(std::int8_t value) noexcept {
    return write_u8(static_cast<std::uint8_t>(value));
  }

  foundation::Status write_u16(std::uint16_t value) noexcept {
    std::uint8_t* dst = reserve_space(2U);
    if (dst == nullptr) {
      return sticky_error_;
    }
    foundation::write_little_endian_u16(dst, value);
    return foundation::Status::ok();
  }

  foundation::Status write_i16(std::int16_t value) noexcept {
    return write_u16(static_cast<std::uint16_t>(value));
  }

  foundation::Status write_u32(std::uint32_t value) noexcept {
    std::uint8_t* dst = reserve_space(4U);
    if (dst == nullptr) {
      return sticky_error_;
    }
    foundation::write_little_endian_u32(dst, value);
    return foundation::Status::ok();
  }

  foundation::Status write_i32(std::int32_t value) noexcept {
    return write_u32(static_cast<std::uint32_t>(value));
  }

  foundation::Status write_u64(std::uint64_t value) noexcept {
    std::uint8_t* dst = reserve_space(8U);
    if (dst == nullptr) {
      return sticky_error_;
    }
    foundation::write_little_endian_u64(dst, value);
    return foundation::Status::ok();
  }

  foundation::Status write_i64(std::int64_t value) noexcept {
    return write_u64(static_cast<std::uint64_t>(value));
  }

  foundation::Status write_status(foundation::Status operation_status) noexcept {
    return write_i32(operation_status.raw());
  }

  foundation::Status write_duration(foundation::Duration duration_value) noexcept {
    return write_i64(duration_value.nanoseconds());
  }

  foundation::Status write_monotonic_time(foundation::MonotonicTime time_point) noexcept {
    return write_u64(time_point.nanoseconds());
  }

  foundation::Status write_uuid(const foundation::Uuid128& identifier) noexcept {
    const foundation::Status st = write_u64(identifier.high);
    return st.is_ok() ? write_u64(identifier.low) : st;
  }

  // --- Variable-length byte spans, UTF-8 strings, and bounded arrays ---

  foundation::Status write_raw_bytes(std::span<const std::uint8_t> raw_bytes) noexcept {
    if (raw_bytes.empty()) {
      return sticky_error_;
    }
    std::uint8_t* dst = reserve_space(raw_bytes.size());
    if (dst == nullptr) {
      return sticky_error_;
    }
    std::memcpy(dst, raw_bytes.data(), raw_bytes.size());
    return foundation::Status::ok();
  }

  foundation::Status write_bytes(std::span<const std::uint8_t> payload_slice) noexcept {
    if (!sticky_error_.is_ok()) {
      return sticky_error_;
    }
    if (payload_slice.size() > std::numeric_limits<std::uint32_t>::max()) {
      return fail(foundation::StatusCode::MessageTooLarge);
    }
    const auto required_bytes = foundation::checked_add<std::size_t>(4U, payload_slice.size());
    if (!required_bytes.has_value() || remaining_bytes() < required_bytes.value()) {
      return fail(foundation::StatusCode::BufferTooSmall);
    }
    (void)write_u32(static_cast<std::uint32_t>(payload_slice.size()));
    return write_raw_bytes(payload_slice);
  }

  foundation::Status write_string(std::string_view text,
                                  bool verify_utf8 = true) noexcept {
    if (!sticky_error_.is_ok()) {
      return sticky_error_;
    }
    if (verify_utf8 && !is_valid_utf8(text)) {
      return fail(foundation::StatusCode::InvalidArgument);
    }
    const auto as_bytes = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
    return write_bytes(as_bytes);
  }

  // Bulk array serializer restricted strictly to padding-free wire representations
  // (`std::has_unique_object_representations_v<ElementType>`) so compiler padding bytes in
  // host structs can never leak uninitialized stack/PSRAM memory onto the IPC wire.
  template <typename ElementType>
  requires(std::is_trivially_copyable_v<ElementType> &&
           std::has_unique_object_representations_v<ElementType> &&
           !std::is_pointer_v<ElementType>)
  foundation::Status write_bounded_array(std::span<const ElementType> elements,
                                         std::size_t max_elements) noexcept {
    if (!sticky_error_.is_ok()) {
      return sticky_error_;
    }
    if (elements.size() > max_elements) {
      return fail(foundation::StatusCode::OutOfRange);
    }
    if (elements.size() > std::numeric_limits<std::uint32_t>::max()) {
      return fail(foundation::StatusCode::MessageTooLarge);
    }
    const auto payload_len =
        foundation::checked_mul<std::size_t>(elements.size(), sizeof(ElementType));
    if (!payload_len.has_value()) {
      return fail(foundation::StatusCode::MessageTooLarge);
    }
    const auto required_bytes = foundation::checked_add<std::size_t>(4U, payload_len.value());
    if (!required_bytes.has_value() || remaining_bytes() < required_bytes.value()) {
      return fail(foundation::StatusCode::BufferTooSmall);
    }
    (void)write_u32(static_cast<std::uint32_t>(elements.size()));
    if (payload_len.value() > 0U) {
      const auto raw_view = std::span<const std::uint8_t>{
          reinterpret_cast<const std::uint8_t*>(elements.data()), payload_len.value()};
      return write_raw_bytes(raw_view);
    }
    return sticky_error_;
  }

  // Field-by-field array serializer for structured element types containing alignment padding,
  // `bool` flags, or variable-length UTF-8 strings.
  template <typename ElementType, typename ElementWriterFn>
  requires(std::is_invocable_r_v<foundation::Status, ElementWriterFn&, MessageWriter&,
                                 const ElementType&>)
  foundation::Status write_bounded_array(std::span<const ElementType> elements,
                                         std::size_t max_elements,
                                         ElementWriterFn&& encode_element) noexcept {
    if (!sticky_error_.is_ok()) {
      return sticky_error_;
    }
    if (elements.size() > max_elements) {
      return fail(foundation::StatusCode::OutOfRange);
    }
    if (elements.size() > std::numeric_limits<std::uint32_t>::max()) {
      return fail(foundation::StatusCode::MessageTooLarge);
    }
    const foundation::Status cnt_st = write_u32(static_cast<std::uint32_t>(elements.size()));
    if (!cnt_st.is_ok()) {
      return cnt_st;
    }
    for (const ElementType& item : elements) {
      const foundation::Status elem_st = encode_element(*this, item);
      if (!elem_st.is_ok()) {
        return fail(elem_st.code());
      }
    }
    return sticky_error_;
  }

  // --- Tag-Length-Value (TLV) structured fields ---

  foundation::Status write_tlv_u8(std::uint16_t field_tag, std::uint8_t value) noexcept {
    if (remaining_bytes() < (kTlvHeaderBytes + 1U)) {
      return fail(foundation::StatusCode::BufferTooSmall);
    }
    const foundation::Status hdr_st = write_tlv_header(field_tag, TlvWireType::FixedU8, 1U);
    return hdr_st.is_ok() ? write_u8(value) : hdr_st;
  }

  foundation::Status write_tlv_bool(std::uint16_t field_tag, bool flag_value) noexcept {
    return write_tlv_u8(field_tag, flag_value ? 1U : 0U);
  }

  foundation::Status write_tlv_u16(std::uint16_t field_tag, std::uint16_t value) noexcept {
    if (remaining_bytes() < (kTlvHeaderBytes + 2U)) {
      return fail(foundation::StatusCode::BufferTooSmall);
    }
    const foundation::Status hdr_st = write_tlv_header(field_tag, TlvWireType::FixedU16, 2U);
    return hdr_st.is_ok() ? write_u16(value) : hdr_st;
  }

  foundation::Status write_tlv_u32(std::uint16_t field_tag, std::uint32_t value) noexcept {
    if (remaining_bytes() < (kTlvHeaderBytes + 4U)) {
      return fail(foundation::StatusCode::BufferTooSmall);
    }
    const foundation::Status hdr_st = write_tlv_header(field_tag, TlvWireType::FixedU32, 4U);
    return hdr_st.is_ok() ? write_u32(value) : hdr_st;
  }

  foundation::Status write_tlv_i32(std::uint16_t field_tag, std::int32_t value) noexcept {
    return write_tlv_u32(field_tag, static_cast<std::uint32_t>(value));
  }

  foundation::Status write_tlv_u64(std::uint16_t field_tag, std::uint64_t value) noexcept {
    if (remaining_bytes() < (kTlvHeaderBytes + 8U)) {
      return fail(foundation::StatusCode::BufferTooSmall);
    }
    const foundation::Status hdr_st = write_tlv_header(field_tag, TlvWireType::FixedU64, 8U);
    return hdr_st.is_ok() ? write_u64(value) : hdr_st;
  }

  foundation::Status write_tlv_i64(std::uint16_t field_tag, std::int64_t value) noexcept {
    return write_tlv_u64(field_tag, static_cast<std::uint64_t>(value));
  }

  foundation::Status write_tlv_bytes(std::uint16_t field_tag,
                                     std::span<const std::uint8_t> value_bytes) noexcept {
    if (!sticky_error_.is_ok()) {
      return sticky_error_;
    }
    if (value_bytes.size() > std::numeric_limits<std::uint32_t>::max()) {
      return fail(foundation::StatusCode::MessageTooLarge);
    }
    const auto required_bytes =
        foundation::checked_add<std::size_t>(kTlvHeaderBytes, value_bytes.size());
    if (!required_bytes.has_value() || remaining_bytes() < required_bytes.value()) {
      return fail(foundation::StatusCode::BufferTooSmall);
    }
    const foundation::Status hdr_st =
        write_tlv_header(field_tag, TlvWireType::VariableBytes,
                         static_cast<std::uint32_t>(value_bytes.size()));
    return hdr_st.is_ok() ? write_raw_bytes(value_bytes) : hdr_st;
  }

  foundation::Status write_tlv_string(std::uint16_t field_tag, std::string_view text,
                                      bool verify_utf8 = true) noexcept {
    if (!sticky_error_.is_ok()) {
      return sticky_error_;
    }
    if (verify_utf8 && !is_valid_utf8(text)) {
      return fail(foundation::StatusCode::InvalidArgument);
    }
    const auto raw_view = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
    return write_tlv_bytes(field_tag, raw_view);
  }

  [[nodiscard]] foundation::Expected<TlvGroupBookmark> begin_tlv_group(
      std::uint16_t group_tag) noexcept {
    if (!sticky_error_.is_ok()) {
      return foundation::unexpected(sticky_error_);
    }
    if (remaining_bytes() < kTlvHeaderBytes) {
      return foundation::unexpected(fail(foundation::StatusCode::BufferTooSmall));
    }
    const std::size_t length_pos = cursor_ + 4U;
    const foundation::Status st = write_tlv_header(group_tag, TlvWireType::NestedGroup, 0U);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return TlvGroupBookmark{length_pos, cursor_, true};
  }

  foundation::Status end_tlv_group(TlvGroupBookmark& bookmark) noexcept {
    if (!sticky_error_.is_ok()) {
      return sticky_error_;
    }
    const auto len_end = foundation::checked_add<std::size_t>(bookmark.length_field_offset, 4U);
    if (!bookmark.valid || bookmark.payload_start_offset > cursor_ || !len_end.has_value() ||
        len_end.value() > cursor_) {
      return fail(foundation::StatusCode::InvalidState);
    }
    const std::size_t group_len = cursor_ - bookmark.payload_start_offset;
    if (group_len > std::numeric_limits<std::uint32_t>::max()) {
      return fail(foundation::StatusCode::MessageTooLarge);
    }
    foundation::write_little_endian_u32(arena_.data() + bookmark.length_field_offset,
                                        static_cast<std::uint32_t>(group_len));
    bookmark.valid = false;
    return foundation::Status::ok();
  }

  // --- Capability handle transfer attachment with explicit RAII ownership & attenuation ---

  // Takes RAII ownership of `source_handle` (`HandleTransferMode::Move`).
  // On successful send, ownership is released to the kernel without double-closing; on failed
  // send, `reset()`, or `~MessageWriter()`, the handle is closed cleanly without leaking.
  [[nodiscard]] foundation::Expected<std::uint16_t> attach_handle_move(
      system::DescriptorHandle&& source_handle,
      system::HandleRights attenuated_rights = system::HandleRights::same_rights(),
      system::ObjectKind expected_kind = system::ObjectKind::None) noexcept {
    system::DescriptorHandle owned{std::move(source_handle)};
    if (!sticky_error_.is_ok()) {
      return foundation::unexpected(sticky_error_);
    }
    const auto slot_res = handles_.add_move(std::move(owned), attenuated_rights, expected_kind);
    if (!slot_res.has_value()) {
      return foundation::unexpected(fail(slot_res.error().code()));
    }
    return slot_res.value();
  }

  // Deleted so lvalue `DescriptorHandle` / `BorrowedHandle` cannot accidentally bypass move
  // ownership and double-close the handle slot on scope exit.
  static foundation::Expected<std::uint16_t> attach_handle_move(
      system::BorrowedHandle,
      system::HandleRights = system::HandleRights::same_rights(),
      system::ObjectKind = system::ObjectKind::None) = delete;

  [[nodiscard]] foundation::Expected<std::uint16_t> attach_handle_duplicate(
      system::BorrowedHandle source_handle,
      system::HandleRights attenuated_rights = system::HandleRights::same_rights(),
      system::ObjectKind expected_kind = system::ObjectKind::None) noexcept {
    if (!sticky_error_.is_ok()) {
      return foundation::unexpected(sticky_error_);
    }
    const auto slot_res = handles_.add_duplicate(source_handle, attenuated_rights, expected_kind);
    if (!slot_res.has_value()) {
      return foundation::unexpected(fail(slot_res.error().code()));
    }
    return slot_res.value();
  }

  // Attaches an RAII-consumed `Move` handle AND writes a TLV handle-slot reference into payload.
  foundation::Status write_tlv_handle_move(
      std::uint16_t field_tag, system::DescriptorHandle&& source_handle,
      system::HandleRights attenuated_rights = system::HandleRights::same_rights(),
      system::ObjectKind expected_kind = system::ObjectKind::None) noexcept {
    system::DescriptorHandle owned{std::move(source_handle)};
    if (field_tag == 0U) {
      return fail(foundation::StatusCode::InvalidArgument);
    }
    if (remaining_bytes() < (kTlvHeaderBytes + 2U)) {
      return fail(foundation::StatusCode::BufferTooSmall);
    }
    const auto slot_res = attach_handle_move(std::move(owned), attenuated_rights, expected_kind);
    if (!slot_res.has_value()) {
      return slot_res.error();
    }
    const foundation::Status hdr_st =
        write_tlv_header(field_tag, TlvWireType::HandleAttachment, 2U);
    return hdr_st.is_ok() ? write_u16(slot_res.value()) : hdr_st;
  }

  static foundation::Status write_tlv_handle_move(
      std::uint16_t, system::BorrowedHandle,
      system::HandleRights = system::HandleRights::same_rights(),
      system::ObjectKind = system::ObjectKind::None) = delete;

  // Attaches a non-consuming `Duplicate` handle AND writes a TLV handle-slot reference into payload.
  foundation::Status write_tlv_handle_duplicate(
      std::uint16_t field_tag, system::BorrowedHandle source_handle,
      system::HandleRights attenuated_rights = system::HandleRights::same_rights(),
      system::ObjectKind expected_kind = system::ObjectKind::None) noexcept {
    if (field_tag == 0U) {
      return fail(foundation::StatusCode::InvalidArgument);
    }
    if (remaining_bytes() < (kTlvHeaderBytes + 2U)) {
      return fail(foundation::StatusCode::BufferTooSmall);
    }
    const auto slot_res = attach_handle_duplicate(source_handle, attenuated_rights, expected_kind);
    if (!slot_res.has_value()) {
      return slot_res.error();
    }
    const foundation::Status hdr_st =
        write_tlv_header(field_tag, TlvWireType::HandleAttachment, 2U);
    return hdr_st.is_ok() ? write_u16(slot_res.value()) : hdr_st;
  }

  foundation::Status write_tlv_handle(
      std::uint16_t field_tag, system::DescriptorHandle&& source_handle,
      system::HandleRights attenuated_rights = system::HandleRights::same_rights(),
      system::ObjectKind expected_kind = system::ObjectKind::None) noexcept {
    return write_tlv_handle_move(field_tag, std::move(source_handle), attenuated_rights,
                                 expected_kind);
  }

  static foundation::Status write_tlv_handle(
      std::uint16_t, system::BorrowedHandle,
      system::HandleRights = system::HandleRights::same_rights(),
      system::ObjectKind = system::ObjectKind::None) = delete;

  // Produces a finalized 32-byte `MessageHeader` stamped with `struct_size == 32`, payload size,
  // handle count, and optional IEEE CRC32.
  [[nodiscard]] foundation::Expected<MessageHeader> finalize_header(
      MessageHeader template_header, bool include_payload_crc32 = false) const noexcept {
    if (!sticky_error_.is_ok()) {
      return foundation::unexpected(sticky_error_);
    }
    if (cursor_ > std::numeric_limits<std::uint32_t>::max()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MessageTooLarge});
    }
    template_header.struct_size = static_cast<std::uint32_t>(MessageHeader::kWireSizeBytes);
    template_header.payload_bytes = static_cast<std::uint32_t>(cursor_);
    template_header.handle_count = static_cast<std::uint16_t>(handles_.size());
    MessageFlags flags_mask = template_header.flag_set();
    if (!handles_.empty()) {
      flags_mask.set(MessageFlag::HasHandles);
    } else {
      flags_mask.clear(MessageFlag::HasHandles);
    }
    if (include_payload_crc32) {
      flags_mask.set(MessageFlag::HasPayloadCrc32);
      template_header.payload_crc32 = foundation::crc32_ieee(arena_.data(), cursor_);
    } else {
      flags_mask.clear(MessageFlag::HasPayloadCrc32);
      template_header.payload_crc32 = 0U;
    }
    template_header.set_flag_set(flags_mask);
    return template_header;
  }

 private:
  [[nodiscard]] static constexpr bool is_valid_utf8(std::string_view text) noexcept {
    std::size_t offset = 0U;
    while (offset < text.size()) {
      const auto decoded = foundation::utf8::decode_one(text.substr(offset));
      if (!decoded.valid || decoded.byte_length == 0U) {
        return false;
      }
      offset += decoded.byte_length;
    }
    return true;
  }

  foundation::Status write_tlv_header(std::uint16_t field_tag, TlvWireType wire_type,
                                      std::uint32_t value_len) noexcept {
    if (field_tag == 0U) {
      return fail(foundation::StatusCode::InvalidArgument);
    }
    std::uint8_t* dst = reserve_space(kTlvHeaderBytes);
    if (dst == nullptr) {
      return sticky_error_;
    }
    foundation::write_little_endian_u16(dst + 0U, field_tag);
    dst[2] = static_cast<std::uint8_t>(wire_type);
    dst[3] = 0U;
    foundation::write_little_endian_u32(dst + 4U, value_len);
    return foundation::Status::ok();
  }

  [[nodiscard]] std::uint8_t* reserve_space(std::size_t needed_bytes) noexcept {
    if (!sticky_error_.is_ok()) {
      return nullptr;
    }
    if (needed_bytes > remaining_bytes()) {
      sticky_error_ = foundation::StatusCode::BufferTooSmall;
      return nullptr;
    }
    std::uint8_t* ptr = arena_.data() + cursor_;
    cursor_ += needed_bytes;
    return ptr;
  }

  foundation::Status fail(foundation::StatusCode code) noexcept {
    if (sticky_error_.is_ok()) {
      sticky_error_ = foundation::Status{code};
    }
    return sticky_error_;
  }

  std::span<std::uint8_t> arena_{};
  std::size_t cursor_{0U};
  OutboundHandleBatch handles_{};
  foundation::Status sticky_error_{foundation::Status::ok()};
};

// Fixed-capacity stack/member owning message serializer (zero heap allocation).
template <std::size_t CapacityBytes = 512U>
class InlineMessageWriter final : public MessageWriter {
  static_assert(CapacityBytes >= 16U, "InlineMessageWriter CapacityBytes must be >= 16");

 public:
  InlineMessageWriter() noexcept : MessageWriter(storage_) {}

  InlineMessageWriter(const InlineMessageWriter&) = delete;
  InlineMessageWriter& operator=(const InlineMessageWriter&) = delete;

 private:
  alignas(8) std::array<std::uint8_t, CapacityBytes> storage_{};
};

}  // namespace gbx::api::ipc
