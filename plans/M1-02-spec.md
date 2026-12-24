# M1-02 — Asymmetric Preemptive Tickless Scheduler & C++20 Coroutines

## Scope
Deterministic, zero-heap task scheduling and cooperative coroutine synchronization primitives
for World0 and World1:

- **Coroutines Primitives (`Libraries/Coroutines/`):**
  - `CancellationToken.hpp` — cooperative atomic cancellation token with bounded parent-child
    link tree, cycle detection, and non-recursive iterative propagation.
  - `ActorMailbox.hpp` — bounded fixed-capacity spin-guarded mailbox queue supporting
    move-only non-default-constructible messages, close draining, drop counters, and high-water
    mark telemetry.
- **Kernel Process Scheduling (`Kernel/ProcessManagement/`):**
  - `RunQueue.{hpp,cpp}` — `O(1)` 32-level priority bitmap run queue backed by fixed-size
    intrusive index lists with per-core affinity validation (`GBX_CORE_0_REALTIME`,
    `GBX_CORE_1_GENERAL`, `GBX_CORE_ANY`).
  - `TicklessTimerQueue.{hpp,cpp}` — monotonic sorted-array tickless timer queue supporting
    one-shot and periodic timers, wake-from-sleep filtering, exact overrun tracking, and bounded
    output batching without silent drops.
  - `PriorityInheritanceLock.{hpp,cpp}` — deterministic priority-inheriting lock manager with
    transitive boost propagation, multi-lock exact priority restoration, cycle deadlock detection,
    and bounded chain depth (`kMaxInheritanceDepth = 8`).
  - `DualCoreScheduler.{hpp,cpp}` — asymmetric dual-core preemptive tickless scheduler composing
    two `RunQueue` instances (Core 0 realtime / Core 1 general & apps) and one `TicklessTimerQueue`
    with yield, sleep-until, slice accounting, preemption, suspend/resume, and idle tickless delta.

## Static Memory Budgets (Zero Dynamic Heap)
- `CancellationToken`: `<= 96` bytes per token (`kMaxChildren = 8`, `kMaxLinkDepth = 8`).
- `ActorMailbox<T, N>`: `N * sizeof(T)` aligned inline storage + spinlock & telemetry counters.
- `RunQueue`: `kPriorityLevels = 32`, `kMaxQueueNodes = 64` (intrusive `uint16_t` index links).
- `TicklessTimerQueue`: `kMaxTimers = 64` fixed sorted entry array.
- `PriorityInheritanceLock`: `kMaxLocks = 16`, `kMaxTasks = 64`, `kMaxInheritanceDepth = 8`.
- `DualCoreScheduler`: `kMaxCores = 2`, `kMaxTasks = 64`, default slice `10 ms`.

## Style & Modularity Constraints
- Every `.hpp`/`.cpp` file `<= 320` lines (`Tests/TestKernelScheduler.cpp` `<= 420` lines);
  every function/method body `<= 75` lines.
- Allman 4-space `.clang-format`, `PascalCase` types/methods, `m_camelCase` members,
  `kPascalCase` constants, `[[nodiscard]]` on all `Status`/`Expected`/query methods.
- Freestanding C++20 (`-fno-exceptions -fno-rtti`); zero host-only std headers; zero `*And*`
  identifiers; zero OS/app domain concepts in Layer 1.

## Verification
- `clang-format -i -style=file` on all created headers and sources.
- Standalone `g++ -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -Wpedantic -Wshadow
  -fsanitize=address,undefined` build & run of `Tests/TestKernelScheduler.cpp`.
- `python3 scripts/check_invariants.py --strict` and `python3 scripts/lint_embedded.py --strict`
  exit `0` with zero issues.
