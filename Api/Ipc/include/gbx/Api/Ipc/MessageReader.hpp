/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiIpc
 * File:   MessageReader.hpp
 *
 * Layer 2 inter-process messaging, RPC, pulse, and event-bus API header for message reader.
 * Primary types: MessageReader, TlvFieldView, InlineMessageReceiveBuffer.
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
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Utf8.hpp"
#include "gbx/Foundation/Uuid.hpp"

namespace gbx::api::ipc {

class MessageReader;

// Zero-copy view over a decoded Tag-Length-Value (TLV) field inside a `MessageReader`.
struct TlvFieldView {
  std::uint16_t tag{0};
  TlvWireType wire_type{TlvWireType::VariableBytes};
  std::span<const std::uint8_t> value_bytes{};

  [[nodiscard]] constexpr foundation::Expected<std::uint8_t> as_u8() const noexcept {
    if (wire_type != TlvWireType::FixedU8 || value_bytes.size() != 1U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return value_bytes[0];
  }

  [[nodiscard]] constexpr foundation::Expected<bool> as_bool() const noexcept {
    const auto raw = as_u8();
    if (!raw.has_value()) {
      return foundation::unexpected(raw.error());
    }
    if (raw.value() > 1U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return raw.value() == 1U;
  }

  [[nodiscard]] constexpr foundation::Expected<std::uint16_t> as_u16() const noexcept {
    if (wire_type != TlvWireType::FixedU16 || value_bytes.size() != 2U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return foundation::read_little_endian_u16(value_bytes.data());
  }

  [[nodiscard]] constexpr foundation::Expected<std::uint16_t> as_handle_index() const noexcept {
    if (wire_type != TlvWireType::HandleAttachment || value_bytes.size() != 2U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return foundation::read_little_endian_u16(value_bytes.data());
  }

  [[nodiscard]] constexpr foundation::Expected<std::uint32_t> as_u32() const noexcept {
    if (wire_type != TlvWireType::FixedU32 || value_bytes.size() != 4U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return foundation::read_little_endian_u32(value_bytes.data());
  }

  [[nodiscard]] constexpr foundation::Expected<std::int32_t> as_i32() const noexcept {
    const auto u = as_u32();
    if (!u.has_value()) {
      return foundation::unexpected(u.error());
    }
    return static_cast<std::int32_t>(u.value());
  }

  [[nodiscard]] constexpr foundation::Expected<std::uint64_t> as_u64() const noexcept {
    if (wire_type != TlvWireType::FixedU64 || value_bytes.size() != 8U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return foundation::read_little_endian_u64(value_bytes.data());
  }

  [[nodiscard]] constexpr foundation::Expected<std::int64_t> as_i64() const noexcept {
    const auto u = as_u64();
    if (!u.has_value()) {
      return foundation::unexpected(u.error());
    }
    return static_cast<std::int64_t>(u.value());
  }

  [[nodiscard]] foundation::Expected<std::string_view> as_string(
      bool verify_utf8 = true) const noexcept {
    if (wire_type != TlvWireType::VariableBytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::string_view view{reinterpret_cast<const char*>(value_bytes.data()),
                                value_bytes.size()};
    if (verify_utf8) {
      std::size_t pos = 0U;
      while (pos < view.size()) {
        const auto cp = foundation::utf8::decode_one(view.substr(pos));
        if (!cp.valid || cp.byte_length == 0U) {
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::MalformedPayload});
        }
        pos += cp.byte_length;
      }
    }
    return view;
  }
};

// Bounds-checked zero-copy binary deserializer over received IPC payload bytes and kernel handles.
// Can also wrap a mutable receive buffer for zero-copy `RpcClient::call(..., MessageReader&)`.
class MessageReader {
 public:
  constexpr MessageReader() noexcept = default;

  explicit constexpr MessageReader(
      std::span<const std::uint8_t> payload_bytes,
      std::span<system::DescriptorHandle> received_handles = {}) noexcept
      : payload_(payload_bytes),
        active_handle_count_(received_handles.size()),
        handles_(received_handles) {}

  // Binds a writable receive buffer so `RpcClient` can deposit a reply directly into this reader.
  explicit constexpr MessageReader(
      std::span<std::uint8_t> writable_receive_arena,
      std::span<system::DescriptorHandle> writable_handle_slots) noexcept
      : writable_arena_(writable_receive_arena),
        handles_(writable_handle_slots) {}

  void bind_received_payload(std::span<const std::uint8_t> payload_bytes,
                             std::span<system::DescriptorHandle> received_handles = {}) noexcept {
    payload_ = payload_bytes;
    cursor_ = 0U;
    handles_ = received_handles;
    active_handle_count_ = received_handles.size();
  }

  // Commits `actual_bytes` and `actual_handles` received into `writable_arena_` / `handles_`.
  foundation::Status commit_received_into_arena(std::size_t actual_bytes,
                                                std::size_t actual_handles) noexcept {
    if (actual_bytes > writable_arena_.size() || actual_handles > handles_.size()) {
      return foundation::StatusCode::BufferTooSmall;
    }
    payload_ = std::span<const std::uint8_t>{writable_arena_.data(), actual_bytes};
    cursor_ = 0U;
    active_handle_count_ = actual_handles;
    return foundation::Status::ok();
  }

  [[nodiscard]] constexpr std::span<std::uint8_t> writable_receive_arena() const noexcept {
    return writable_arena_;
  }

  [[nodiscard]] constexpr std::span<system::DescriptorHandle> writable_handle_slots()
      const noexcept {
    return handles_;
  }

  [[nodiscard]] constexpr std::size_t size_bytes() const noexcept { return payload_.size(); }
  [[nodiscard]] constexpr std::size_t offset() const noexcept { return cursor_; }

  [[nodiscard]] constexpr std::size_t remaining_bytes() const noexcept {
    return (cursor_ <= payload_.size()) ? (payload_.size() - cursor_) : 0U;
  }

  [[nodiscard]] constexpr bool at_end() const noexcept { return cursor_ >= payload_.size(); }
  constexpr void rewind() noexcept { cursor_ = 0U; }

  [[nodiscard]] constexpr std::span<const std::uint8_t> full_payload() const noexcept {
    return payload_;
  }

  [[nodiscard]] constexpr std::span<const std::uint8_t> unread_span() const noexcept {
    return payload_.subspan(cursor_);
  }

  [[nodiscard]] constexpr std::size_t handle_count() const noexcept { return active_handle_count_; }

  // Verifies header structural size, byte length, and IEEE CRC32 integrity.
  // When `require_crc32 == true` (e.g. `RpcClient::set_crc32_verification(true)`), rejects
  // un-CRC'd messages lacking `MessageFlag::HasPayloadCrc32` with `IntegrityCheckFailed`.
  [[nodiscard]] foundation::Status verify_payload_integrity(
      const MessageHeader& header, bool require_crc32 = false) const noexcept {
    if (header.struct_size != MessageHeader::kWireSizeBytes ||
        header.payload_bytes != payload_.size()) {
      return foundation::StatusCode::MalformedPayload;
    }
    const bool has_crc_flag = header.flag_set().has(MessageFlag::HasPayloadCrc32);
    if (require_crc32 && !has_crc_flag) {
      return foundation::StatusCode::IntegrityCheckFailed;
    }
    if (has_crc_flag) {
      const std::uint32_t computed = foundation::crc32_ieee(payload_.data(), payload_.size());
      if (computed != header.payload_crc32) {
        return foundation::StatusCode::IntegrityCheckFailed;
      }
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] constexpr foundation::Status skip(std::size_t byte_count) noexcept {
    if (byte_count > remaining_bytes()) {
      return foundation::StatusCode::MalformedPayload;
    }
    cursor_ += byte_count;
    return foundation::Status::ok();
  }

  // --- Bounds-checked scalar deserializers (little-endian) ---

  [[nodiscard]] constexpr foundation::Expected<std::uint8_t> read_u8() noexcept {
    if (remaining_bytes() < 1U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::uint8_t val = payload_[cursor_];
    cursor_ += 1U;
    return val;
  }

  [[nodiscard]] constexpr foundation::Expected<std::int8_t> read_i8() noexcept {
    const auto u = read_u8();
    if (!u.has_value()) {
      return foundation::unexpected(u.error());
    }
    return static_cast<std::int8_t>(u.value());
  }

  [[nodiscard]] constexpr foundation::Expected<bool> read_bool() noexcept {
    const auto u = read_u8();
    if (!u.has_value()) {
      return foundation::unexpected(u.error());
    }
    if (u.value() > 1U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return u.value() == 1U;
  }

  [[nodiscard]] constexpr foundation::Expected<std::uint16_t> read_u16() noexcept {
    if (remaining_bytes() < 2U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::uint16_t val = foundation::read_little_endian_u16(payload_.data() + cursor_);
    cursor_ += 2U;
    return val;
  }

  [[nodiscard]] constexpr foundation::Expected<std::int16_t> read_i16() noexcept {
    const auto u = read_u16();
    if (!u.has_value()) {
      return foundation::unexpected(u.error());
    }
    return static_cast<std::int16_t>(u.value());
  }

  [[nodiscard]] constexpr foundation::Expected<std::uint32_t> read_u32() noexcept {
    if (remaining_bytes() < 4U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::uint32_t val = foundation::read_little_endian_u32(payload_.data() + cursor_);
    cursor_ += 4U;
    return val;
  }

  [[nodiscard]] constexpr foundation::Expected<std::int32_t> read_i32() noexcept {
    const auto u = read_u32();
    if (!u.has_value()) {
      return foundation::unexpected(u.error());
    }
    return static_cast<std::int32_t>(u.value());
  }

  [[nodiscard]] constexpr foundation::Expected<std::uint64_t> read_u64() noexcept {
    if (remaining_bytes() < 8U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::uint64_t val = foundation::read_little_endian_u64(payload_.data() + cursor_);
    cursor_ += 8U;
    return val;
  }

  [[nodiscard]] constexpr foundation::Expected<std::int64_t> read_i64() noexcept {
    const auto u = read_u64();
    if (!u.has_value()) {
      return foundation::unexpected(u.error());
    }
    return static_cast<std::int64_t>(u.value());
  }

  [[nodiscard]] constexpr foundation::Expected<foundation::Status> read_status() noexcept {
    const auto raw_code = read_i32();
    if (!raw_code.has_value()) {
      return foundation::unexpected(raw_code.error());
    }
    return foundation::Status{raw_code.value()};
  }

  [[nodiscard]] constexpr foundation::Expected<foundation::Duration> read_duration() noexcept {
    const auto ns = read_i64();
    if (!ns.has_value()) {
      return foundation::unexpected(ns.error());
    }
    return foundation::Duration::from_nanoseconds(ns.value());
  }

  [[nodiscard]] constexpr foundation::Expected<foundation::MonotonicTime> read_monotonic_time()
      noexcept {
    const auto ns = read_u64();
    if (!ns.has_value()) {
      return foundation::unexpected(ns.error());
    }
    return foundation::MonotonicTime{ns.value()};
  }

  [[nodiscard]] constexpr foundation::Expected<foundation::Uuid128> read_uuid() noexcept {
    const auto hi = read_u64();
    if (!hi.has_value()) {
      return foundation::unexpected(hi.error());
    }
    const auto lo = read_u64();
    if (!lo.has_value()) {
      return foundation::unexpected(lo.error());
    }
    return foundation::Uuid128{hi.value(), lo.value()};
  }

  // --- Zero-copy variable-length slices and UTF-8 strings ---

  [[nodiscard]] constexpr foundation::Expected<std::span<const std::uint8_t>> read_raw_bytes(
      std::size_t exact_count) noexcept {
    if (exact_count > remaining_bytes()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const auto slice = payload_.subspan(cursor_, exact_count);
    cursor_ += exact_count;
    return slice;
  }

  [[nodiscard]] constexpr foundation::Expected<std::span<const std::uint8_t>> read_bytes(
      std::size_t max_allowed_bytes = kMaxSyncInlineBytes) noexcept {
    const auto len_res = read_u32();
    if (!len_res.has_value()) {
      return foundation::unexpected(len_res.error());
    }
    const std::size_t byte_len = len_res.value();
    if (byte_len > max_allowed_bytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MessageTooLarge});
    }
    return read_raw_bytes(byte_len);
  }

  [[nodiscard]] foundation::Expected<std::string_view> read_string(
      std::size_t max_allowed_bytes = kMaxSyncInlineBytes,
      bool verify_utf8 = true) noexcept {
    const auto bytes_res = read_bytes(max_allowed_bytes);
    if (!bytes_res.has_value()) {
      return foundation::unexpected(bytes_res.error());
    }
    const std::string_view view{reinterpret_cast<const char*>(bytes_res.value().data()),
                                bytes_res.value().size()};
    if (verify_utf8) {
      std::size_t pos = 0U;
      while (pos < view.size()) {
        const auto decoded = foundation::utf8::decode_one(view.substr(pos));
        if (!decoded.valid || decoded.byte_length == 0U) {
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::MalformedPayload});
        }
        pos += decoded.byte_length;
      }
    }
    return view;
  }

  template <typename ElementType>
  requires(std::is_trivially_copyable_v<ElementType> &&
           std::has_unique_object_representations_v<ElementType> &&
           !std::is_pointer_v<ElementType>)
  [[nodiscard]] foundation::Expected<std::size_t> read_bounded_array_into(
      std::span<ElementType> out_elements) noexcept {
    const auto count_res = read_u32();
    if (!count_res.has_value()) {
      return foundation::unexpected(count_res.error());
    }
    const std::size_t count = count_res.value();
    if (count > out_elements.size()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    const auto total_bytes = foundation::checked_mul<std::size_t>(count, sizeof(ElementType));
    if (!total_bytes.has_value()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const auto raw_res = read_raw_bytes(total_bytes.value());
    if (!raw_res.has_value()) {
      return foundation::unexpected(raw_res.error());
    }
    if (total_bytes.value() > 0U) {
      std::memcpy(out_elements.data(), raw_res.value().data(), total_bytes.value());
    }
    return count;
  }

  template <typename ElementType, typename ElementReaderFn>
  requires(std::is_invocable_r_v<foundation::Expected<ElementType>, ElementReaderFn&,
                                 MessageReader&>)
  [[nodiscard]] foundation::Expected<std::size_t> read_bounded_array_into(
      std::span<ElementType> out_elements, ElementReaderFn&& decode_element) noexcept {
    const auto count_res = read_u32();
    if (!count_res.has_value()) {
      return foundation::unexpected(count_res.error());
    }
    const std::size_t count = count_res.value();
    if (count > out_elements.size()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    for (std::size_t idx = 0U; idx < count; ++idx) {
      auto elem_res = decode_element(*this);
      if (!elem_res.has_value()) {
        return foundation::unexpected(elem_res.error());
      }
      out_elements[idx] = std::move(elem_res.value());
    }
    return count;
  }

  // --- TLV (Tag-Length-Value) zero-copy decoding ---

  [[nodiscard]] constexpr foundation::Expected<TlvFieldView> read_tlv() noexcept {
    if (remaining_bytes() < MessageWriter::kTlvHeaderBytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::uint8_t* hdr = payload_.data() + cursor_;
    const std::uint16_t field_tag = foundation::read_little_endian_u16(hdr + 0U);
    const std::uint8_t raw_wire = hdr[2];
    const std::uint32_t value_len = foundation::read_little_endian_u32(hdr + 4U);
    if (field_tag == 0U || raw_wire > static_cast<std::uint8_t>(TlvWireType::HandleAttachment)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    if (value_len > (remaining_bytes() - MessageWriter::kTlvHeaderBytes)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    cursor_ += MessageWriter::kTlvHeaderBytes;
    const auto slice = payload_.subspan(cursor_, value_len);
    cursor_ += value_len;
    return TlvFieldView{field_tag, static_cast<TlvWireType>(raw_wire), slice};
  }

  [[nodiscard]] constexpr MessageReader subreader_for_tlv(
      const TlvFieldView& nested_field) const noexcept {
    return MessageReader{nested_field.value_bytes, handles_.subspan(0U, active_handle_count_)};
  }

  // Scans remaining TLV fields for `target_tag` without mutating the current cursor on miss.
  [[nodiscard]] foundation::Expected<foundation::Optional<TlvFieldView>> find_tlv(
      std::uint16_t target_tag) const noexcept {
    MessageReader scanner{unread_span(), handles_.subspan(0U, active_handle_count_)};
    while (!scanner.at_end()) {
      const auto field = scanner.read_tlv();
      if (!field.has_value()) {
        return foundation::unexpected(field.error());
      }
      if (field.value().tag == target_tag) {
        return foundation::Optional<TlvFieldView>{field.value()};
      }
    }
    return foundation::Optional<TlvFieldView>{foundation::kNullOpt};
  }

  // --- Single-take move-only capability handle extraction ---

  [[nodiscard]] foundation::Expected<system::DescriptorHandle> take_handle(
      std::size_t attachment_index,
      system::ObjectKind expected_kind = system::ObjectKind::None,
      system::HandleRights required_rights = {}) noexcept {
    if (attachment_index >= active_handle_count_) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    system::DescriptorHandle& slot = handles_[attachment_index];
    if (!slot.is_valid()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::StaleHandle});
    }
    if (expected_kind != system::ObjectKind::None || !required_rights.empty()) {
      const auto info_res = slot.inspect();
      if (!info_res.has_value()) {
        return foundation::unexpected(info_res.error());
      }
      if (expected_kind != system::ObjectKind::None && info_res.value().kind != expected_kind) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::WrongObjectType});
      }
      if (!required_rights.empty() && !info_res.value().rights.has_all(required_rights)) {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::InsufficientRights});
      }
    }
    return std::move(slot);
  }

 private:
  std::span<const std::uint8_t> payload_{};
  std::span<std::uint8_t> writable_arena_{};
  std::size_t cursor_{0};
  std::size_t active_handle_count_{0};
  std::span<system::DescriptorHandle> handles_{};
};

// Owning stack/member receive buffer pairing byte storage + 8 DescriptorHandle slots with a reader.
template <std::size_t CapacityBytes = 512U>
class InlineMessageReceiveBuffer {
  static_assert(CapacityBytes >= 16U, "InlineMessageReceiveBuffer CapacityBytes must be >= 16");

 public:
  InlineMessageReceiveBuffer() noexcept = default;
  InlineMessageReceiveBuffer(const InlineMessageReceiveBuffer&) = delete;
  InlineMessageReceiveBuffer& operator=(const InlineMessageReceiveBuffer&) = delete;

  [[nodiscard]] MessageReader prepare_reader() noexcept {
    close_remaining_handles();
    return MessageReader{
        std::span<std::uint8_t>{bytes_.data(), bytes_.size()},
        std::span<system::DescriptorHandle>{handles_.data(), handles_.size()},
    };
  }

  void close_remaining_handles() noexcept {
    for (auto& h : handles_) {
      (void)h.reset();
    }
  }

  [[nodiscard]] std::span<std::uint8_t> byte_storage() noexcept { return bytes_; }
  [[nodiscard]] std::span<system::DescriptorHandle> handle_storage() noexcept { return handles_; }

 private:
  alignas(8) std::array<std::uint8_t, CapacityBytes> bytes_{};
  std::array<system::DescriptorHandle, kMaxTransferredHandles> handles_{};
};

}  // namespace gbx::api::ipc
