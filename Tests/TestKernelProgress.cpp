/*
 * Gearbox6 OS — Bare-metal ESP32-S3
 * File:   TestKernelProgress.cpp
 */

#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"
#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaExceptionHandler.hpp"
#include "gbx/Kernel/Core/DualCoreWatchdog.hpp"
#include "gbx/Kernel/Messaging/IpcDispatcher.hpp"

#include <array>
#include <cstdint>
#include <cstdio>

namespace
{
using namespace gbx::kernel::process;
using namespace gbx::kernel::messaging;
using namespace gbx::foundation;
namespace hw = gbx::hardware::realizations;
namespace xt = gbx::kernel::architecture::isa::xtensa;

// Run the operations in release builds too. Stop before using a failed Expected.
#define CHECK(expr)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if (!(expr))                                                                               \
        {                                                                                          \
            (void)std::fprintf(stderr, "TestKernelProgress line %d failed %s\n", __LINE__, #expr); \
            return false;                                                                          \
        }                                                                                          \
    } while (false)

bool SchedulerTransitions() noexcept
{
    DualCoreScheduler s;
    const auto first = s.CreateTask(8, GBX_CORE_0_REALTIME);
    const auto peer = s.CreateTask(8, GBX_CORE_0_REALTIME);
    const auto remote = s.CreateTask(9, GBX_CORE_1_GENERAL);
    CHECK(first.has_value() && peer.has_value() && remote.has_value());
    const MonotonicTime start{100};
    CHECK(s.EnqueueTask(*first, start).is_ok());
    CHECK(s.EnqueueTask(*peer, start).is_ok());
    CHECK(s.EnqueueTask(*remote, start).is_ok());
    CHECK(s.NextDispatchDeadline(0).absolute_nanoseconds() == 10000100U);
    CHECK(s.BlockCurrent(1, 17, GBX_THREAD_BLOCKED_WAITSET, Deadline{1000}, start).is_ok());
    CHECK(s.Wake(17, MonotonicTime{900}) == 2);
    CHECK(s.RunningTask(1) == DualCoreScheduler::kInvalidTask);
    (void)s.AdvanceCore(1, MonotonicTime{900});
    CHECK(s.RunningTask(1) == *remote && !s.TimedOut(*remote));
    CHECK(s.BlockCurrent(1, 17, GBX_THREAD_BLOCKED_WAITSET, Deadline{1000}, MonotonicTime{900})
              .is_ok());
    CHECK(s.AdvanceCore(0, MonotonicTime{1000}) == 2 && s.TimedOut(*remote));
    CHECK(s.Wake(17, MonotonicTime{1001}) == 0);
    (void)s.AdvanceCore(0, MonotonicTime{10000100});
    CHECK(s.RunningTask(0) == *peer);
    CHECK(s.TerminateTask(*peer).is_ok() && s.RunningTask(0) == *first);
    for (std::size_t i = 0; i < 128; ++i)
    {
        auto now = MonotonicTime{10000100 + i};
        CHECK(s.SleepUntil(*first, Deadline{20000000}, now).is_ok());
        CHECK(s.EnqueueTask(*first, now).is_ok());
    }
    CHECK(s.NextWakeupDeadline().is_infinite());
    auto t = s.TaskCpuTime(*first);
    (void)s.AdvanceCore(0, start);
    (void)s.AdvanceCore(0, MonotonicTime{10000227});
    CHECK(s.TaskCpuTime(*first) == t);
    return true;
}

bool Messaging() noexcept
{
    DualCoreScheduler scheduler;
    std::uint32_t mask = 0;
    DualCoreHardwareHooks hooks{};
    hooks.context = &mask;
    hooks.raiseIpi = [](std::uint8_t core, void* ctx) noexcept
    { *static_cast<std::uint32_t*>(ctx) |= 1U << core; };
    DualCoreRuntime rt{scheduler, hooks};
    auto task = rt.StartTask(1, 12);
    CHECK(task.has_value());
    CallerIdentity sys{};
    sys.processId = 1;
    sys.securityDomainId = GBX_SECURITY_DOMAIN_SYSTEM;
    sys.capabilities.struct_size = sizeof(GbxCapabilityProfile);
    sys.capabilities.mask = GBX_CAP_IPC_ENDPOINT_BIND | GBX_CAP_IPC_ENDPOINT_CONNECT;
    sys.capabilities.rule_count = 1U;
    sys.capabilities.rules[0] = GbxCapabilityRule{
        GBX_SCOPE_IPC_ENDPOINT_NAME,
        static_cast<std::uint8_t>(GBX_CAP_SCOPE_ACCESS_BIND | GBX_CAP_SCOPE_ACCESS_CONNECT), 3U,
        "sys"};
    PubSubBroker pub;
    RpcChannelBroker rpc;
    pub.BindWait({&rt});
    rpc.BindWait({&rt});
    IpcDispatcher dispatcher{pub, rpc};
    CHECK(dispatcher.RegisterCoreTopics(sys).is_ok());
    auto route = dispatcher.RouteInfo(KernelTopicRouteKind::Input);
    CHECK(route.has_value());
    auto sub = pub.Subscribe(route->topicId, sys);
    CHECK(sub.has_value());
    CHECK(pub.WaitForMessage(*sub, 1, 1, Deadline::infinite()).code() == StatusCode::WouldBlock);
    CHECK(rt.ServiceIpi(1).is_ok());
    mask = 0;
    std::array<std::uint8_t, 1> bytes{1};
    CHECK(dispatcher.PublishRouted(KernelTopicRouteKind::Input, sys, bytes, MonotonicTime{2})
              .has_value());
    CHECK(mask == 2 && rt.ServiceIpi(1).is_ok() && rt.CurrentTask(1) == *task);
    CHECK(pub.Poll(*sub, 1).has_value());
    dispatcher.Reset();
    CHECK(dispatcher.RegisterCoreTopics(sys).is_ok());
    RpcEndpointConfig cfg{};
    cfg.ownerDomain = GBX_SECURITY_DOMAIN_SYSTEM;
    auto ep = rpc.RegisterEndpoint("sys.test", cfg, sys);
    CHECK(ep.has_value());
    auto start = [&](std::uint32_t id)
    { return rpc.BeginCall(*ep, sys, id, 0, bytes, Deadline{200}); };
    auto a = start(1), b = start(2);
    CHECK(a.has_value() && b.has_value());
    CHECK(rpc.SendReply(*a, 1, Status::ok(), bytes).code() == StatusCode::InvalidState);
    const auto firstRequest = rpc.ReceiveRequest(*ep, 1, MonotonicTime{3});
    CHECK(firstRequest.has_value() && firstRequest->callToken == *a);
    CHECK(rpc.WaitForReply(*a, 1, 1).code() == StatusCode::WouldBlock);
    CHECK(rt.ServiceIpi(1).is_ok());
    mask = 0;
    CHECK(rpc.SendReply(*a, 1, Status::ok(), bytes).is_ok());
    CHECK(mask == 2 && rt.ServiceIpi(1).is_ok() && rt.CurrentTask(1) == *task);
    CHECK(rpc.PollReply(*a, 1, MonotonicTime{4}).has_value());
    auto c = start(3);
    CHECK(c.has_value());
    const auto secondRequest = rpc.ReceiveRequest(*ep, 1, MonotonicTime{5});
    CHECK(secondRequest.has_value() && secondRequest->callToken == *b);
    return true;
}

bool InterruptDispatch() noexcept
{
    auto& handler = xt::XtensaExceptionHandler::Active();
    handler.Reset();
    struct State
    {
        GbxXtensaIsaRegisters interrupted{};
        GbxXtensaIsaRegisters next{};
        std::uint8_t core{};
        unsigned hits{};
        bool deferred{};
    } core0, core1;
    core1.core = 1;
    auto irq = [](std::uint8_t, void* ctx) noexcept
    {
        auto& state = *static_cast<State*>(ctx);
        ++state.hits;
        auto& active = xt::XtensaExceptionHandler::Active();
        state.deferred = active.IrqNestingDepth(state.core) == 1 &&
                         active.SelectFrame(&state.interrupted, state.core) == &state.interrupted;
    };
    handler.SetIrqReturn([](GbxXtensaIsaRegisters* frame, std::uint8_t core, void* ctx) noexcept
                         { return core == 0 ? &static_cast<State*>(ctx)->next : frame; }, &core0);
    CHECK(handler.RegisterInterruptHandler(7, irq, &core0, 0).is_ok());
    CHECK(handler.RegisterInterruptHandler(7, irq, &core1, 0).code() == StatusCode::AlreadyExists);
    CHECK(handler.RegisterInterruptHandler(7, irq, &core1, 1).is_ok());
    xt::gbx_xtensa_context_switch();
    CHECK(core0.hits == 1 && core0.deferred && core1.hits == 0);
    CHECK(handler.SelectFrame(&core0.interrupted, 0) == &core0.next);
    handler.DispatchInterruptMask(1U << 7U, 1);
    CHECK(core1.hits == 1 && core1.deferred &&
          handler.SelectFrame(&core1.interrupted, 1) == &core1.interrupted);
    handler.Reset();
    CHECK(handler.SelectFrame(&core0.interrupted, 0) == &core0.interrupted);
    return true;
}

bool RadioTasks() noexcept
{
    struct Worker
    {
        hw::WifiOsiTaskEntry entry{};
        void* argument{};
        std::uint32_t delay{};
        std::uint32_t wakes{};
    } worker;
    hw::WifiOsiSchedulerHooks hooks{};
    hooks.context = &worker;
    hooks.start = [](void* ctx, std::uint32_t id, hw::WifiOsiTaskEntry entry, void* arg,
                     std::uint32_t stack, std::uint32_t priority) noexcept
    {
        if (id != 0 || stack != 4096 || priority != 8)
            return false;
        auto& slot = *static_cast<Worker*>(ctx);
        slot.entry = entry;
        slot.argument = arg;
        return true;
    };
    hooks.stop = [](void* ctx, std::uint32_t id) noexcept
    {
        static_cast<Worker*>(ctx)->entry = nullptr;
        return id == 0;
    };
    hooks.delay = [](void* ctx, std::uint32_t ticks) noexcept
    { static_cast<Worker*>(ctx)->delay = ticks; };
    hooks.signal = [](void* ctx, std::uint32_t) noexcept
    {
        ++static_cast<Worker*>(ctx)->wakes;
        return true;
    };
    hw::Esp32S3WifiOsiAdapter base;
    hw::Esp32S3WifiOsiExtended ext{base, nullptr, hooks};
    hw::BindWifiBlobOsiRuntime(&ext, {});
    auto* osi = hw::GetWifiOsiFuncsV9();
    auto entry = [](void* ctx) noexcept { ++*static_cast<unsigned*>(ctx); };
    auto* fn = reinterpret_cast<void*>(+entry);
    unsigned hits = 0;
    void* handle = nullptr;
    CHECK(!osi->taskCreatePinnedToCore(fn, "rx", 4096, &hits, 8, &handle, 1));
    CHECK(!osi->taskCreate(fn, "rx", 8192, &hits, 8, &handle));
    CHECK(ext.ActiveTaskCount() == 0 && !handle);
    CHECK(osi->taskCreate(fn, "rx", 4096, &hits, 8, &handle));
    CHECK(handle && handle == osi->taskGetCurrentTask() && worker.entry && hits == 0);
    worker.entry(worker.argument);
    osi->taskDelay(9);
    CHECK(hits == 1 && worker.delay == 9);
    auto* queue = osi->queueCreate(1, sizeof(hits));
    std::int32_t woken = 0;
    CHECK(queue && osi->queueSendFromIsr(queue, &hits, &woken) && woken == 1);
    CHECK(!osi->queueSendFromIsr(queue, &hits, &woken) && woken == 0 && worker.wakes == 1);
    osi->queueDelete(queue);
    osi->taskDelete(nullptr);
    CHECK(ext.ActiveTaskCount() == 0 && !worker.entry);
    hw::BindWifiBlobOsiRuntime(nullptr, {});
    return true;
}

bool PacketWakeups() noexcept
{
    struct Reader
    {
        void* queue{};
        std::uint32_t key{};
        std::int32_t woken{};
        unsigned waits{};
    } reader;
    hw::WifiOsiSchedulerHooks hooks{};
    hooks.context = &reader;
    hooks.signal = [](void* ctx, std::uint32_t key) noexcept
    { return static_cast<Reader*>(ctx)->key == key; };
    hooks.wait = [](void* ctx, std::uint32_t key, std::uint32_t ticks) noexcept
    {
        auto& state = *static_cast<Reader*>(ctx);
        state.key = key;
        std::uint64_t packet = 42;
        return ++state.waits == 1 && ticks == 7 &&
               hw::GetWifiOsiFuncsV9()->queueSendFromIsr(state.queue, &packet, &state.woken) == 1;
    };
    hw::Esp32S3WifiOsiAdapter base;
    hw::Esp32S3WifiOsiExtended ext{base, nullptr, hooks};
    hw::BindWifiBlobOsiRuntime(&ext);
    auto* osi = hw::GetWifiOsiFuncsV9();
    auto** wrapper = static_cast<void**>(osi->wifiCreateQueue(200, 8));
    CHECK(wrapper && *wrapper);
    reader.queue = *wrapper;
    std::uint64_t item{};
    CHECK(!osi->queueRecv(reader.queue, &item, 0) && reader.waits == 0);
    CHECK(osi->queueRecv(reader.queue, &item, 7) && item == 42);
    CHECK(reader.waits == 1 && reader.woken == 1);
    auto* ordinary = osi->queueCreate(1, sizeof(item));
    CHECK(ordinary && osi->queueSendFromIsr(ordinary, &item, &reader.woken));
    CHECK(reader.woken == 0 && osi->queueMsgWaiting(reader.queue) == 0);
    CHECK(osi->queueSendToBack(reader.queue, &item, 0));
    item = 99;
    CHECK(osi->queueSendToFront(reader.queue, &item, 0));
    CHECK(osi->queueMsgWaiting(reader.queue) == 2);
    CHECK(osi->queueRecv(reader.queue, &item, 0) && item == 99);
    CHECK(osi->queueRecv(reader.queue, &item, 0) && item == 42);
    osi->queueDelete(ordinary);
    osi->wifiDeleteQueue(wrapper);
    CHECK(!*wrapper);
    hw::BindWifiBlobOsiRuntime(nullptr);
    return true;
}

bool ForegroundWait() noexcept
{
    struct Request
    {
        void* semaphore{};
        unsigned yields{};
    } request;
    hw::WifiOsiSchedulerHooks hooks{};
    hooks.context = &request;
    hooks.yieldWaitTick = [](void* ctx, std::uint32_t) noexcept
    {
        auto& req = *static_cast<Request*>(ctx);
        if (++req.yields == 1U)
            return hw::GetWifiOsiFuncsV9()->semphrGive(req.semaphore) == 1;
        return true;
    };
    hw::Esp32S3WifiOsiAdapter base;
    hw::Esp32S3WifiOsiExtended ext{base, nullptr, hooks};
    hw::BindWifiBlobOsiRuntime(&ext);
    auto* osi = hw::GetWifiOsiFuncsV9();
    request.semaphore = osi->semphrCreate(1, 0);
    CHECK(request.semaphore && !osi->semphrTake(request.semaphore, 0) && !request.yields);
    CHECK(osi->semphrTake(request.semaphore, 4) && request.yields == 1);
    CHECK(!osi->semphrTake(request.semaphore, 2) && request.yields == 3);
    CHECK(!osi->semphrTake(request.semaphore, UINT32_MAX) && request.yields == 259);
    osi->semphrDelete(request.semaphore);
    hw::BindWifiBlobOsiRuntime(nullptr);
    return true;
}

bool Radio() noexcept
{
    hw::Esp32S3WifiOsiAdapter base{};
    hw::Esp32S3WifiOsiExtended ext{base};
    hw::BindWifiBlobOsiRuntime(&ext, {});
    auto* osi = hw::GetWifiOsiFuncsV9();
    auto* queue = osi->queueCreate(3, 4);
    std::uint32_t a = 1, b = 2, out = 0;
    CHECK(queue && osi->queueSend(queue, &a, 0) == 1);
    CHECK(osi->queueSendToFront(queue, &b, 0) == 1);
    CHECK(osi->queueRecv(queue, &out, 0) == 1 && out == 2);
    CHECK(osi->queueRecv(queue, &out, 0) == 1 && out == 1);
    CHECK(!osi->queueRecv(queue, &out, 0));
    osi->queueDelete(queue);
    CHECK(osi->eventPost("test", 4, &a, sizeof(a), 0) == 0);
    a = 0;
    hw::Esp32S3WifiOsiExtended::DriverEvent event;
    CHECK(ext.Pop(event) && event.id == 4 && event.payload[0] == 1 && !ext.Pop(event));
    for (unsigned i = 0; i < 4; ++i)
        CHECK(osi->eventPost("test", 4, nullptr, 0, 0) == 0);
    CHECK(osi->eventPost("test", 4, nullptr, 0, 0) != 0);
    CHECK(osi->eventPost("test", 4, nullptr, 8, 0) != 0);
    void* timer = nullptr;
    auto fn = [](void* ctx) noexcept { ++*static_cast<std::uint32_t*>(ctx); };
    osi->timerSetfn(&timer, reinterpret_cast<void*>(+fn), &a);
    osi->timerArmUs(&timer, 100, false);
    CHECK(base.PollTimers(99) == 0 && base.PollTimers(100) == 1 && a == 1);
    osi->timerDone(&timer);
    CHECK(timer == nullptr);
    hw::BindWifiBlobOsiRuntime(nullptr, {});
    return true;
}

bool Watchdog() noexcept
{
    gbx::kernel::core::DualCoreWatchdog w;
    CHECK(w.ArmCore(0, 100, 0).is_ok());
    CHECK(w.HeartbeatCore(0, 100).code() == StatusCode::TimedOut);
    CHECK(!w.CheckHealth(110).is_ok() && w.TripCount() == 1);
    w.RebaseAfterSleep(900);
    CHECK(w.CheckHealth(99).code() == StatusCode::TimedOut && w.TripCount() == 1);
    CHECK(w.HeartbeatCore(0, 99).code() == StatusCode::TimedOut);
    w.Reset();
    CHECK(w.ArmCore(1, 100, 0).is_ok());
    w.RebaseAfterSleep(900);
    CHECK(w.HeartbeatCore(1, 950).is_ok() && w.CheckHealth(1000).is_ok());
    return true;
}
} // namespace
int main()
{
    return SchedulerTransitions() && Messaging() && InterruptDispatch() && RadioTasks() &&
                   PacketWakeups() && ForegroundWait() && Radio() && Watchdog()
               ? 0
               : 1;
}
