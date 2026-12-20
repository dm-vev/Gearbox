#include "gbx/Foundation/Logging.hpp"
#include "gbx/Foundation/Synchronization.hpp"

#include <atomic>
#include <cstdint>

#if defined(GEARBOX_TARGET_HOST) || (!defined(__XTENSA__) && !defined(GEARBOX_TARGET_ESP32S3))
#include <cstdio>
#include <cstdlib>
#endif

namespace gbx::foundation {

namespace {

std::atomic<PanicHandlerFn> g_panic_handler{nullptr};

#if !defined(__XTENSA__)
thread_local std::uint32_t g_host_irq_depth = 0U;
#endif

}  // namespace

void register_panic_handler(PanicHandlerFn handler) noexcept {
  g_panic_handler.store(handler, std::memory_order_release);
}

[[noreturn]] void trigger_panic(const char* file, std::uint32_t line, const char* expr,
                                const char* message) noexcept {
  const PanicHandlerFn handler = g_panic_handler.load(std::memory_order_acquire);
  if (handler != nullptr) {
    handler(file, line, expr, message);
  }
#if defined(GEARBOX_TARGET_HOST) || (!defined(__XTENSA__) && !defined(GEARBOX_TARGET_ESP32S3))
  std::fprintf(stderr, "[GBX PANIC] %s:%u (%s): %s\n", (file != nullptr) ? file : "<unknown>",
               static_cast<unsigned>(line), (expr != nullptr) ? expr : "",
               (message != nullptr) ? message : "");
  std::fflush(stderr);
  std::abort();
#else
  for (;;) {
    PlatformSyncHooks::cpu_pause();
  }
#endif
}

PlatformSyncHooks::SavedInterruptState PlatformSyncHooks::disable_local_interrupts() noexcept {
#if defined(__XTENSA__)
  std::uint32_t previous_ps = 0U;
  __asm__ volatile("rsil %0, 15" : "=a"(previous_ps) : : "memory");
  return previous_ps;
#else
  const std::uint32_t previous_depth = g_host_irq_depth;
  ++g_host_irq_depth;
  std::atomic_signal_fence(std::memory_order_acquire);
  return previous_depth;
#endif
}

void PlatformSyncHooks::restore_local_interrupts(SavedInterruptState state) noexcept {
#if defined(__XTENSA__)
  __asm__ volatile("wsr.ps %0; rsync" : : "a"(state) : "memory");
#else
  std::atomic_signal_fence(std::memory_order_release);
  g_host_irq_depth = state;
#endif
}

void PlatformSyncHooks::cpu_pause() noexcept {
#if defined(__x86_64__) || defined(__i386__)
  __builtin_ia32_pause();
#elif defined(__aarch64__) || defined(__arm__)
  __asm__ volatile("yield" ::: "memory");
#elif defined(__XTENSA__)
  __asm__ volatile("nop" ::: "memory");
#else
  std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
}

}  // namespace gbx::foundation
