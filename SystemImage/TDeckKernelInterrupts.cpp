/*
 * Gearbox6 OS — Bare-metal ESP32-S3
 * File:   TDeckKernelInterrupts.cpp
 */

#include "TDeckKernelRuntime.hpp"
#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"
#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaExceptionHandler.hpp"

namespace gbx::system_image
{
namespace
{
namespace isa = kernel::architecture::isa::xtensa;
using Lines = kernel::architecture::realizations::esp32s3::Esp32S3CpuIrqMap;
void KernelInterrupt(std::uint8_t line, void* context) noexcept
{
    auto& rt = static_cast<TDeckKernelRuntime*>(context)->DualCore();
    switch (line)
    {
    case Lines::kCore0SystimerLine:
        (void)rt.HandleTimerCompareIrq(0);
        break;
    case Lines::kCore1SystimerLine:
        (void)rt.HandleTimerCompareIrq(1);
        break;
    case Lines::kCore0IpiLine:
        (void)rt.ServiceIpi(0);
        break;
    case Lines::kCore1IpiLine:
        (void)rt.ServiceIpi(1);
        break;
    case Lines::kCore1ParkLine:
        (void)rt.ServiceIpi(2);
        break;
    default:
        break; // Local software yield is consumed by the IRQ return selector.
    }
}
} // namespace

bool TDeckKernelRuntime::InstallInterrupts() noexcept
{
    auto& exc = isa::XtensaExceptionHandler::Active();
    const auto stacks = m_stacks.Layout();
    isa::gbx_xtensa_isr_top[0] = stacks.core0IsrStackBase + stacks.core0IsrStackBytes - 16U;
    isa::gbx_xtensa_isr_top[1] = stacks.core1IsrStackBase + stacks.core1IsrStackBytes - 16U;
    for (std::uint8_t ch = 0; ch < 3U; ++ch)
        (void)m_socRuntime.AcknowledgeIpi(ch);
    return exc.RegisterInterruptHandler(Lines::kCore0SystimerLine, KernelInterrupt, this, 0)
               .is_ok() &&
           exc.RegisterInterruptHandler(Lines::kCore1SystimerLine, KernelInterrupt, this, 1)
               .is_ok() &&
           exc.RegisterInterruptHandler(Lines::kCore0IpiLine, KernelInterrupt, this, 0).is_ok() &&
           exc.RegisterInterruptHandler(Lines::kCore1IpiLine, KernelInterrupt, this, 1).is_ok() &&
           exc.RegisterInterruptHandler(Lines::kCore1ParkLine, KernelInterrupt, this, 1).is_ok();
}

void TDeckKernelRuntime::IdleCore0(std::uint32_t budgetMs) noexcept
{
#if defined(__XTENSA__)
    const auto saved = isa::gbx_xtensa_disable_irqs();
    const auto budget = m_dualCore.SleepBudgetMs(budgetMs);
    if (budget && m_dualCore.ArmIdle(0U, budget))
    {
        asm volatile("waiti 0" ::: "memory");
    }
    isa::gbx_xtensa_restore_irqs(saved);
#else
    (void)budgetMs;
#endif
}

void TDeckKernelRuntime::EnableLocalInterrupts(std::uint8_t core) noexcept
{
#if defined(__XTENSA__)
    const auto mask = core == 0U ? (1U << Lines::kCore0SystimerLine) |
                                       (1U << Lines::kCore0IpiLine) | (1U << Lines::kLocalYieldLine)
                                 : (1U << Lines::kCore1SystimerLine) |
                                       (1U << Lines::kCore1IpiLine) | (1U << Lines::kCore1ParkLine);
    std::uint32_t saved;
    asm volatile("wsr.intenable %1; rsync; rsil %0, 0; rsync" : "=r"(saved) : "r"(mask) : "memory");
#else
    (void)core;
#endif
}

foundation::Status TDeckKernelRuntime::LaunchCores(const KernelRuntimeConfig& cfg) noexcept
{
    auto st = m_watchdog.ArmCore(0, cfg.watchdogTimeoutMs, cfg.bootNowMs);
    if (!st.is_ok())
        return st;
    if (cfg.launchHardwareCore1)
    {
        st = m_watchdog.ArmCore(1, cfg.watchdogTimeoutMs, cfg.bootNowMs);
        if (!st.is_ok())
            return st;
        std::atomic_thread_fence(std::memory_order_release);
        const bool launched =
            bootloader::esp32s3::SocBringup::BootAppCpuCore1(&gbx_core1_boot_trampoline);
#if !defined(__XTENSA__)
        if (launched)
            (void)m_dualCore.StartCore1Runtime();
#endif
        for (std::uint32_t spins = 0; launched && !m_dualCore.IsCore1Running() && spins < 2000000U;
             ++spins)
            foundation::PlatformSyncHooks::cpu_pause();
        m_core1Booted = launched && m_dualCore.IsCore1Running();
        if (!m_core1Booted)
        {
            m_parkFault.store(true);
            (void)m_watchdog.DisarmCore(1);
            return foundation::StatusCode::TimedOut;
        }
    }
    EnableLocalInterrupts(0);
    m_watchdogsArmed = true;
    m_booted = true;
    return foundation::Status::ok();
}

foundation::Status TDeckKernelRuntime::ParkCore1ForSleep(std::uint32_t maxSpins) noexcept
{
    if (m_parkFault.load() || m_sleeping.exchange(true))
        return foundation::StatusCode::Busy;
#if defined(__XTENSA__)
    if (m_dualCore.IsCore1Running())
    {
        const auto st = m_dualCore.ParkCore1ForFlashOp(maxSpins);
        if (!st.is_ok())
        {
            m_sleeping.store(false);
            return st;
        }
    }
#else
    (void)maxSpins;
#endif
    return foundation::Status::ok();
}

void TDeckKernelRuntime::ResumeCore1AfterSleep(std::uint32_t maxSpins) noexcept
{
    if (!m_sleeping.exchange(false))
        return;
#if defined(__XTENSA__)
    {
        foundation::ScopedInterruptLock guard(m_wdtLock);
        m_watchdog.RebaseAfterSleep(NowMs());
    }
    m_dualCore.ResumeCore1AfterFlashOp();
    if (!m_dualCore.WaitForResume(maxSpins))
        m_parkFault.store(true);
#else
    (void)maxSpins;
#endif
}
} // namespace gbx::system_image
