#pragma once

#include <utility>

namespace gbx::foundation {

class NonCopyable {
 public:
  constexpr NonCopyable() noexcept = default;
  NonCopyable(const NonCopyable&) = delete;
  NonCopyable& operator=(const NonCopyable&) = delete;
  constexpr NonCopyable(NonCopyable&&) noexcept = default;
  constexpr NonCopyable& operator=(NonCopyable&&) noexcept = default;
};

class NonMovable {
 public:
  constexpr NonMovable() noexcept = default;
  NonMovable(const NonMovable&) = delete;
  NonMovable& operator=(const NonMovable&) = delete;
  NonMovable(NonMovable&&) = delete;
  NonMovable& operator=(NonMovable&&) = delete;
};

template <typename Callback>
class ScopeGuard {
 public:
  explicit ScopeGuard(Callback&& callback) noexcept
      : callback_(std::forward<Callback>(callback)), active_(true) {}
  ScopeGuard(const ScopeGuard&) = delete;
  ScopeGuard& operator=(const ScopeGuard&) = delete;
  ScopeGuard(ScopeGuard&& other) noexcept
      : callback_(std::move(other.callback_)), active_(other.active_) {
    other.active_ = false;
  }
  ~ScopeGuard() noexcept {
    if (active_) {
      callback_();
    }
  }
  void dismiss() noexcept { active_ = false; }

 private:
  Callback callback_;
  bool active_;
};

template <typename Callback>
[[nodiscard]] ScopeGuard<Callback> make_scope_guard(Callback&& callback) noexcept {
  return ScopeGuard<Callback>{std::forward<Callback>(callback)};
}

}  // namespace gbx::foundation
