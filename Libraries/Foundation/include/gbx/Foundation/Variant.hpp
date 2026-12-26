/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   Variant.hpp
 *
 * Freestanding, exception-free tagged union (`Variant<Types...>`) with
 * `Monostate`, inline aligned storage, visitation, and zero heap allocation.
 */

#pragma once

#include <algorithm>
#include <compare>
#include <cstddef>
#include <new>
#include <type_traits>
#include <utility>

namespace gbx::foundation {

struct Monostate {
  [[nodiscard]] constexpr auto operator<=>(const Monostate&) const noexcept = default;
};

template <typename TargetType>
struct InPlaceTypeTag {
  explicit constexpr InPlaceTypeTag() noexcept = default;
};

template <typename TargetType>
inline constexpr InPlaceTypeTag<TargetType> kInPlaceType{};

template <std::size_t TargetIndex>
struct InPlaceIndexTag {
  explicit constexpr InPlaceIndexTag() noexcept = default;
};

template <std::size_t TargetIndex>
inline constexpr InPlaceIndexTag<TargetIndex> kInPlaceIndex{};

namespace detail {

template <std::size_t CurrentIndex, typename TargetType, typename... List>
struct TypeToIndexImpl;

template <std::size_t CurrentIndex, typename TargetType, typename Head, typename... Tail>
struct TypeToIndexImpl<CurrentIndex, TargetType, Head, Tail...> {
  static constexpr std::size_t kValue =
      std::is_same_v<TargetType, Head>
          ? CurrentIndex
          : TypeToIndexImpl<CurrentIndex + 1, TargetType, Tail...>::kValue;
};

template <std::size_t CurrentIndex, typename TargetType>
struct TypeToIndexImpl<CurrentIndex, TargetType> {
  static constexpr std::size_t kValue = static_cast<std::size_t>(-1);
};

template <std::size_t TargetIndex, typename Head, typename... Tail>
struct IndexToTypeImpl {
  using Type = typename IndexToTypeImpl<TargetIndex - 1, Tail...>::Type;
};

template <typename Head, typename... Tail>
struct IndexToTypeImpl<0, Head, Tail...> {
  using Type = Head;
};

template <typename TargetType, typename... List>
inline constexpr std::size_t kTypeOccurrences =
    (static_cast<std::size_t>(std::is_same_v<TargetType, List>) + ... + 0U);

}  // namespace detail

// Freestanding C++20 tagged union Variant<Alternatives...> with zero exceptions
// (no std::bad_variant_access), zero RTTI, and pointer-based safe inspection via get_if().
template <typename... Alternatives>
class Variant {
  static_assert(sizeof...(Alternatives) > 0, "Variant requires at least one alternative type");
  static_assert((!std::is_reference_v<Alternatives> && ...),
                "Variant alternatives cannot be reference types");
  static_assert((!std::is_void_v<Alternatives> && ...),
                "Variant alternatives cannot be void (use Monostate)");

 public:
  static constexpr std::size_t kAlternativeCount = sizeof...(Alternatives);
  static constexpr std::size_t kInvalidIndex = static_cast<std::size_t>(-1);

  template <std::size_t TargetIndex>
  requires(TargetIndex < kAlternativeCount)
  using AlternativeAt = typename detail::IndexToTypeImpl<TargetIndex, Alternatives...>::Type;

  template <typename TargetType>
  static constexpr std::size_t index_of_type() noexcept {
    return detail::TypeToIndexImpl<0, TargetType, Alternatives...>::kValue;
  }

  constexpr Variant() noexcept(std::is_nothrow_default_constructible_v<AlternativeAt<0>>)
      requires(std::is_default_constructible_v<AlternativeAt<0>>)
      : active_index_(0) {
    ::new (storage_) AlternativeAt<0>();
  }

  template <typename TargetType, typename... ConstructArgs>
  requires(detail::kTypeOccurrences<TargetType, Alternatives...> == 1 &&
           std::is_constructible_v<TargetType, ConstructArgs...>)
  explicit constexpr Variant(InPlaceTypeTag<TargetType>, ConstructArgs&&... construct_args) noexcept(
      std::is_nothrow_constructible_v<TargetType, ConstructArgs...>)
      : active_index_(index_of_type<TargetType>()) {
    ::new (storage_) TargetType(std::forward<ConstructArgs>(construct_args)...);
  }

  template <std::size_t TargetIndex, typename... ConstructArgs>
  requires(TargetIndex < kAlternativeCount &&
           std::is_constructible_v<AlternativeAt<TargetIndex>, ConstructArgs...>)
  explicit constexpr Variant(
      InPlaceIndexTag<TargetIndex>, ConstructArgs&&... construct_args) noexcept(
      std::is_nothrow_constructible_v<AlternativeAt<TargetIndex>, ConstructArgs...>)
      : active_index_(TargetIndex) {
    ::new (storage_) AlternativeAt<TargetIndex>(std::forward<ConstructArgs>(construct_args)...);
  }

  template <typename ValueArg, typename Decayed = std::decay_t<ValueArg>>
  requires(!std::is_same_v<Decayed, Variant> &&
           detail::kTypeOccurrences<Decayed, Alternatives...> == 1 &&
           std::is_constructible_v<Decayed, ValueArg&&>)
  constexpr Variant(ValueArg&& initial_value) noexcept(
      std::is_nothrow_constructible_v<Decayed, ValueArg&&>)
      : active_index_(index_of_type<Decayed>()) {
    ::new (storage_) Decayed(std::forward<ValueArg>(initial_value));
  }

  Variant(const Variant& other) noexcept(
      (std::is_nothrow_copy_constructible_v<Alternatives> && ...))
      requires((std::is_copy_constructible_v<Alternatives> && ...))
      : active_index_(other.active_index_) {
    copy_from_index(active_index_, storage_, other.storage_);
  }

  Variant(Variant&& other) noexcept((std::is_nothrow_move_constructible_v<Alternatives> && ...))
      requires((std::is_move_constructible_v<Alternatives> && ...))
      : active_index_(other.active_index_) {
    move_from_index(active_index_, storage_, other.storage_);
  }

  ~Variant() noexcept { destroy_active(); }

  Variant& operator=(const Variant& other) noexcept(
      (std::is_nothrow_copy_constructible_v<Alternatives> && ...))
      requires((std::is_copy_constructible_v<Alternatives> && ...)) {
    if (this != &other) {
      destroy_active();
      active_index_ = other.active_index_;
      copy_from_index(active_index_, storage_, other.storage_);
    }
    return *this;
  }

  Variant& operator=(Variant&& other) noexcept(
      (std::is_nothrow_move_constructible_v<Alternatives> && ...))
      requires((std::is_move_constructible_v<Alternatives> && ...)) {
    if (this != &other) {
      destroy_active();
      active_index_ = other.active_index_;
      move_from_index(active_index_, storage_, other.storage_);
    }
    return *this;
  }

  template <typename TargetType, typename... ConstructArgs>
  requires(detail::kTypeOccurrences<TargetType, Alternatives...> == 1 &&
           std::is_constructible_v<TargetType, ConstructArgs...>)
  TargetType& emplace(ConstructArgs&&... construct_args) noexcept {
    destroy_active();
    active_index_ = index_of_type<TargetType>();
    return *(::new (storage_) TargetType(std::forward<ConstructArgs>(construct_args)...));
  }

  template <std::size_t TargetIndex, typename... ConstructArgs>
  requires(TargetIndex < kAlternativeCount &&
           std::is_constructible_v<AlternativeAt<TargetIndex>, ConstructArgs...>)
  AlternativeAt<TargetIndex>& emplace_index(ConstructArgs&&... construct_args) noexcept {
    destroy_active();
    active_index_ = TargetIndex;
    return *(::new (storage_)
                 AlternativeAt<TargetIndex>(std::forward<ConstructArgs>(construct_args)...));
  }

  [[nodiscard]] constexpr std::size_t index() const noexcept { return active_index_; }

  template <typename TargetType>
  [[nodiscard]] constexpr bool holds_alternative() const noexcept {
    constexpr std::size_t idx = index_of_type<TargetType>();
    static_assert(idx != kInvalidIndex, "TargetType is not an alternative of this Variant");
    return active_index_ == idx;
  }

  template <std::size_t TargetIndex>
  requires(TargetIndex < kAlternativeCount)
  [[nodiscard]] AlternativeAt<TargetIndex>* get_if_index() noexcept {
    if (active_index_ != TargetIndex) {
      return nullptr;
    }
    return std::launder(reinterpret_cast<AlternativeAt<TargetIndex>*>(storage_));
  }

  template <std::size_t TargetIndex>
  requires(TargetIndex < kAlternativeCount)
  [[nodiscard]] const AlternativeAt<TargetIndex>* get_if_index() const noexcept {
    if (active_index_ != TargetIndex) {
      return nullptr;
    }
    return std::launder(reinterpret_cast<const AlternativeAt<TargetIndex>*>(storage_));
  }

  template <typename TargetType>
  [[nodiscard]] TargetType* get_if() noexcept {
    constexpr std::size_t idx = index_of_type<TargetType>();
    static_assert(idx != kInvalidIndex, "TargetType is not an alternative of this Variant");
    return get_if_index<idx>();
  }

  template <typename TargetType>
  [[nodiscard]] const TargetType* get_if() const noexcept {
    constexpr std::size_t idx = index_of_type<TargetType>();
    static_assert(idx != kInvalidIndex, "TargetType is not an alternative of this Variant");
    return get_if_index<idx>();
  }

  template <typename Visitor>
  decltype(auto) visit(Visitor&& visitor) & noexcept {
    return visit_impl<0>(*this, std::forward<Visitor>(visitor));
  }

  template <typename Visitor>
  decltype(auto) visit(Visitor&& visitor) const& noexcept {
    return visit_const_impl<0>(*this, std::forward<Visitor>(visitor));
  }

 private:
  static constexpr std::size_t kStorageSize = std::max({sizeof(Alternatives)...});
  static constexpr std::size_t kStorageAlign = std::max({alignof(Alternatives)...});

  void destroy_active() noexcept {
    if (active_index_ < kAlternativeCount) {
      destroy_at_index(active_index_, storage_);
      active_index_ = kInvalidIndex;
    }
  }

  static void destroy_at_index(std::size_t target_idx, std::byte* raw_storage) noexcept {
    using DestroyFn = void (*)(std::byte*) noexcept;
    static constexpr DestroyFn kTable[kAlternativeCount] = {
        [](std::byte* ptr) noexcept {
          std::launder(reinterpret_cast<Alternatives*>(ptr))->~Alternatives();
        }...,
    };
    kTable[target_idx](raw_storage);
  }

  static void move_from_index(std::size_t target_idx, std::byte* dst,
                              std::byte* src) noexcept {
    using MoveFn = void (*)(std::byte*, std::byte*) noexcept;
    static constexpr MoveFn kTable[kAlternativeCount] = {
        [](std::byte* d, std::byte* s) noexcept {
          ::new (d) Alternatives(std::move(*std::launder(reinterpret_cast<Alternatives*>(s))));
        }...,
    };
    if (target_idx < kAlternativeCount) {
      kTable[target_idx](dst, src);
    }
  }

  static void copy_from_index(std::size_t target_idx, std::byte* dst,
                              const std::byte* src) noexcept {
    using CopyFn = void (*)(std::byte*, const std::byte*) noexcept;
    static constexpr CopyFn kTable[kAlternativeCount] = {
        [](std::byte* d, const std::byte* s) noexcept {
          ::new (d) Alternatives(*std::launder(reinterpret_cast<const Alternatives*>(s)));
        }...,
    };
    if (target_idx < kAlternativeCount) {
      kTable[target_idx](dst, src);
    }
  }

  template <std::size_t CurrentIndex, typename Visitor>
  static decltype(auto) visit_impl(Variant& self, Visitor&& visitor) noexcept {
    if constexpr (CurrentIndex + 1 == kAlternativeCount) {
      return std::forward<Visitor>(visitor)(
          *std::launder(reinterpret_cast<AlternativeAt<CurrentIndex>*>(self.storage_)));
    } else {
      if (self.active_index_ == CurrentIndex) {
        return std::forward<Visitor>(visitor)(
            *std::launder(reinterpret_cast<AlternativeAt<CurrentIndex>*>(self.storage_)));
      }
      return visit_impl<CurrentIndex + 1>(self, std::forward<Visitor>(visitor));
    }
  }

  template <std::size_t CurrentIndex, typename Visitor>
  static decltype(auto) visit_const_impl(const Variant& self, Visitor&& visitor) noexcept {
    if constexpr (CurrentIndex + 1 == kAlternativeCount) {
      return std::forward<Visitor>(visitor)(
          *std::launder(reinterpret_cast<const AlternativeAt<CurrentIndex>*>(self.storage_)));
    } else {
      if (self.active_index_ == CurrentIndex) {
        return std::forward<Visitor>(visitor)(
            *std::launder(reinterpret_cast<const AlternativeAt<CurrentIndex>*>(self.storage_)));
      }
      return visit_const_impl<CurrentIndex + 1>(self, std::forward<Visitor>(visitor));
    }
  }

  alignas(kStorageAlign) std::byte storage_[kStorageSize]{};
  std::size_t active_index_{kInvalidIndex};
};

}  // namespace gbx::foundation
