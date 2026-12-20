#pragma once

#include <cstddef>

#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/ProcessManagement/Thread.hpp"

namespace gbx::kernel::process {

class Scheduler;

// Priority-Inheriting Mutex preventing priority inversion (critical for shared T-Deck SPI bus
// across ST7789 display, microSD, and SX1262 LoRa, as well as QNX-style IPC servers).
class PriorityInheritanceMutex {
 public:
  static constexpr std::size_t kMaxInheritanceChainDepth = 8;

  constexpr PriorityInheritanceMutex() noexcept = default;
  PriorityInheritanceMutex(const PriorityInheritanceMutex&) = delete;
  PriorityInheritanceMutex& operator=(const PriorityInheritanceMutex&) = delete;

  [[nodiscard]] foundation::Status lock(Thread& caller, Scheduler& scheduler,
                                        foundation::Deadline deadline =
                                            foundation::Deadline::infinite()) noexcept;
  [[nodiscard]] foundation::Status try_lock(Thread& caller) noexcept;
  [[nodiscard]] foundation::Status unlock(Thread& caller, Scheduler& scheduler) noexcept;

  [[nodiscard]] Thread* owner() const noexcept { return owner_; }
  [[nodiscard]] std::size_t waiter_count() const noexcept { return waiters_.size(); }

 private:
  void propagate_priority_boost(Thread& donor, Scheduler& scheduler) noexcept;
  std::uint8_t highest_waiter_priority() const noexcept;

  mutable foundation::InterruptSafeSpinLock guard_{};
  Thread* owner_{nullptr};
  foundation::IntrusiveList<Thread, WaitQueueListTag> waiters_{};
};

}  // namespace gbx::kernel::process
