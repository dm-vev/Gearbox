/*
 * Gearbox6 OS — Bare-metal ESP32-S3
 * File:   TDeckTaskPort.cpp
 */

#include "TDeckTaskPort.hpp"
#include "TDeckKernelRuntime.hpp"
#include "TDeckWifiBlobHooks.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"
#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaExceptionHandler.hpp"
#include <cstring>
#include <new>
namespace gbx::system_image
{
namespace
{
namespace isa = kernel::architecture::isa::xtensa;
namespace hw = hardware::realizations;
using Scheduler = kernel::process::DualCoreScheduler;
using Frame = GbxXtensaIsaRegisters;
using Runtime = kernel::process::DualCoreRuntime;
constexpr std::size_t kSlots = hw::Esp32S3WifiOsiExtended::kMaxRadioTasks;
constexpr std::uint32_t kStackBytes = 4096U;
static_assert(kSlots * kStackBytes == 16U * 1024U, "Worker stacks must match esp32s3_kernel.ld");
constexpr std::uint32_t kCanary = 0x5A3C96E1U;
constexpr auto kNone = Scheduler::kInvalidTask;
struct Worker
{
    Frame* frame{};
    hw::WifiOsiTaskEntry entry{};
    void* argument{};
    std::uint32_t* guard{};
    std::uint16_t id{kNone};
};
std::array<Worker, kSlots> g_workers{};
Worker* g_current{};
Frame* g_foreground{};
#if defined(__XTENSA__)
extern "C" std::uint8_t _worker_stack_bottom[];
#endif

Runtime& Tasks(void* ctx) noexcept
{
    return static_cast<TDeckKernelRuntime*>(ctx)->DualCore();
}

std::uint32_t Current(void* ctx) noexcept
{
    if (CurrentCpu(nullptr) == 1U)
        return static_cast<TDeckKernelRuntime*>(ctx)->Core1WifiTaskId();
    return g_current ? static_cast<std::uint32_t>(g_current - g_workers.data()) : kSlots;
}

bool InInterrupt() noexcept
{
    return isa::XtensaExceptionHandler::Active().IrqNestingDepth(
               static_cast<std::uint8_t>(CurrentCpu(nullptr))) != 0;
}

Frame* Select(Frame* outgoing, std::uint8_t core, void* ctx) noexcept
{
    if (core != 0U)
        return outgoing;
    if (g_current)
    {
        if (*g_current->guard != kCanary)
            __builtin_trap();
        if (g_current->id != kNone)
            g_current->frame = outgoing;
    }
    else
        g_foreground = outgoing;
    const auto id = Tasks(ctx).CurrentTask(0U);
    g_current = nullptr;
    for (auto& worker : g_workers)
    {
        if (id != kNone && id == worker.id)
        {
            g_current = &worker;
            return worker.frame;
        }
    }
    return g_foreground;
}

#if defined(__XTENSA__)
[[noreturn]] void Run(void* arg) noexcept
{
    auto& worker = *static_cast<Worker*>(arg);
    worker.entry(worker.argument);
    hw::GetWifiOsiFuncsV9()->taskDelete(nullptr);
    for (;;)
        asm volatile("waiti 0" ::: "memory");
}
#endif

bool Start(void* ctx, std::uint32_t index, hw::WifiOsiTaskEntry entry, void* arg,
           std::uint32_t bytes, std::uint32_t priority) noexcept
{
#if defined(__XTENSA__)
    // The first radio worker (ppTask) requires the dedicated Core 1 stack.
    if (index == 0 && !InInterrupt() && Tasks(ctx).IsCore1Running())
    {
        static_cast<TDeckKernelRuntime*>(ctx)->LaunchCore1WifiTask(entry, arg, index);
        return true;
    }
#endif
    if (index >= kSlots || priority >= 25U || !bytes || bytes > kStackBytes || InInterrupt() ||
        CurrentCpu(nullptr) != 0)
        return false;
#if defined(__XTENSA__)
    auto& worker = g_workers[index];
    auto* base = _worker_stack_bottom + index * kStackBytes;
    auto* top = base + kStackBytes - 16U;
    auto* saved = top - 256U;
    std::memset(saved, 0, 256U);
    auto* frame = new (saved) Frame{};
    frame->pc = reinterpret_cast<std::uintptr_t>(&isa::gbx_xtensa_task_entry);
    frame->ps = GBX_XTENSA_PS_WOE_BIT | GBX_XTENSA_PS_UM_BIT;
    frame->a[1] = reinterpret_cast<std::uintptr_t>(top);
    frame->a[2] = reinterpret_cast<std::uintptr_t>(&worker);
    frame->a[3] = reinterpret_cast<std::uintptr_t>(&Run);
    // CPENABLE is saved directly after THREADPTR and the MAC16 state.
    saved[128] = 1U;
    auto task = Tasks(ctx).StartTask(0U, static_cast<std::uint8_t>(priority));
    if (!task.has_value())
        return false;
    worker = {frame, entry, arg, new (base) std::uint32_t(kCanary), *task};
    isa::gbx_xtensa_context_switch();
    return true;
#else
    (void)ctx;
    (void)entry;
    (void)arg;
    return false;
#endif
}

bool Stop(void* ctx, std::uint32_t index) noexcept
{
    if (index >= kSlots || InInterrupt() || !Tasks(ctx).EndTask(g_workers[index].id).is_ok())
        return false;
    g_workers[index].id = kNone;
    isa::gbx_xtensa_context_switch();
    return true;
}

void Delay(void* ctx, std::uint32_t ticks) noexcept
{
    if (InInterrupt())
        return;
    if (CurrentCpu(nullptr) == 1U)
    {
        do
        {
            (void)wifi_hooks::YieldWaitTickHook(&wifi_hooks::g_wifiSchedCtx, ticks);
        } while (ticks && --ticks);
        return;
    }
    if (!g_current)
    {
        if (ticks)
            static_cast<TDeckKernelRuntime*>(ctx)->IdleCore0(ticks);
        else
            isa::gbx_xtensa_context_switch();
        return;
    }
    const auto ps = isa::gbx_xtensa_disable_irqs();
    if (Tasks(ctx).DelayCurrent(0, ticks).is_ok())
        isa::gbx_xtensa_context_switch();
    isa::gbx_xtensa_restore_irqs(ps);
}

bool YieldForeground(void* ctx, std::uint32_t) noexcept
{
    if (!InInterrupt() && (CurrentCpu(nullptr) == 1U || !g_current) &&
        wifi_hooks::g_wifiSchedCtx.osi)
        return wifi_hooks::YieldWaitTickHook(&wifi_hooks::g_wifiSchedCtx, 1U);
    if (g_current || InInterrupt() || CurrentCpu(nullptr) != 0U)
        return false;
#if defined(__XTENSA__)
    std::uint32_t ps;
    asm volatile("rsr.ps %0" : "=a"(ps));
    if (ps & (GBX_XTENSA_PS_INTLEVEL_MASK | GBX_XTENSA_PS_EXCM_BIT))
        return false;
#endif
    static_cast<TDeckKernelRuntime*>(ctx)->IdleCore0(1U);
    return true;
}

bool Wait(void* ctx, std::uint32_t key, std::uint32_t ticks) noexcept
{
    if (CurrentCpu(nullptr) != 0U || !g_current)
        return false;
    const auto now = static_cast<TDeckKernelRuntime*>(ctx)->SocRuntime().ReadSystimerNanoseconds();
    const auto deadline =
        ticks == UINT32_MAX
            ? foundation::Deadline::infinite()
            : foundation::Deadline::after(foundation::MonotonicTime{now},
                                          foundation::Duration::from_milliseconds(ticks));
    const auto st = Tasks(ctx).Wait(0, key, GBX_THREAD_BLOCKED_WAITSET, deadline);
    if (st.is_ok())
        isa::gbx_xtensa_context_switch();
    return st.is_ok();
}
bool Signal(void* ctx, std::uint32_t key) noexcept
{
    return (Tasks(ctx).Signal(key) & 1U) != 0;
}
} // namespace
std::uint32_t CurrentCpu(void*) noexcept
{
    return isa::gbx_xtensa_core_id();
}

hardware::realizations::WifiOsiSchedulerHooks MakeWorkerHooks(TDeckKernelRuntime& rt) noexcept
{
    isa::XtensaExceptionHandler::Active().SetIrqReturn(Select, &rt);
    return {Current, YieldForeground, &rt,         Start,
            Stop,    Delay,           InInterrupt, isa::gbx_xtensa_context_switch,
            Wait,    Signal};
}
} // namespace gbx::system_image
