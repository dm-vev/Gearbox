/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiIpc
 * File:   EventBusClient.hpp
 *
 * Layer 2 inter-process messaging, RPC, pulse, and event-bus API header for event bus client.
 * Primary types: IsStaticString, IsStrongId, AggregateFieldProbe, SubscriptionIdTag.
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

#include "gbx/Api/Ipc/Channel.hpp"
#include "gbx/Api/Ipc/EventTopic.hpp"
#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::ipc {

namespace detail {

template <typename T>
struct IsStaticString : std::false_type {};

template <std::size_t Capacity>
struct IsStaticString<foundation::StaticString<Capacity>> : std::true_type {};

template <typename T>
struct IsStrongId : std::false_type {};

template <typename Tag, typename Underlying>
struct IsStrongId<foundation::StrongId<Tag, Underlying>> : std::true_type {};

template <typename T>
concept WireUniqueObjectPayload =
    std::is_trivially_copyable_v<T> && std::has_unique_object_representations_v<T> &&
    !std::is_pointer_v<T> && (sizeof(T) <= kMaxEventPayloadBytes);

template <typename T>
concept ExplicitMessageCodablePayload = requires(const T& sample, MessageWriter& writer,
                                                 MessageReader& reader) {
  { sample.encode(writer) } -> std::same_as<foundation::Status>;
  { T::decode(reader) } -> std::same_as<foundation::Expected<T>>;
};

template <typename T>
concept ParseablePathValue = !IsStaticString<T>::value &&
                             requires(const T& value, std::string_view text) {
                               T{};
                               { value.view() } -> std::same_as<std::string_view>;
                               { T::parse(text) } -> std::same_as<foundation::Expected<T>>;
                             };

template <typename T>
concept PermilleRateValue = requires(const T& value) {
  { value.rate_permille() } -> std::same_as<std::uint16_t>;
  { value.is_pitch_preserving() } -> std::same_as<bool>;
  value.silence_trim_mode();
  { value.silence_gate_dbfs() } -> std::same_as<std::int16_t>;
  {
    T::from_permille(value.rate_permille(), value.is_pitch_preserving(),
                     value.silence_trim_mode())
  } -> std::same_as<foundation::Expected<T>>;
};

template <typename OwnerAggregate>
struct AggregateFieldProbe {
  template <typename FieldType>
  requires(!std::is_same_v<std::remove_cvref_t<FieldType>,
                           std::remove_cvref_t<OwnerAggregate>>)
  constexpr operator FieldType() const noexcept;
};

template <typename T, std::size_t... Indices>
consteval bool can_brace_init_arity(std::index_sequence<Indices...>) noexcept {
  return requires { T{(static_cast<void>(Indices), AggregateFieldProbe<T>{})...}; };
}

template <typename T, std::size_t MaxFields = 16U>
consteval std::size_t detect_aggregate_arity() noexcept {
  if constexpr (!std::is_aggregate_v<T>) {
    return 0U;
  } else if constexpr (can_brace_init_arity<T>(std::make_index_sequence<MaxFields>{})) {
    return MaxFields;
  } else if constexpr (MaxFields > 1U) {
    return detect_aggregate_arity<T, MaxFields - 1U>();
  } else {
    return 0U;
  }
}

template <typename T>
concept SupportedAggregateEventPayload =
    std::is_aggregate_v<T> && std::is_trivially_copyable_v<T> && !std::is_pointer_v<T> &&
    (detect_aggregate_arity<T>() >= 1U) && (detect_aggregate_arity<T>() <= 16U) &&
    (sizeof(T) <= kMaxEventPayloadBytes);

template <typename FieldType>
[[nodiscard]] foundation::Status write_event_field(MessageWriter& writer,
                                                   const FieldType& field) noexcept;

template <typename FieldType>
[[nodiscard]] foundation::Status read_event_field(MessageReader& reader,
                                                  FieldType& out_field) noexcept;

template <typename... Fields>
[[nodiscard]] foundation::Status write_field_pack(MessageWriter& writer,
                                                  const Fields&... fields) noexcept {
  foundation::Status st = foundation::Status::ok();
  ((st.is_ok() ? (st = write_event_field(writer, fields), true) : false) && ...);
  return st;
}

template <typename... Fields>
[[nodiscard]] foundation::Status read_field_pack(MessageReader& reader,
                                                 Fields&... out_fields) noexcept {
  foundation::Status st = foundation::Status::ok();
  ((st.is_ok() ? (st = read_event_field(reader, out_fields), true) : false) && ...);
  return st;
}

template <typename AggregateType>
[[nodiscard]] foundation::Status write_aggregate_fields(
    MessageWriter& writer, const AggregateType& value) noexcept {
  constexpr std::size_t kArity = detect_aggregate_arity<AggregateType>();
  static_assert(kArity >= 1U && kArity <= 16U, "Aggregate event payload arity must be in 1..16");
  if constexpr (kArity == 1U) {
    const auto& [f0] = value;
    return write_field_pack(writer, f0);
  } else if constexpr (kArity == 2U) {
    const auto& [f0, f1] = value;
    return write_field_pack(writer, f0, f1);
  } else if constexpr (kArity == 3U) {
    const auto& [f0, f1, f2] = value;
    return write_field_pack(writer, f0, f1, f2);
  } else if constexpr (kArity == 4U) {
    const auto& [f0, f1, f2, f3] = value;
    return write_field_pack(writer, f0, f1, f2, f3);
  } else if constexpr (kArity == 5U) {
    const auto& [f0, f1, f2, f3, f4] = value;
    return write_field_pack(writer, f0, f1, f2, f3, f4);
  } else if constexpr (kArity == 6U) {
    const auto& [f0, f1, f2, f3, f4, f5] = value;
    return write_field_pack(writer, f0, f1, f2, f3, f4, f5);
  } else if constexpr (kArity == 7U) {
    const auto& [f0, f1, f2, f3, f4, f5, f6] = value;
    return write_field_pack(writer, f0, f1, f2, f3, f4, f5, f6);
  } else if constexpr (kArity == 8U) {
    const auto& [f0, f1, f2, f3, f4, f5, f6, f7] = value;
    return write_field_pack(writer, f0, f1, f2, f3, f4, f5, f6, f7);
  } else if constexpr (kArity == 9U) {
    const auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8] = value;
    return write_field_pack(writer, f0, f1, f2, f3, f4, f5, f6, f7, f8);
  } else if constexpr (kArity == 10U) {
    const auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9] = value;
    return write_field_pack(writer, f0, f1, f2, f3, f4, f5, f6, f7, f8, f9);
  } else if constexpr (kArity == 11U) {
    const auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10] = value;
    return write_field_pack(writer, f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10);
  } else if constexpr (kArity == 12U) {
    const auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11] = value;
    return write_field_pack(writer, f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11);
  } else if constexpr (kArity == 13U) {
    const auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12] = value;
    return write_field_pack(writer, f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12);
  } else if constexpr (kArity == 14U) {
    const auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13] = value;
    return write_field_pack(writer, f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13);
  } else if constexpr (kArity == 15U) {
    const auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14] = value;
    return write_field_pack(writer, f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13,
                            f14);
  } else {
    const auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15] = value;
    return write_field_pack(writer, f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13,
                            f14, f15);
  }
}

template <typename AggregateType>
[[nodiscard]] foundation::Status read_aggregate_fields(
    MessageReader& reader, AggregateType& out_value) noexcept {
  constexpr std::size_t kArity = detect_aggregate_arity<AggregateType>();
  static_assert(kArity >= 1U && kArity <= 16U, "Aggregate event payload arity must be in 1..16");
  if constexpr (kArity == 1U) {
    auto& [f0] = out_value;
    return read_field_pack(reader, f0);
  } else if constexpr (kArity == 2U) {
    auto& [f0, f1] = out_value;
    return read_field_pack(reader, f0, f1);
  } else if constexpr (kArity == 3U) {
    auto& [f0, f1, f2] = out_value;
    return read_field_pack(reader, f0, f1, f2);
  } else if constexpr (kArity == 4U) {
    auto& [f0, f1, f2, f3] = out_value;
    return read_field_pack(reader, f0, f1, f2, f3);
  } else if constexpr (kArity == 5U) {
    auto& [f0, f1, f2, f3, f4] = out_value;
    return read_field_pack(reader, f0, f1, f2, f3, f4);
  } else if constexpr (kArity == 6U) {
    auto& [f0, f1, f2, f3, f4, f5] = out_value;
    return read_field_pack(reader, f0, f1, f2, f3, f4, f5);
  } else if constexpr (kArity == 7U) {
    auto& [f0, f1, f2, f3, f4, f5, f6] = out_value;
    return read_field_pack(reader, f0, f1, f2, f3, f4, f5, f6);
  } else if constexpr (kArity == 8U) {
    auto& [f0, f1, f2, f3, f4, f5, f6, f7] = out_value;
    return read_field_pack(reader, f0, f1, f2, f3, f4, f5, f6, f7);
  } else if constexpr (kArity == 9U) {
    auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8] = out_value;
    return read_field_pack(reader, f0, f1, f2, f3, f4, f5, f6, f7, f8);
  } else if constexpr (kArity == 10U) {
    auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9] = out_value;
    return read_field_pack(reader, f0, f1, f2, f3, f4, f5, f6, f7, f8, f9);
  } else if constexpr (kArity == 11U) {
    auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10] = out_value;
    return read_field_pack(reader, f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10);
  } else if constexpr (kArity == 12U) {
    auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11] = out_value;
    return read_field_pack(reader, f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11);
  } else if constexpr (kArity == 13U) {
    auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12] = out_value;
    return read_field_pack(reader, f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12);
  } else if constexpr (kArity == 14U) {
    auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13] = out_value;
    return read_field_pack(reader, f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13);
  } else if constexpr (kArity == 15U) {
    auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14] = out_value;
    return read_field_pack(reader, f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13,
                           f14);
  } else {
    auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15] = out_value;
    return read_field_pack(reader, f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13,
                           f14, f15);
  }
}

template <typename FieldType>
[[nodiscard]] foundation::Status write_event_field(MessageWriter& writer,
                                                   const FieldType& field) noexcept {
  using CleanField = std::remove_cvref_t<FieldType>;
  if constexpr (std::is_same_v<CleanField, bool>) {
    return writer.write_bool(field);
  } else if constexpr (std::is_integral_v<CleanField> && sizeof(CleanField) == 1U) {
    return writer.write_u8(static_cast<std::uint8_t>(field));
  } else if constexpr (std::is_integral_v<CleanField> && sizeof(CleanField) == 2U) {
    return writer.write_u16(static_cast<std::uint16_t>(field));
  } else if constexpr (std::is_integral_v<CleanField> && sizeof(CleanField) == 4U) {
    return writer.write_u32(static_cast<std::uint32_t>(field));
  } else if constexpr (std::is_integral_v<CleanField> && sizeof(CleanField) == 8U) {
    return writer.write_u64(static_cast<std::uint64_t>(field));
  } else if constexpr (std::is_enum_v<CleanField>) {
    return write_event_field(writer, static_cast<std::underlying_type_t<CleanField>>(field));
  } else if constexpr (std::is_same_v<CleanField, foundation::Status>) {
    return writer.write_status(field);
  } else if constexpr (std::is_same_v<CleanField, foundation::Duration>) {
    return writer.write_duration(field);
  } else if constexpr (std::is_same_v<CleanField, foundation::MonotonicTime>) {
    return writer.write_monotonic_time(field);
  } else if constexpr (IsStrongId<CleanField>::value) {
    return write_event_field(writer, field.raw());
  } else if constexpr (IsStaticString<CleanField>::value) {
    return writer.write_string(field.view(), false);
  } else if constexpr (ParseablePathValue<CleanField>) {
    return writer.write_string(field.view(), false);
  } else if constexpr (PermilleRateValue<CleanField>) {
    const foundation::Status s1 = writer.write_u16(field.rate_permille());
    if (!s1.is_ok()) {
      return s1;
    }
    const foundation::Status s2 = writer.write_bool(field.is_pitch_preserving());
    if (!s2.is_ok()) {
      return s2;
    }
    const foundation::Status s3 = write_event_field(writer, field.silence_trim_mode());
    return s3.is_ok() ? writer.write_i16(field.silence_gate_dbfs()) : s3;
  } else if constexpr (ExplicitMessageCodablePayload<CleanField>) {
    return field.encode(writer);
  } else if constexpr (SupportedAggregateEventPayload<CleanField>) {
    return write_aggregate_fields(writer, field);
  } else {
    static_assert(sizeof(CleanField) == 0U,
                  "Event payload field type is not wire-safe; provide explicit encode/decode");
    return foundation::StatusCode::NotSupported;
  }
}

template <typename FieldType>
[[nodiscard]] foundation::Status read_event_field(MessageReader& reader,
                                                  FieldType& out_field) noexcept {
  using CleanField = std::remove_cvref_t<FieldType>;
  if constexpr (std::is_same_v<CleanField, bool>) {
    const auto v = reader.read_bool();
    if (!v.has_value()) {
      return v.error();
    }
    out_field = v.value();
    return foundation::Status::ok();
  } else if constexpr (std::is_integral_v<CleanField> && sizeof(CleanField) == 1U) {
    const auto v = reader.read_u8();
    if (!v.has_value()) {
      return v.error();
    }
    out_field = static_cast<CleanField>(v.value());
    return foundation::Status::ok();
  } else if constexpr (std::is_integral_v<CleanField> && sizeof(CleanField) == 2U) {
    const auto v = reader.read_u16();
    if (!v.has_value()) {
      return v.error();
    }
    out_field = static_cast<CleanField>(v.value());
    return foundation::Status::ok();
  } else if constexpr (std::is_integral_v<CleanField> && sizeof(CleanField) == 4U) {
    const auto v = reader.read_u32();
    if (!v.has_value()) {
      return v.error();
    }
    out_field = static_cast<CleanField>(v.value());
    return foundation::Status::ok();
  } else if constexpr (std::is_integral_v<CleanField> && sizeof(CleanField) == 8U) {
    const auto v = reader.read_u64();
    if (!v.has_value()) {
      return v.error();
    }
    out_field = static_cast<CleanField>(v.value());
    return foundation::Status::ok();
  } else if constexpr (std::is_enum_v<CleanField>) {
    std::underlying_type_t<CleanField> raw_enum{};
    const foundation::Status st = read_event_field(reader, raw_enum);
    if (st.is_ok()) {
      out_field = static_cast<CleanField>(raw_enum);
    }
    return st;
  } else if constexpr (std::is_same_v<CleanField, foundation::Status>) {
    const auto v = reader.read_status();
    if (!v.has_value()) {
      return v.error();
    }
    out_field = v.value();
    return foundation::Status::ok();
  } else if constexpr (std::is_same_v<CleanField, foundation::Duration>) {
    const auto v = reader.read_duration();
    if (!v.has_value()) {
      return v.error();
    }
    out_field = v.value();
    return foundation::Status::ok();
  } else if constexpr (std::is_same_v<CleanField, foundation::MonotonicTime>) {
    const auto v = reader.read_monotonic_time();
    if (!v.has_value()) {
      return v.error();
    }
    out_field = v.value();
    return foundation::Status::ok();
  } else if constexpr (IsStrongId<CleanField>::value) {
    typename CleanField::ValueType raw_val{};
    const foundation::Status st = read_event_field(reader, raw_val);
    if (st.is_ok()) {
      out_field = CleanField{raw_val};
    }
    return st;
  } else if constexpr (IsStaticString<CleanField>::value) {
    const auto sv = reader.read_string(CleanField::capacity(), false);
    if (!sv.has_value()) {
      return sv.error();
    }
    out_field.clear();
    if (!out_field.assign(sv.value()) || out_field.size() != sv.value().size()) {
      return foundation::StatusCode::MalformedPayload;
    }
    return foundation::Status::ok();
  } else if constexpr (ParseablePathValue<CleanField>) {
    const auto sv = reader.read_string(kMaxEventPayloadBytes, false);
    if (!sv.has_value()) {
      return sv.error();
    }
    if (sv.value().empty()) {
      out_field = CleanField{};
      return foundation::Status::ok();
    }
    const auto parsed = CleanField::parse(sv.value());
    if (!parsed.has_value()) {
      return parsed.error();
    }
    out_field = parsed.value();
    return foundation::Status::ok();
  } else if constexpr (PermilleRateValue<CleanField>) {
    const auto rate = reader.read_u16();
    const auto pitch = reader.read_bool();
    using TrimMode = std::remove_cvref_t<decltype(out_field.silence_trim_mode())>;
    TrimMode trim{};
    if (!rate.has_value()) {
      return rate.error();
    }
    if (!pitch.has_value()) {
      return pitch.error();
    }
    const foundation::Status trim_st = read_event_field(reader, trim);
    if (!trim_st.is_ok()) {
      return trim_st;
    }
    const auto gate = reader.read_i16();
    if (!gate.has_value()) {
      return gate.error();
    }
    auto built = CleanField::from_permille(rate.value(), pitch.value(), trim);
    if (!built.has_value()) {
      return built.error();
    }
    built.value().set_silence_trim(trim, gate.value());
    out_field = built.value();
    return foundation::Status::ok();
  } else if constexpr (ExplicitMessageCodablePayload<CleanField>) {
    const auto decoded = CleanField::decode(reader);
    if (!decoded.has_value()) {
      return decoded.error();
    }
    out_field = decoded.value();
    return foundation::Status::ok();
  } else if constexpr (SupportedAggregateEventPayload<CleanField>) {
    return read_aggregate_fields(reader, out_field);
  } else {
    static_assert(sizeof(CleanField) == 0U,
                  "Event payload field type is not wire-safe; provide explicit encode/decode");
    return foundation::StatusCode::NotSupported;
  }
}

template <typename T>
concept WireSafeEventPayload =
    WireUniqueObjectPayload<T> || ExplicitMessageCodablePayload<T> ||
    SupportedAggregateEventPayload<T>;

}  // namespace detail

struct SubscriptionIdTag {};
using SubscriptionId = foundation::StrongId<SubscriptionIdTag, std::uint64_t>;

// Zero-heap self-contained event sample delivered to a `TopicSubscription` consumer.
// Inline capacity (`kMaxInlinePayloadBytes == 2016`) matches `EventTopicDescriptor` and
// `TypedEventTopic` (`2016 + 32-byte EventDeliveryEnvelope == 2048 == kMaxAsyncMessageBytes`),
// eliminating any possibility of `BufferTooSmall` head-of-line wedging on a subscription channel.
struct PublishedEvent {
  static constexpr std::size_t kMaxInlinePayloadBytes = kMaxEventPayloadBytes;

  TopicId topic_id{};
  std::uint64_t sequence_number{0};
  system::ProcessId publisher_process_id{};
  foundation::MonotonicTime published_at{};
  SchemaVersion schema_version{1U};
  bool is_retained_snapshot{false};
  std::uint16_t payload_length{0};
  alignas(8) std::array<std::uint8_t, kMaxInlinePayloadBytes> payload_storage{};

  [[nodiscard]] std::span<const std::uint8_t> payload() const noexcept {
    const std::size_t bounded_len =
        (payload_length <= kMaxInlinePayloadBytes) ? payload_length : kMaxInlinePayloadBytes;
    return std::span<const std::uint8_t>{payload_storage.data(), bounded_len};
  }

  [[nodiscard]] MessageReader reader() const noexcept { return MessageReader{payload()}; }

  // Direct zero-copy fixed-layout decoder restricted strictly to padding-free wire representations
  // (`std::has_unique_object_representations_v<PayloadStruct>`).
  template <typename PayloadStruct>
  requires(detail::WireUniqueObjectPayload<PayloadStruct>)
  [[nodiscard]] foundation::Expected<PayloadStruct> decode_wire_struct() const noexcept {
    if (payload_length != sizeof(PayloadStruct)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    PayloadStruct decoded{};
    std::memcpy(&decoded, payload_storage.data(), sizeof(PayloadStruct));
    return decoded;
  }

  // Type-safe structured payload decoder:
  //   - Uses `decode_wire_struct` (`memcpy`) ONLY when `std::has_unique_object_representations_v<T>`
  //     is `true` (never raw-copying structs with host padding or trap-capable `bool` bytes).
  //   - Otherwise dispatches to `PayloadStruct::decode(MessageReader&)` or field-by-field
  //     canonical little-endian aggregate deserialization.
  template <typename PayloadStruct>
  requires(detail::WireSafeEventPayload<PayloadStruct>)
  [[nodiscard]] foundation::Expected<PayloadStruct> decode_struct() const noexcept {
    if constexpr (detail::WireUniqueObjectPayload<PayloadStruct>) {
      return decode_wire_struct<PayloadStruct>();
    } else if constexpr (detail::ExplicitMessageCodablePayload<PayloadStruct>) {
      MessageReader r = reader();
      auto decoded = PayloadStruct::decode(r);
      if (!decoded.has_value()) {
        return foundation::unexpected(decoded.error());
      }
      if (!r.at_end()) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
      }
      return decoded.value();
    } else {
      MessageReader r = reader();
      PayloadStruct decoded{};
      const foundation::Status st = detail::read_aggregate_fields(r, decoded);
      if (!st.is_ok()) {
        return foundation::unexpected(st);
      }
      if (!r.at_end()) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
      }
      return decoded;
    }
  }
};

// Move-only RAII subscription stream receiving published events over a dedicated buffered `Channel`.
// Automatically closes the delivery channel and cancels the broker registration on destruction.
class TopicSubscription {
 public:
  TopicSubscription() noexcept = default;

  TopicSubscription(SubscriptionId sub_id, TopicId subscribed_topic, Channel stream_channel) noexcept
      : subscription_id_(sub_id),
        topic_id_(subscribed_topic),
        delivery_channel_(std::move(stream_channel)) {}

  TopicSubscription(const TopicSubscription&) = delete;
  TopicSubscription& operator=(const TopicSubscription&) = delete;

  TopicSubscription(TopicSubscription&& other) noexcept
      : subscription_id_(std::exchange(other.subscription_id_, SubscriptionId::invalid())),
        topic_id_(std::exchange(other.topic_id_, TopicId::invalid())),
        delivery_channel_(std::move(other.delivery_channel_)),
        dropped_count_(std::exchange(other.dropped_count_, 0ULL)),
        malformed_count_(std::exchange(other.malformed_count_, 0ULL)),
        last_sequence_(std::exchange(other.last_sequence_, 0ULL)) {}

  TopicSubscription& operator=(TopicSubscription&& other) noexcept {
    if (this != &other) {
      unsubscribe();
      subscription_id_ = std::exchange(other.subscription_id_, SubscriptionId::invalid());
      topic_id_ = std::exchange(other.topic_id_, TopicId::invalid());
      delivery_channel_ = std::move(other.delivery_channel_);
      dropped_count_ = std::exchange(other.dropped_count_, 0ULL);
      malformed_count_ = std::exchange(other.malformed_count_, 0ULL);
      last_sequence_ = std::exchange(other.last_sequence_, 0ULL);
    }
    return *this;
  }

  ~TopicSubscription() noexcept { unsubscribe(); }

  [[nodiscard]] bool is_active() const noexcept {
    return subscription_id_.is_valid() && delivery_channel_.is_valid();
  }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }

  [[nodiscard]] SubscriptionId id() const noexcept { return subscription_id_; }
  [[nodiscard]] TopicId topic_id() const noexcept { return topic_id_; }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return delivery_channel_.handle(); }
  [[nodiscard]] std::uint64_t dropped_events_detected() const noexcept { return dropped_count_; }
  [[nodiscard]] std::uint64_t malformed_packets_dropped() const noexcept {
    return malformed_count_;
  }

  void unsubscribe() noexcept {
    (void)delivery_channel_.release_handle().reset();
    subscription_id_ = SubscriptionId::invalid();
    topic_id_ = TopicId::invalid();
  }

  // Small-stack (`< 512 B`) non-blocking poll decoding directly into caller-owned `out_event`
  // using a caller-supplied `scratch_2048` wire buffer (`>= kMaxAsyncMessageBytes` = 2048 B).
  [[nodiscard]] foundation::Status try_next_event_into(
      PublishedEvent& out_event, std::span<std::uint8_t> scratch_2048) noexcept {
    if (!is_active()) {
      return foundation::StatusCode::InvalidHandle;
    }
    if (scratch_2048.size() < kMaxAsyncMessageBytes) {
      return foundation::StatusCode::BufferTooSmall;
    }
    const auto pkt = delivery_channel_.receive(
        scratch_2048.first(kMaxAsyncMessageBytes), {}, ChannelReadMode::MayDiscardExcess);
    if (!pkt.has_value()) {
      return pkt.error();
    }
    const foundation::Status unpack_st = unpack_delivery_frame(
        pkt.value(),
        std::span<const std::uint8_t>{scratch_2048.data(), pkt.value().copied_payload_bytes},
        out_event);
    if (!unpack_st.is_ok()) {
      ++malformed_count_;
      return unpack_st;
    }
    return foundation::Status::ok();
  }

  // Small-coroutine-frame (`<= 256 B`, fits `CoroutineFramePool` 512 B slab) & small-stack
  // (`< 512 B`) coroutine awaiting the next published event directly into caller-owned storage.
  [[nodiscard]] coroutines::Task<foundation::Status> async_next_event_into(
      PublishedEvent& out_event,
      std::span<std::uint8_t> scratch_2048,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (!is_active()) {
      co_return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    if (scratch_2048.size() < kMaxAsyncMessageBytes) {
      co_return foundation::Status{foundation::StatusCode::BufferTooSmall};
    }
    const auto pkt = co_await delivery_channel_.async_receive(
        scratch_2048.first(kMaxAsyncMessageBytes), {}, deadline, executor,
        ChannelReadMode::MayDiscardExcess);
    if (!pkt.has_value()) {
      co_return pkt.error();
    }
    const foundation::Status unpack_st = unpack_delivery_frame(
        pkt.value(),
        std::span<const std::uint8_t>{scratch_2048.data(), pkt.value().copied_payload_bytes},
        out_event);
    if (!unpack_st.is_ok()) {
      ++malformed_count_;
      co_return unpack_st;
    }
    co_return foundation::Status::ok();
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_next_event_into(
      PublishedEvent& out_event,
      std::span<std::uint8_t> scratch_2048,
      system::EventLoop& loop,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    return async_next_event_into(out_event, scratch_2048,
                                 static_cast<coroutines::IAsyncExecutor*>(&loop), deadline);
  }

  // Non-blocking poll for the next queued topic event (`StatusCode::QueueEmpty` if none pending).
  // Reads into a full `kMaxAsyncMessageBytes` (`2048`-byte) wire frame using `MayDiscardExcess`
  // so no oversized or corrupt packet can ever head-of-line wedge `delivery_channel_`.
  // Prefer `try_next_event_into()` on ESP32-S3 threads to keep stack frames `< 512 B`.
  [[nodiscard]] foundation::Expected<PublishedEvent> try_next_event() noexcept {
    if (!is_active()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    alignas(8) std::array<std::uint8_t, kMaxAsyncMessageBytes> wire_frame{};
    const auto pkt =
        delivery_channel_.receive(wire_frame, {}, ChannelReadMode::MayDiscardExcess);
    if (!pkt.has_value()) {
      return foundation::unexpected(pkt.error());
    }
    PublishedEvent event_out{};
    const foundation::Status unpack_st = unpack_delivery_frame(
        pkt.value(), std::span<const std::uint8_t>{wire_frame.data(), pkt.value().copied_payload_bytes},
        event_out);
    if (!unpack_st.is_ok()) {
      ++malformed_count_;
      return foundation::unexpected(unpack_st);
    }
    return event_out;
  }

  // C++20 coroutine awaiting the next published event on `delivery_channel_`.
  [[nodiscard]] coroutines::Task<foundation::Expected<PublishedEvent>> async_next_event(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (!is_active()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    alignas(8) std::array<std::uint8_t, kMaxAsyncMessageBytes> wire_frame{};
    const auto pkt = co_await delivery_channel_.async_receive(
        wire_frame, {}, deadline, executor, ChannelReadMode::MayDiscardExcess);
    if (!pkt.has_value()) {
      co_return foundation::unexpected(pkt.error());
    }
    PublishedEvent event_out{};
    const foundation::Status unpack_st = unpack_delivery_frame(
        pkt.value(), std::span<const std::uint8_t>{wire_frame.data(), pkt.value().copied_payload_bytes},
        event_out);
    if (!unpack_st.is_ok()) {
      ++malformed_count_;
      co_return foundation::unexpected(unpack_st);
    }
    co_return event_out;
  }

 private:
  [[nodiscard]] foundation::Status unpack_delivery_frame(
      const ReceivedChannelPacket& pkt, std::span<const std::uint8_t> raw_frame,
      PublishedEvent& out_event) noexcept {
    if (pkt.is_truncated() || raw_frame.size() < EventDeliveryEnvelope::kWireSizeBytes) {
      return foundation::StatusCode::MalformedPayload;
    }
    const auto env_res = EventDeliveryEnvelope::decode_little_endian(raw_frame);
    if (!env_res.has_value()) {
      return env_res.error();
    }
    const EventDeliveryEnvelope& env = env_res.value();
    if (topic_id_.is_valid() && env.topic_id != topic_id_) {
      return foundation::StatusCode::ProtocolError;
    }
    if (raw_frame.size() != (EventDeliveryEnvelope::kWireSizeBytes + env.payload_bytes)) {
      return foundation::StatusCode::MalformedPayload;
    }

    const std::uint64_t seq = env.sequence_number;
    if (last_sequence_ != 0ULL && seq > (last_sequence_ + 1ULL)) {
      dropped_count_ += (seq - last_sequence_ - 1ULL);
    }
    if (seq != 0ULL) {
      last_sequence_ = seq;
    }

    out_event.topic_id = env.topic_id;
    out_event.sequence_number = seq;
    out_event.publisher_process_id = env.publisher_process_id;
    out_event.published_at =
        (env.published_at.nanoseconds() != 0ULL) ? env.published_at : pkt.timestamp;
    out_event.schema_version = env.schema_version;
    out_event.is_retained_snapshot = pkt.header.flag_set().has(MessageFlag::RetainedEvent);
    out_event.payload_length = env.payload_bytes;
    if (env.payload_bytes > 0U) {
      std::memcpy(out_event.payload_storage.data(),
                  raw_frame.data() + EventDeliveryEnvelope::kWireSizeBytes, env.payload_bytes);
    }
    return foundation::Status::ok();
  }

  SubscriptionId subscription_id_{};
  TopicId topic_id_{};
  Channel delivery_channel_{};
  std::uint64_t dropped_count_{0};
  std::uint64_t malformed_count_{0};
  std::uint64_t last_sequence_{0};
};

struct SubscribeOptions {
  DeliveryQos delivery_qos{DeliveryQos::DropOldest};
  std::uint16_t queue_depth{16U};
  bool receive_retained_snapshot{true};
};

// System & Environment publish-subscribe EventBus client supporting volatile broadcasts,
// retained state snapshots, QoS backpressure control, and strongly-typed topic helpers.
class EventBusClient {
 public:
  EventBusClient() noexcept = default;
  explicit EventBusClient(system::DescriptorHandle broker_handle) noexcept
      : broker_handle_(std::move(broker_handle)) {}

  EventBusClient(const EventBusClient&) = delete;
  EventBusClient& operator=(const EventBusClient&) = delete;
  EventBusClient(EventBusClient&&) noexcept = default;
  EventBusClient& operator=(EventBusClient&&) noexcept = default;
  ~EventBusClient() noexcept = default;

  // Connects to the Environment EventBus broker endpoint within the caller's security domain.
  [[nodiscard]] static foundation::Expected<EventBusClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static EventBusClient adopt(system::DescriptorHandle broker_handle) noexcept {
    return EventBusClient{std::move(broker_handle)};
  }

  // Canonical wire helper used by the EventBus Broker to frame an `EventDeliveryEnvelope` +
  // payload into a `delivery_channel_` buffer (`<= kMaxAsyncMessageBytes == 2048` bytes).
  [[nodiscard]] static foundation::Expected<std::size_t> encode_delivery_frame(
      EventDeliveryEnvelope envelope, std::span<const std::uint8_t> payload,
      std::span<std::uint8_t> out_frame) noexcept {
    if (!envelope.topic_id.is_valid() || envelope.schema_version == 0U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (payload.size() > kMaxEventPayloadBytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MessageTooLarge});
    }
    const std::size_t total_bytes = EventDeliveryEnvelope::kWireSizeBytes + payload.size();
    if (out_frame.size() < total_bytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    envelope.payload_bytes = static_cast<std::uint16_t>(payload.size());
    envelope.encode_little_endian(
        std::span<std::uint8_t, EventDeliveryEnvelope::kWireSizeBytes>{
            out_frame.data(), EventDeliveryEnvelope::kWireSizeBytes});
    if (!payload.empty()) {
      std::memcpy(out_frame.data() + EventDeliveryEnvelope::kWireSizeBytes, payload.data(),
                  payload.size());
    }
    return total_bytes;
  }

  [[nodiscard]] bool is_connected() const noexcept { return broker_handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return broker_handle_.borrow(); }

  [[nodiscard]] foundation::Status register_topic(
      const EventTopicDescriptor& descriptor) const noexcept;

  [[nodiscard]] foundation::Status publish(
      TopicId topic_id, std::span<const std::uint8_t> payload,
      SchemaVersion schema_version = 1U) const noexcept;

  // Publishes an event AND updates the broker's retained snapshot for late-joining subscribers.
  [[nodiscard]] foundation::Status publish_retained(
      TopicId topic_id, std::span<const std::uint8_t> payload,
      SchemaVersion schema_version = 1U) const noexcept;

  [[nodiscard]] foundation::Status clear_retained(TopicId topic_id) const noexcept;

  template <typename TypedTopicSpec>
  requires(detail::WireSafeEventPayload<typename TypedTopicSpec::PayloadType>)
  [[nodiscard]] foundation::Status publish_typed(
      const TypedTopicSpec& topic_spec,
      const typename TypedTopicSpec::PayloadType& sample) const noexcept {
    using PayloadStruct = typename TypedTopicSpec::PayloadType;
    if constexpr (detail::WireUniqueObjectPayload<PayloadStruct>) {
      const auto raw_bytes = std::span<const std::uint8_t>{
          reinterpret_cast<const std::uint8_t*>(&sample), sizeof(PayloadStruct)};
      return publish(topic_spec.id, raw_bytes, TypedTopicSpec::schema_version());
    } else if constexpr (detail::ExplicitMessageCodablePayload<PayloadStruct>) {
      InlineMessageWriter<kMaxEventPayloadBytes> writer{};
      const foundation::Status st = sample.encode(writer);
      if (!st.is_ok()) {
        return st;
      }
      return publish(topic_spec.id, writer.written_span(), TypedTopicSpec::schema_version());
    } else {
      InlineMessageWriter<kMaxEventPayloadBytes> writer{};
      const foundation::Status st = detail::write_aggregate_fields(writer, sample);
      if (!st.is_ok()) {
        return st;
      }
      return publish(topic_spec.id, writer.written_span(), TypedTopicSpec::schema_version());
    }
  }

  template <typename TypedTopicSpec>
  requires(detail::WireSafeEventPayload<typename TypedTopicSpec::PayloadType>)
  [[nodiscard]] foundation::Status publish_retained_typed(
      const TypedTopicSpec& topic_spec,
      const typename TypedTopicSpec::PayloadType& sample) const noexcept {
    using PayloadStruct = typename TypedTopicSpec::PayloadType;
    if constexpr (detail::WireUniqueObjectPayload<PayloadStruct>) {
      const auto raw_bytes = std::span<const std::uint8_t>{
          reinterpret_cast<const std::uint8_t*>(&sample), sizeof(PayloadStruct)};
      return publish_retained(topic_spec.id, raw_bytes, TypedTopicSpec::schema_version());
    } else if constexpr (detail::ExplicitMessageCodablePayload<PayloadStruct>) {
      InlineMessageWriter<kMaxEventPayloadBytes> writer{};
      const foundation::Status st = sample.encode(writer);
      if (!st.is_ok()) {
        return st;
      }
      return publish_retained(topic_spec.id, writer.written_span(),
                              TypedTopicSpec::schema_version());
    } else {
      InlineMessageWriter<kMaxEventPayloadBytes> writer{};
      const foundation::Status st = detail::write_aggregate_fields(writer, sample);
      if (!st.is_ok()) {
        return st;
      }
      return publish_retained(topic_spec.id, writer.written_span(),
                              TypedTopicSpec::schema_version());
    }
  }

  [[nodiscard]] foundation::Expected<TopicSubscription> subscribe(
      TopicId topic_id, const SubscribeOptions& options = {}) const noexcept;

  template <typename TypedTopicSpec>
  [[nodiscard]] foundation::Expected<TopicSubscription> subscribe_typed(
      const TypedTopicSpec& topic_spec, std::uint16_t queue_depth = 16U,
      bool receive_retained = true) const noexcept {
    return subscribe(topic_spec.id,
                     SubscribeOptions{TypedTopicSpec::delivery_qos(), queue_depth, receive_retained});
  }

 private:
  system::DescriptorHandle broker_handle_{};
};

static_assert(PublishedEvent::kMaxInlinePayloadBytes == kMaxEventPayloadBytes);
static_assert(EventDeliveryEnvelope::kWireSizeBytes + PublishedEvent::kMaxInlinePayloadBytes ==
              kMaxAsyncMessageBytes);

}  // namespace gbx::api::ipc
