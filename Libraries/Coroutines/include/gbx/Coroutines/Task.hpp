/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Coroutines)
 * Module: GbxCoroutines
 * File:   Task.hpp
 *
 * Allocation-free C++20 coroutine `Task<T>` with symmetric transfer,
 * structured cancellation propagation, and deterministic static frame lifetime.
 */

#pragma once

#include <coroutine>
#include <cstddef>
#include <new>
#include <type_traits>
#include <utility>

#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Logging.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::coroutines {

template <typename ResultType = void>
class Task;

namespace detail {

template <typename PromiseType>
struct SymmetricFinalAwaiter {
  [[nodiscard]] constexpr bool await_ready() const noexcept { return false; }

  [[nodiscard]] std::coroutine_handle<> await_suspend(
      std::coroutine_handle<PromiseType> completed_handle) noexcept {
    const std::coroutine_handle<> next = completed_handle.promise().continuation();
    if (next) {
      return next;
    }
    return std::noop_coroutine();
  }

  constexpr void await_resume() const noexcept {}
};

class TaskPromiseCommon {
 public:
  [[nodiscard]] constexpr std::suspend_always initial_suspend() const noexcept { return {}; }

  [[noreturn]] void unhandled_exception() noexcept {
    GBX_PANIC("Unreachable coroutine unhandled_exception under -fno-exceptions");
  }

  void set_continuation(std::coroutine_handle<> awaiting_caller) noexcept {
    continuation_ = awaiting_caller;
  }

  [[nodiscard]] std::coroutine_handle<> continuation() const noexcept { return continuation_; }

 private:
  std::coroutine_handle<> continuation_{};
};

}  // namespace detail

// Freestanding C++20 stackless Task<ResultType> with deterministic pool allocation,
// zero implicit exceptions, lazy initial suspension, and O(1) stack symmetric transfer.
template <typename ResultType>
class [[nodiscard]] Task {
  static_assert(!std::is_reference_v<ResultType>,
                "Task<T> requires a value type or void; wrap references in pointers");

 public:
  class Promise final : public detail::TaskPromiseCommon,
                        public CoroutinePromiseAllocatorBase<Task<ResultType>> {
   public:
    Promise() noexcept = default;
    ~Promise() noexcept { result_.reset(); }

    [[nodiscard]] Task<ResultType> get_return_object() noexcept {
      return Task<ResultType>{std::coroutine_handle<Promise>::from_promise(*this)};
    }

    [[nodiscard]] detail::SymmetricFinalAwaiter<Promise> final_suspend() const noexcept {
      return {};
    }

    template <typename ValueArg>
    requires(std::is_constructible_v<ResultType, ValueArg&&>)
    void return_value(ValueArg&& produced_value) noexcept {
      result_.emplace(std::forward<ValueArg>(produced_value));
    }

    [[nodiscard]] bool has_result() const noexcept { return result_.has_value(); }
    [[nodiscard]] ResultType& result_lvalue() noexcept { return result_.value(); }
    [[nodiscard]] ResultType&& take_result() noexcept { return std::move(result_).value(); }

   private:
    foundation::Optional<ResultType> result_{};
  };

  using promise_type = Promise;
  using handle_type = std::coroutine_handle<promise_type>;

  constexpr Task() noexcept = default;
  explicit constexpr Task(handle_type coro_handle) noexcept : handle_(coro_handle) {}

  Task(const Task&) = delete;
  Task& operator=(const Task&) = delete;

  Task(Task&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}

  Task& operator=(Task&& other) noexcept {
    if (this != &other) {
      destroy_frame();
      handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
  }

  ~Task() noexcept { destroy_frame(); }

  [[nodiscard]] static Task from_allocation_failure() noexcept { return Task{}; }

  [[nodiscard]] constexpr bool is_valid() const noexcept { return static_cast<bool>(handle_); }
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return is_valid(); }

  [[nodiscard]] bool is_done() const noexcept { return !handle_ || handle_.done(); }

  void resume_step() noexcept {
    if (handle_ && !handle_.done()) {
      handle_.resume();
    }
  }

  [[nodiscard]] handle_type release_handle() noexcept {
    return std::exchange(handle_, nullptr);
  }

  struct LvalueAwaiter {
    handle_type coro_handle{};

    [[nodiscard]] bool await_ready() const noexcept {
      return !coro_handle || coro_handle.done();
    }

    [[nodiscard]] std::coroutine_handle<> await_suspend(
        std::coroutine_handle<> awaiting_caller) noexcept {
      coro_handle.promise().set_continuation(awaiting_caller);
      return coro_handle;
    }

    [[nodiscard]] ResultType& await_resume() const noexcept {
      GBX_ASSERT(static_cast<bool>(coro_handle), "Awaited invalid Task (frame pool exhausted)");
      GBX_ASSERT(coro_handle.promise().has_result(), "Completed Task missing return value");
      return coro_handle.promise().result_lvalue();
    }
  };

  struct RvalueAwaiter {
    handle_type coro_handle{};

    [[nodiscard]] bool await_ready() const noexcept {
      return !coro_handle || coro_handle.done();
    }

    [[nodiscard]] std::coroutine_handle<> await_suspend(
        std::coroutine_handle<> awaiting_caller) noexcept {
      coro_handle.promise().set_continuation(awaiting_caller);
      return coro_handle;
    }

    [[nodiscard]] ResultType await_resume() noexcept {
      GBX_ASSERT(static_cast<bool>(coro_handle), "Awaited invalid Task (frame pool exhausted)");
      GBX_ASSERT(coro_handle.promise().has_result(), "Completed Task missing return value");
      return coro_handle.promise().take_result();
    }
  };

  [[nodiscard]] LvalueAwaiter operator co_await() & noexcept { return LvalueAwaiter{handle_}; }
  [[nodiscard]] RvalueAwaiter operator co_await() && noexcept { return RvalueAwaiter{handle_}; }

 private:
  void destroy_frame() noexcept {
    if (handle_) {
      handle_.destroy();
      handle_ = nullptr;
    }
  }

  handle_type handle_{};
};

// Specialization for Task<void>.
template <>
class [[nodiscard]] Task<void> {
 public:
  class Promise final : public detail::TaskPromiseCommon,
                        public CoroutinePromiseAllocatorBase<Task<void>> {
   public:
    Promise() noexcept = default;

    [[nodiscard]] Task<void> get_return_object() noexcept {
      return Task<void>{std::coroutine_handle<Promise>::from_promise(*this)};
    }

    [[nodiscard]] detail::SymmetricFinalAwaiter<Promise> final_suspend() const noexcept {
      return {};
    }

    constexpr void return_void() const noexcept {}
  };

  using promise_type = Promise;
  using handle_type = std::coroutine_handle<promise_type>;

  constexpr Task() noexcept = default;
  explicit constexpr Task(handle_type coro_handle) noexcept : handle_(coro_handle) {}

  Task(const Task&) = delete;
  Task& operator=(const Task&) = delete;

  Task(Task&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}

  Task& operator=(Task&& other) noexcept {
    if (this != &other) {
      destroy_frame();
      handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
  }

  ~Task() noexcept { destroy_frame(); }

  [[nodiscard]] static Task from_allocation_failure() noexcept { return Task{}; }

  [[nodiscard]] constexpr bool is_valid() const noexcept { return static_cast<bool>(handle_); }
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return is_valid(); }

  [[nodiscard]] bool is_done() const noexcept { return !handle_ || handle_.done(); }

  void resume_step() noexcept {
    if (handle_ && !handle_.done()) {
      handle_.resume();
    }
  }

  [[nodiscard]] handle_type release_handle() noexcept {
    return std::exchange(handle_, nullptr);
  }

  struct Awaiter {
    handle_type coro_handle{};

    [[nodiscard]] bool await_ready() const noexcept {
      return !coro_handle || coro_handle.done();
    }

    [[nodiscard]] std::coroutine_handle<> await_suspend(
        std::coroutine_handle<> awaiting_caller) noexcept {
      coro_handle.promise().set_continuation(awaiting_caller);
      return coro_handle;
    }

    void await_resume() const noexcept {
      GBX_ASSERT(static_cast<bool>(coro_handle), "Awaited invalid Task<void> (frame pool OOM)");
    }
  };

  [[nodiscard]] Awaiter operator co_await() const noexcept { return Awaiter{handle_}; }

 private:
  void destroy_frame() noexcept {
    if (handle_) {
      handle_.destroy();
      handle_ = nullptr;
    }
  }

  handle_type handle_{};
};

// Self-destroying top-level actor / background daemon coroutine backed by CoroutineFramePool.
// Can either start eagerly on creation or be spawned onto an IAsyncExecutor via DetachedTask::spawn.
class DetachedTask {
 public:
  class Promise final : public CoroutinePromiseAllocatorBase<DetachedTask> {
   public:
    [[nodiscard]] DetachedTask get_return_object() noexcept { return DetachedTask{true}; }
    [[nodiscard]] constexpr std::suspend_never initial_suspend() const noexcept { return {}; }
    [[nodiscard]] constexpr std::suspend_never final_suspend() const noexcept { return {}; }
    constexpr void return_void() const noexcept {}

    [[noreturn]] void unhandled_exception() noexcept {
      GBX_PANIC("Unreachable DetachedTask unhandled_exception under -fno-exceptions");
    }
  };

  using promise_type = Promise;

  constexpr DetachedTask() noexcept = default;
  explicit constexpr DetachedTask(bool started_ok) noexcept : started_(started_ok) {}

  [[nodiscard]] static constexpr DetachedTask from_allocation_failure() noexcept {
    return DetachedTask{false};
  }

  [[nodiscard]] constexpr bool is_started() const noexcept { return started_; }
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return started_; }

  // Spawns a lazy Task<void> onto `target_executor` as a self-cleaning DetachedTask.
  [[nodiscard]] static foundation::Status spawn(IAsyncExecutor& target_executor,
                                                Task<void> root_task) noexcept {
    if (!root_task.is_valid()) {
      return foundation::StatusCode::OutOfMemory;
    }
    ScopedCoroutineFrameAllocator pool_guard(target_executor.frame_allocator());
    const DetachedTask wrapper = run_detached_on_executor(target_executor, std::move(root_task));
    if (!wrapper.is_started()) {
      return foundation::StatusCode::OutOfMemory;
    }
    return foundation::Status::ok();
  }

 private:
  static DetachedTask run_detached_on_executor(IAsyncExecutor& target_executor,
                                               Task<void> inner_task) noexcept {
    co_await target_executor.schedule();
    co_await std::move(inner_task);
  }

  bool started_{false};
};

}  // namespace gbx::coroutines
