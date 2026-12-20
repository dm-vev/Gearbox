#pragma once

#include <atomic>
#include <cstdint>
#include <utility>

namespace gbx::foundation {

// Intrusive atomic reference count base (Zircon fbl::RefCounted equivalent, zero control-block heap).
template <typename Derived>
class ReferenceCounted {
 public:
  constexpr ReferenceCounted() noexcept = default;
  ReferenceCounted(const ReferenceCounted&) = delete;
  ReferenceCounted& operator=(const ReferenceCounted&) = delete;

  void add_reference() const noexcept {
    ref_count_.fetch_add(1U, std::memory_order_relaxed);
  }

  [[nodiscard]] bool release_reference() const noexcept {
    if (ref_count_.fetch_sub(1U, std::memory_order_acq_rel) == 1U) {
      return true;
    }
    return false;
  }

  [[nodiscard]] std::uint32_t reference_count() const noexcept {
    return ref_count_.load(std::memory_order_acquire);
  }

 protected:
  ~ReferenceCounted() noexcept = default;

 private:
  mutable std::atomic<std::uint32_t> ref_count_{1};
};

template <typename T>
struct DefaultDeleter {
  static void destroy(T* ptr) noexcept { ptr->destroy_self(); }
};

template <typename T, typename Deleter = DefaultDeleter<T>>
class ReferencePointer {
 public:
  constexpr ReferencePointer() noexcept = default;
  constexpr ReferencePointer(std::nullptr_t) noexcept {}

  // Adopts an already-referenced object (ref_count == 1 from creation).
  [[nodiscard]] static ReferencePointer adopt(T* raw) noexcept {
    ReferencePointer p;
    p.ptr_ = raw;
    return p;
  }

  // Retains a borrowed raw pointer by incrementing its reference count.
  [[nodiscard]] static ReferencePointer retain(T* raw) noexcept {
    if (raw != nullptr) {
      raw->add_reference();
    }
    return adopt(raw);
  }

  ReferencePointer(const ReferencePointer& other) noexcept : ptr_(other.ptr_) {
    if (ptr_ != nullptr) {
      ptr_->add_reference();
    }
  }

  ReferencePointer(ReferencePointer&& other) noexcept : ptr_(other.ptr_) {
    other.ptr_ = nullptr;
  }

  template <typename U>
  ReferencePointer(ReferencePointer<U, Deleter>&& other) noexcept
      requires(std::is_convertible_v<U*, T*>)
      : ptr_(other.leak_raw()) {}

  ~ReferencePointer() noexcept { reset(); }

  ReferencePointer& operator=(const ReferencePointer& other) noexcept {
    if (this != &other) {
      reset();
      ptr_ = other.ptr_;
      if (ptr_ != nullptr) {
        ptr_->add_reference();
      }
    }
    return *this;
  }

  ReferencePointer& operator=(ReferencePointer&& other) noexcept {
    if (this != &other) {
      reset();
      ptr_ = other.ptr_;
      other.ptr_ = nullptr;
    }
    return *this;
  }

  void reset() noexcept {
    if (ptr_ != nullptr) {
      T* old = ptr_;
      ptr_ = nullptr;
      if (old->release_reference()) {
        Deleter::destroy(old);
      }
    }
  }

  [[nodiscard]] T* leak_raw() noexcept {
    T* out = ptr_;
    ptr_ = nullptr;
    return out;
  }

  [[nodiscard]] T* get() const noexcept { return ptr_; }
  [[nodiscard]] T& operator*() const noexcept { return *ptr_; }
  [[nodiscard]] T* operator->() const noexcept { return ptr_; }
  [[nodiscard]] explicit operator bool() const noexcept { return ptr_ != nullptr; }
  [[nodiscard]] bool operator==(const ReferencePointer& other) const noexcept {
    return ptr_ == other.ptr_;
  }

 private:
  T* ptr_{nullptr};
};

}  // namespace gbx::foundation
