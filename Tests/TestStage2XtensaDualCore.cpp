// Gearbox6 OS — TestStage2XtensaDualCore.cpp
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Kernel/Abi/Core/CrashReport.h"
#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaExceptionHandler.hpp"
#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaInterruptRouter.hpp"
#include "gbx/Kernel/Architecture/Realizations/EspressifEsp32S3/Esp32S3InterruptTimerRuntime.hpp"
#include "gbx/Kernel/Core/DualCoreWatchdog.hpp"
#include "gbx/Kernel/Core/MinidumpWriter.hpp"
#include "gbx/Kernel/Messaging/IpcDispatcher.hpp"
#include "gbx/Kernel/ProcessManagement/DualCoreRuntime.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>
namespace
{
using namespace gbx::foundation;
using namespace gbx::kernel::architecture::isa::xtensa;
using namespace gbx::kernel::architecture::realizations::esp32s3;
using namespace gbx::kernel::core;
using namespace gbx::kernel::messaging;
using namespace gbx::kernel::process;

int g_failures = 0;

void CheckTrue(bool cond, const char* expr, int line) noexcept
{
    if (!cond)
    {
        (void)std::fprintf(stderr, "FAIL TestStage2XtensaDualCore:%d: %s\n", line, expr);
        ++g_failures;
    }
}

#define CHECK(expr) CheckTrue(static_cast<bool>(expr), #expr, __LINE__)

class MockRegBus final : public IInterruptRouterRegisterBus
{
public:
    struct Entry
    {
        std::uint32_t addr{0U};
        std::uint32_t value{0U};
    };
    [[nodiscard]] std::uint32_t ReadU32(std::uint32_t address) const noexcept override
    {
        for (std::size_t i = 0U; i < m_count; ++i)
        {
            if (m_entries[i].addr == address)
            {
                return m_entries[i].value;
            }
        }
        return 0U;
    }
    void WriteU32(std::uint32_t address, std::uint32_t value) noexcept override
    {
        ++m_writeCount;
        for (std::size_t i = 0U; i < m_count; ++i)
        {
            if (m_entries[i].addr == address)
            {
                m_entries[i].value = value;
                return;
            }
        }
        if (m_count < m_entries.size())
        {
            m_entries[m_count++] = Entry{address, value};
        }
    }
    std::array<Entry, 64> m_entries{};
    std::size_t m_count{0U};
    std::uint32_t m_writeCount{0U};
};

void TestXtensaExceptionHandler() noexcept
{
    XtensaExceptionHandler& handler = XtensaExceptionHandler::Active();
    handler.Reset();
    CHECK(handler.InstallVectorTable(0x40378100U).code() == StatusCode::InvalidArgument);
    CHECK(handler.InstallVectorTable(0x40378400U).is_ok() &&
          handler.InstalledVecbase() == 0x40378400U);
    CHECK(XtensaExceptionHandler::ClassifyExceptionCause(GBX_XTENSA_EXCCAUSE_LOAD_PROHIBITED) ==
          GBX_FAULT_MEMORY_PROTECTION_VIOLATION);
    CHECK(XtensaExceptionHandler::ClassifyExceptionCause(GBX_XTENSA_EXCCAUSE_ILLEGAL_INSTRUCTION) ==
          GBX_FAULT_ILLEGAL_INSTRUCTION);
    CHECK(XtensaExceptionHandler::ClassifyExceptionCause(
              GBX_XTENSA_EXCCAUSE_INTEGER_DIVIDE_BY_ZERO) == GBX_FAULT_ARITHMETIC_ERROR);
    CHECK(XtensaExceptionHandler::ClassifyExceptionCause(
              GBX_XTENSA_EXCCAUSE_LOAD_STORE_ALIGNMENT) == GBX_FAULT_UNALIGNED_ACCESS);
    std::uint8_t cpId = 0xFFU;
    CHECK(XtensaExceptionHandler::IsCoprocessorDisabledCause(
              GBX_XTENSA_EXCCAUSE_COPROCESSOR_3_DISABLED, cpId) &&
          cpId == 3U);
    XtensaCpuFrame frame{};
    CHECK(XtensaExceptionHandler::VerifyStackCanary(frame));
    frame.stack_canary_value = 0U;
    CHECK(!XtensaExceptionHandler::VerifyStackCanary(frame));
    struct IrqState
    {
        std::uint32_t hits{0U};
        std::uint8_t lastLine{0xFFU};
        GbxFaultReason lastExc{GBX_FAULT_UNKNOWN};
    } state{};
    auto irqFn = [](std::uint8_t line, void* ctx) noexcept
    {
        auto* s = static_cast<IrqState*>(ctx);
        ++s->hits;
        s->lastLine = line;
    };
    auto excFn = [](const GbxXtensaIsaRegisters&, GbxFaultReason reason, std::uint8_t,
                    void* ctx) noexcept { static_cast<IrqState*>(ctx)->lastExc = reason; };
    CHECK(handler.RegisterInterruptHandler(32U, irqFn, &state).code() ==
          StatusCode::InvalidArgument);
    CHECK(handler.RegisterInterruptHandler(3U, irqFn, &state).is_ok() &&
          handler.RegisterInterruptHandler(7U, irqFn, &state).is_ok() &&
          handler.SetInterruptLevelMask(2U, 1U << 7U).is_ok() &&
          handler.SetInterruptLevelMask(0U, 1U).code() == StatusCode::InvalidArgument);
    handler.RegisterExceptionCallback(excFn, &state);
    handler.DispatchInterruptMask((1U << 3U) | (1U << 7U), 0U);
    CHECK(state.hits == 2U && state.lastLine == 7U && handler.IsrDispatchCount(0U) == 2U &&
          handler.IrqNestingDepth(0U) == 0U);
    GbxXtensaIsaRegisters regs{};
    regs.exccause = GBX_XTENSA_EXCCAUSE_STORE_PROHIBITED;
    handler.DispatchException(regs, 1U);
    CHECK(state.lastExc == GBX_FAULT_MEMORY_PROTECTION_VIOLATION &&
          handler.ExceptionCount(1U) == 1U);
    handler.Reset();
}

void TestEsp32S3InterruptTimerRuntime() noexcept
{
    MockRegBus bus{};
    Esp32S3InterruptTimerRuntime soc{};
    soc.SetRegisterBus(&bus);
    CHECK(soc.RouteKernelInterrupts().is_ok());
    const std::uint32_t sysConf = bus.ReadU32(soc_regs::kSystimerConfReg);
    CHECK((sysConf & soc_regs::kSystimerTarget0WorkEnBit) != 0U &&
          (sysConf & soc_regs::kSystimerTarget1WorkEnBit) != 0U);
    auto r0 = soc.Router().QueryRoute(GBX_ESP32S3_INTR_SOURCE_SYSTIMER_TARGET0, 0U);
    auto r1 = soc.Router().QueryRoute(GBX_ESP32S3_INTR_SOURCE_SYSTIMER_TARGET1, 1U);
    CHECK(r0.enabled && r0.cpuIntLine == Esp32S3CpuIrqMap::kCore0SystimerLine && r1.enabled &&
          r1.cpuIntLine == Esp32S3CpuIrqMap::kCore1SystimerLine);
    CHECK(soc.ProgramSystimerCompare(0U, 1000000ULL).is_ok() &&
          soc.ProgramSystimerCompare(1U, 2000000ULL).is_ok() &&
          soc.ProgramSystimerCompare(2U, 1000ULL).code() == StatusCode::InvalidArgument);
    soc.ClearSystimerInterrupt(0U);
    soc.ClearSystimerInterrupt(1U);
    CHECK(soc.RaiseIpi(1U).is_ok() && soc.Router().IsIpiPending(1U) &&
          soc.AcknowledgeIpi(1U).is_ok() && !soc.Router().IsIpiPending(1U));
    CHECK(soc.ConfigureTimerWatchdog(0U, 5000U).is_ok());
    const std::uint32_t wdt0 = bus.ReadU32(soc_regs::kTimg0Base + soc_regs::kTimgWdtConfig0Offset);
    CHECK((wdt0 & soc_regs::kTimgWdtEnableBit) != 0U && bus.ReadU32(0x6001F050U) == 10000U);
    CHECK(soc.ConfigureTimerWatchdog(0U, UINT32_MAX).code() == StatusCode::InvalidArgument);
    CHECK(soc.Router().QueryRoute(81U, 1U).cpuIntLine == 5U);
    for (std::uint8_t i = 0; i < 4U; ++i)
    {
        CHECK(soc.RaiseIpi(i).is_ok() && bus.ReadU32(0x600C0030U + 4U * i) == 1U);
        CHECK(soc.AcknowledgeIpi(i).is_ok() && bus.ReadU32(0x600C0030U + 4U * i) == 0U);
    }
    CHECK(soc.ProgramSystimerCompare(0U, UINT64_MAX).is_ok());
    CHECK((bus.ReadU32(soc_regs::kSystimerIntEnaReg) & 3U) == 2U);
    CHECK(soc.ConfigureTimerWatchdog(1U, 5000U).is_ok() && soc.FeedTimerWatchdog(0U).is_ok() &&
          soc.FeedTimerWatchdog(1U).is_ok() && soc.DisableTimerWatchdog(1U).is_ok() &&
          bus.m_writeCount > 15U);
}

struct RuntimeHarness
{
    std::uint64_t nowNs{0U};
    std::uint64_t lastCompareCore0{0U};
    std::uint64_t lastCompareCore1{0U};
    std::uint32_t clearedCore0{0U};
    std::uint32_t clearedCore1{0U};
    std::uint32_t ipiRaised{0U};
    std::uint32_t ipiAcked{0U};
    std::uint32_t steppedTasks{0U};
    DualCoreHardwareHooks MakeHooks() noexcept
    {
        DualCoreHardwareHooks hooks{};
        hooks.context = this;
        hooks.getNowNs = [](void* ctx) noexcept
        { return static_cast<RuntimeHarness*>(ctx)->nowNs; };
        hooks.programTimerCompare =
            [](std::uint8_t core, std::uint64_t deadline, void* ctx) noexcept
        {
            auto* s = static_cast<RuntimeHarness*>(ctx);
            ((core == 0U) ? s->lastCompareCore0 : s->lastCompareCore1) = deadline;
        };
        hooks.clearTimerIrq = [](std::uint8_t core, void* ctx) noexcept
        {
            auto* s = static_cast<RuntimeHarness*>(ctx);
            ++((core == 0U) ? s->clearedCore0 : s->clearedCore1);
        };
        hooks.raiseIpi = [](std::uint8_t, void* ctx) noexcept
        { ++static_cast<RuntimeHarness*>(ctx)->ipiRaised; };
        hooks.ackIpi = [](std::uint8_t, void* ctx) noexcept
        { ++static_cast<RuntimeHarness*>(ctx)->ipiAcked; };
        hooks.stepTask = [](std::uint16_t, MonotonicTime, void* ctx) noexcept
        { ++static_cast<RuntimeHarness*>(ctx)->steppedTasks; };
        hooks.enterParkLoop =
            [](volatile std::uint32_t* parkFlag, volatile std::uint32_t* ackFlag, void*) noexcept
        {
            *ackFlag = 1U;
            *parkFlag = 0U;
        };
        return hooks;
    }
};

void TestDualCoreRuntimeParking() noexcept
{
    RuntimeHarness h{};
    DualCoreScheduler sched{};
    DualCoreRuntime runtime(sched, h.MakeHooks());
    static DualCoreStackPool stackPool{};
    runtime.SetStackLayout(stackPool.Layout());
    CHECK(runtime.StackLayout().TotalBytes() == kTotalInternalStackBudgetBytes &&
          runtime.Initialize().is_ok() && h.lastCompareCore0 > 0U && h.lastCompareCore1 > 0U);
    const auto t0 = sched.CreateTask(10U, GBX_CORE_0_REALTIME);
    const auto t1 = sched.CreateTask(8U, GBX_CORE_1_GENERAL);
    CHECK(t0.has_value() && t1.has_value() &&
          sched.EnqueueTask(t0.value(), MonotonicTime{0U}).is_ok() &&
          sched.EnqueueTask(t1.value(), MonotonicTime{0U}).is_ok());
    h.nowNs = 5'000'000ULL;
    CHECK(runtime.HandleTimerCompareIrq(0U).is_ok() && runtime.HandleTimerCompareIrq(1U).is_ok() &&
          h.clearedCore0 == 1U && h.clearedCore1 == 1U);
    CHECK(runtime.SendRescheduleIpi(1U).is_ok() && runtime.ServiceIpi(1U).is_ok() &&
          h.ipiRaised == 1U && h.ipiAcked == 1U);
    CHECK(runtime.StartCore1Runtime().is_ok() && runtime.IsCore1Running());
    const auto ran = runtime.RunCore1Iteration();
    CHECK(ran.has_value() && ran.value() == t1.value() && h.steppedTasks == 1U);
    CHECK(runtime.ParkCore1ForFlashOp(4U).code() == StatusCode::TimedOut &&
          !runtime.IsFlashParkRequested());
    runtime.RequestCore1Stop();
    runtime.ResumeCore1AfterFlashOp();
    const auto stats = runtime.Stats();
    CHECK(stats.timerIrqCountCore0 == 1U && stats.timerIrqCountCore1 == 1U &&
          stats.core1LoopIterations == 1U);
}

struct PanicStore
{
    std::array<std::uint8_t, kPanicSlotBytes> rtcSlot{};
    std::array<std::uint8_t, kPanicSlotBytes> sectorSlot{};
    std::uint32_t lastSectorOffset{0U};
    std::uint32_t filesWritten{0U};
    StaticString<64> lastPath{};
    std::uint32_t metaUpdated{0U};
    std::uint32_t metaFaultPc{0U};
    bool failSd{false};
};

void TestMinidumpWriterTwoTier() noexcept
{
    PanicStore store{};
    MinidumpStorageHooks hooks{};
    hooks.rtcSlowPanicSlot = store.rtcSlot;
    hooks.context = &store;
    hooks.writeFile = [](std::string_view path, std::span<const std::uint8_t>, void* ctx) noexcept
    {
        auto* s = static_cast<PanicStore*>(ctx);
        if (s->failSd && path.starts_with("/sd/"))
        {
            return Status{StatusCode::InternalError};
        }
        ++s->filesWritten;
        (void)s->lastPath.assign(path);
        return Status::ok();
    };
    hooks.writeRawSector =
        [](std::uint32_t offset, std::span<const std::uint8_t> data, void* ctx) noexcept
    {
        auto* s = static_cast<PanicStore*>(ctx);
        s->lastSectorOffset = offset;
        std::memcpy(s->sectorSlot.data(), data.data(), data.size());
        return Status::ok();
    };
    hooks.readRawSector =
        [](std::uint32_t offset, std::span<std::uint8_t> outData, void* ctx) noexcept
    {
        auto* s = static_cast<PanicStore*>(ctx);
        if (offset != kPanicReservedFlashOffset || outData.size() > s->sectorSlot.size())
        {
            return Status{StatusCode::NotFound};
        }
        std::memcpy(outData.data(), s->sectorSlot.data(), outData.size());
        return Status::ok();
    };
    hooks.updateBootMeta = [](const CrashBootMetaFields& fields, void* ctx) noexcept
    {
        auto* s = static_cast<PanicStore*>(ctx);
        ++s->metaUpdated;
        s->metaFaultPc = fields.lastFaultPc;
        return Status::ok();
    };
    MinidumpWriter writer(hooks);
    GbxCrashMinidump dump{};
    dump.struct_size = sizeof(GbxCrashMinidump);
    dump.magic = GBX_CRASH_MINIDUMP_MAGIC;
    dump.process_id = 42U;
    dump.thread_id = 7U;
    dump.reason = GBX_FAULT_MEMORY_PROTECTION_VIOLATION;
    dump.core_id = 1U;
    dump.instruction_pointer = 0x42401234ULL;
    dump.stack_pointer = 0x3FC94000ULL;
    dump.architecture_tag = GBX_SOC_TAG_ESPRESSIF_ESP32S3;
    std::memcpy(dump.process_name, "app_demo", 9U);
    // Tier 1: World1 fault writes /flash/crash/w1_0.dmp + /sd/sys/crash/w1_0.dmp.
    const auto w1 = writer.WriteWorld1FaultDump(dump);
    CHECK(w1.has_value() && w1.value().ringSlot == 0U && w1.value().mirroredToSd &&
          store.filesWritten == 2U);
    // Tier 2: World0 panic persists 512 B packet into RTC_SLOW_MEM + 0x01F000 + boot meta.
    const auto w0 = writer.RecordWorld0Panic(dump, 29U, 3U, 0U);
    CHECK(w0.has_value() && store.lastSectorOffset == kPanicReservedFlashOffset &&
          store.metaUpdated == 1U && store.metaFaultPc == 0x42401234U);
    // Simulate brownout wiping RTC_SLOW_MEM; harvest must fall back to Flash 0x01F000 & clear it.
    store.rtcSlot.fill(0U);
    const auto harvested = writer.HarvestPendingKernelPanic();
    CHECK(harvested.has_value() && harvested.value().mirroredToSd);
    CHECK(writer.HarvestPendingKernelPanic().error().code() == StatusCode::ChecksumMismatch);
}

void TestDualCoreWatchdog() noexcept
{
    struct WdtMock
    {
        std::uint32_t feeds0{0U};
        std::uint32_t feeds1{0U};
        std::uint8_t panicCore{0xFFU};
        std::uint64_t stallMs{0U};
    } wdt{};
    WatchdogHardwareHooks hooks{};
    hooks.context = &wdt;
    hooks.feedTimerWdt = [](std::uint8_t core, void* ctx) noexcept
    {
        auto* m = static_cast<WdtMock*>(ctx);
        if (core == 0U)
        {
            ++m->feeds0;
        }
        else
        {
            ++m->feeds1;
        }
    };
    hooks.triggerPanic = [](std::uint8_t core, std::uint64_t stall, void* ctx) noexcept
    {
        auto* m = static_cast<WdtMock*>(ctx);
        m->panicCore = core;
        m->stallMs = stall;
    };
    DualCoreWatchdog monitor(hooks);
    CHECK(monitor.ArmCore(0U, 1000U, 0U).is_ok() && monitor.ArmCore(1U, 1000U, 0U).is_ok());
    CHECK(monitor.HeartbeatCore(0U, 800U).is_ok() && monitor.CheckHealth(900U).is_ok());
    CHECK(monitor.CheckHealth(1100U).code() == StatusCode::TimedOut);
    CHECK(wdt.panicCore == 1U && wdt.stallMs == 1100U && monitor.LastTrippedCore() == 1U &&
          monitor.TripCount() == 1U && wdt.feeds0 == 1U && wdt.feeds1 == 0U);
}

void TestIpcDispatcher() noexcept
{
    PubSubBroker pubSub{};
    RpcChannelBroker rpc{};
    std::uint8_t lastCore = 0xFFU;
    std::uint32_t notifications = 0U;
    struct NotifyCtx
    {
        std::uint8_t* lastCore;
        std::uint32_t* count;
    } nctx{&lastCore, &notifications};
    IpcDispatcher dispatcher(
        pubSub, rpc,
        [](std::uint8_t core, std::uint32_t, void* ctx) noexcept
        {
            auto* c = static_cast<NotifyCtx*>(ctx);
            *c->lastCore = core;
            ++(*c->count);
        },
        &nctx);
    CallerIdentity sys{};
    sys.processId = 1U;
    sys.securityDomainId = GBX_SECURITY_DOMAIN_SYSTEM;
    sys.capabilities.struct_size = sizeof(GbxCapabilityProfile);
    sys.capabilities.mask = GBX_CAP_IPC_ENDPOINT_BIND | GBX_CAP_IPC_ENDPOINT_CONNECT;
    sys.capabilities.rule_count = 1U;
    sys.capabilities.rules[0] = GbxCapabilityRule{
        GBX_SCOPE_IPC_ENDPOINT_NAME,
        static_cast<std::uint8_t>(GBX_CAP_SCOPE_ACCESS_BIND | GBX_CAP_SCOPE_ACCESS_CONNECT), 3U,
        "sys"};
    CHECK(dispatcher.RegisterCoreTopics(sys).is_ok() && dispatcher.CoreTopicsReady());
    const auto inputRoute = dispatcher.RouteInfo(KernelTopicRouteKind::Input);
    CHECK(inputRoute.has_value() && inputRoute.value().targetCore == 1U);
    const auto sub = pubSub.Subscribe(inputRoute.value().topicId, sys);
    const std::array<std::uint8_t, 4> payload{1U, 2U, 3U, 4U};
    const auto pub =
        dispatcher.PublishRouted(KernelTopicRouteKind::Input, sys, payload, MonotonicTime{10U});
    CHECK(sub.has_value() && pub.has_value() && pub.value() == 1U && lastCore == 1U &&
          notifications == 1U && dispatcher.ConsumePendingCoreMask() == 0x02U);
    const auto msg = pubSub.Poll(sub.value(), sys.processId);
    CHECK(msg.has_value() && msg.value().payloadLength == 4U);
    RpcEndpointConfig rpcCfg{};
    rpcCfg.ownerDomain = GBX_SECURITY_DOMAIN_SYSTEM;
    rpcCfg.isolateDomains = false;
    const auto ep = rpc.RegisterEndpoint("sys.echo", rpcCfg, sys);
    CHECK(ep.has_value());
    const auto tok =
        dispatcher.DispatchRpcCall(ep.value(), 0U, sys, 11U, 2U, payload, Deadline{100ULL});
    CHECK(tok.has_value() && lastCore == 0U && notifications == 2U &&
          dispatcher.Tick(MonotonicTime{200U}) == 1U &&
          dispatcher.CleanupProcess(sys.processId) > 0U);
}
} // namespace

int main() noexcept
{
    TestXtensaExceptionHandler();
    TestEsp32S3InterruptTimerRuntime();
    TestDualCoreRuntimeParking();
    TestMinidumpWriterTwoTier();
    TestDualCoreWatchdog();
    TestIpcDispatcher();
    if (g_failures != 0)
    {
        (void)std::fprintf(stderr, "TestStage2XtensaDualCore FAILED (%d failure(s))\n", g_failures);
        return 1;
    }
    (void)std::puts("TestStage2XtensaDualCore PASS");
    return 0;
}
