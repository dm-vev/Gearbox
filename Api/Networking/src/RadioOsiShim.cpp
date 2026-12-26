/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   RadioOsiShim.cpp
 *
 * Implementation of RadioOsiShim binding/affinity checks and the static-pool
 * HostRadioOsiBackend fake runtime with deterministic timer firing.
 */

#include "gbx/Api/Networking/RadioOsiShim.hpp"

#include <cstring>

namespace gbx::api::networking
{
namespace
{

[[nodiscard]] bool HasAllSlots(const RadioOsiFuncs& f) noexcept
{
    return f.coreId && f.nowUs && f.allocBytes && f.callocBytes && f.reallocBytes && f.freeBytes &&
           f.mutexCreate && f.mutexLock && f.mutexUnlock && f.mutexDelete && f.semCreate &&
           f.semTake && f.semGive && f.semDelete && f.queueCreate && f.queueSend &&
           f.queueReceive && f.queueDelete && f.timerCreate && f.timerArm && f.timerDisarm &&
           f.timerDelete && f.taskCreate && f.taskDelete;
}

template <typename A> auto* Find(A& a, std::uint32_t h) noexcept
{
    for (auto& s : a)
    {
        if (s.inUse && s.handle == h)
        {
            return &s;
        }
    }
    return static_cast<std::remove_reference_t<decltype(a[0])>*>(nullptr);
}

template <typename A> auto* Add(A& a, std::uint32_t& id, std::uint32_t& n) noexcept
{
    for (auto& s : a)
    {
        if (!s.inUse)
        {
            s = {};
            return (s.handle = id++, s.inUse = true, ++n, &s);
        }
    }
    return static_cast<std::remove_reference_t<decltype(a[0])>*>(nullptr);
}

} // namespace

struct HostOsiOps
{
    using B = HostRadioOsiBackend;
    using St = RadioOsiStats;
    static B* As(void* c) noexcept { return static_cast<B*>(c); }
    static std::uint32_t Core(void*) noexcept { return kRadioOsiCoreZero; }
    static std::uint64_t Now(void* c) noexcept { return As(c)->m_stats.nowUs; }
    static void* Mal(void* c, std::size_t n) noexcept { return As(c)->AllocImpl(n); }
    static void* Ral(void* c, void* p, std::size_t n) noexcept { return As(c)->ReallocImpl(p, n); }
    static void Free(void* c, void* p) noexcept { As(c)->FreeImpl(p); }
    static void* Calloc(void* c, std::size_t n, std::size_t e) noexcept
    {
        B* b = As(c);
        if (n && e > (B::kPoolBytes / n))
        {
            return (++b->m_stats.allocFailures, static_cast<void*>(nullptr));
        }
        void* p = b->AllocImpl(n * e);
        return (p && n && e) ? std::memset(p, 0, n * e) : p;
    }
    template <auto Arr, auto Cnt> static void Rm(void* c, std::uint32_t h) noexcept
    {
        if (auto* s = Find(As(c)->*Arr, h))
        {
            *s = {};
            --(As(c)->m_stats.*Cnt);
        }
    }
    static bool QXfer(B::QueueSlot* s, void* buf, bool send) noexcept
    {
        if (!s || (send ? (s->count >= s->length) : (s->count == 0U)))
        {
            return false;
        }
        const std::size_t idx = send ? ((s->head + s->count) % s->length) : s->head;
        std::uint8_t* p = s->storage.data() + (idx * s->itemSize);
        std::memcpy(send ? static_cast<void*>(p) : buf, send ? buf : static_cast<void*>(p),
                    s->itemSize);
        s->head = send ? s->head : ((s->head + 1U) % s->length);
        s->count = send ? (s->count + 1U) : (s->count - 1U);
        return true;
    }
    static OsiMutexHandle MNew(void* c) noexcept
    {
        B* b = As(c);
        auto* s = Add(b->m_mutexes, b->m_nextHandle, b->m_stats.liveMutexes);
        return s ? s->handle : 0U;
    }
    static bool MLock(void* c, OsiMutexHandle h, std::uint32_t) noexcept
    {
        auto* s = Find(As(c)->m_mutexes, h);
        return s && !s->locked && (s->locked = true);
    }
    static bool MUnl(void* c, OsiMutexHandle h) noexcept
    {
        auto* s = Find(As(c)->m_mutexes, h);
        return s && s->locked && !(s->locked = false);
    }
    static OsiSemaphoreHandle SNew(void* c, std::uint32_t m, std::uint32_t i) noexcept
    {
        B* b = As(c);
        auto* s = (m && i <= m) ? Add(b->m_semaphores, b->m_nextHandle, b->m_stats.liveSemaphores)
                                : nullptr;
        return s ? (s->maxCount = m, s->count = i, s->handle) : 0U;
    }
    static bool STake(void* c, OsiSemaphoreHandle h, std::uint32_t) noexcept
    {
        auto* s = Find(As(c)->m_semaphores, h);
        if (s == nullptr || s->count == 0U)
        {
            return false;
        }
        --s->count;
        return true;
    }
    static bool SGive(void* c, OsiSemaphoreHandle h) noexcept
    {
        auto* s = Find(As(c)->m_semaphores, h);
        if (s == nullptr || s->count >= s->maxCount)
        {
            return false;
        }
        ++s->count;
        return true;
    }
    static OsiQueueHandle QNew(void* c, std::uint32_t l, std::uint32_t sz) noexcept
    {
        B* b = As(c);
        auto* s = (l && sz && sz <= (B::kMaxQueueBytes / l))
                      ? Add(b->m_queues, b->m_nextHandle, b->m_stats.liveQueues)
                      : nullptr;
        return s ? (s->length = l, s->itemSize = sz, s->handle) : 0U;
    }
    static bool QSend(void* c, OsiQueueHandle h, const void* p, std::uint32_t) noexcept
    {
        return QXfer(Find(As(c)->m_queues, h), const_cast<void*>(p), true);
    }
    static bool QRecv(void* c, OsiQueueHandle h, void* p, std::uint32_t) noexcept
    {
        return QXfer(Find(As(c)->m_queues, h), p, false);
    }
    static OsiTimerHandle TNew(void* c, OsiTimerCallback cb, void* a) noexcept
    {
        B* b = As(c);
        auto* s = Add(b->m_timers, b->m_nextHandle, b->m_stats.liveTimers);
        return s ? (s->cb = cb, s->arg = a, s->handle) : 0U;
    }
    static bool TArm(void* c, OsiTimerHandle h, std::uint64_t p, bool r) noexcept
    {
        auto* s = Find(As(c)->m_timers, h);
        return s && (s->periodUs = p, s->periodic = r, s->fireAtUs = As(c)->m_stats.nowUs + p,
                     s->armed = true);
    }
    static bool TDis(void* c, OsiTimerHandle h) noexcept
    {
        auto* s = Find(As(c)->m_timers, h);
        return s && !(s->armed = false);
    }
    static OsiTaskHandle KNew(void* c, const char*, OsiTaskEntry, void*,
                              std::uint32_t core) noexcept
    {
        B* b = As(c);
        auto* s = (core == kRadioOsiCoreZero)
                      ? Add(b->m_tasks, b->m_nextHandle, b->m_stats.liveTasks)
                      : nullptr;
        return s ? s->handle : 0U;
    }
    static std::size_t SlotOf(const B& b, const void* ptr) noexcept
    {
        const auto* bp = static_cast<const std::uint8_t*>(ptr);
        if (!ptr || bp < b.m_heap.data() || bp >= (b.m_heap.data() + B::kPoolBytes))
        {
            return B::kMaxBlocks;
        }
        const std::size_t i = static_cast<std::size_t>(bp - b.m_heap.data()) / B::kSlotBytes;
        return (b.m_blocks[i].inUse && b.m_blocks[i].slots > 0U) ? i : B::kMaxBlocks;
    }
};

RadioOsiShim::Status RadioOsiShim::Bind(const RadioOsiFuncs& funcs) noexcept
{
    m_bound = HasAllSlots(funcs);
    m_f = m_bound ? funcs : RadioOsiFuncs{};
    return Flag(m_bound, Code::InvalidArgument);
}

RadioOsiShim::HandleRes RadioOsiShim::CreateRadioTask(const char* name, OsiTaskEntry entry,
                                                      void* arg, std::uint32_t core) const noexcept
{
    if (!m_bound || !name || !entry)
    {
        return HandleRes{Code::InvalidArgument};
    }
    return (core == kRadioOsiCoreZero) ? Wrap(m_f.taskCreate(m_f.ctx, name, entry, arg, core))
                                       : HandleRes{Code::CapabilityScopeViolation};
}

RadioOsiFuncs HostRadioOsiBackend::BuildVtable() noexcept
{
    using O = HostOsiOps;
    using B = HostRadioOsiBackend;
    using S = RadioOsiStats;
    constexpr auto kM = O::Rm<&B::m_mutexes, &S::liveMutexes>;
    constexpr auto kS = O::Rm<&B::m_semaphores, &S::liveSemaphores>;
    constexpr auto kQ = O::Rm<&B::m_queues, &S::liveQueues>;
    constexpr auto kT = O::Rm<&B::m_timers, &S::liveTimers>;
    constexpr auto kK = O::Rm<&B::m_tasks, &S::liveTasks>;
    return {this,    O::Core, O::Now,  O::Mal,   O::Calloc, O::Ral,  O::Free, O::MNew,  O::MLock,
            O::MUnl, kM,      O::SNew, O::STake, O::SGive,  kS,      O::QNew, O::QSend, O::QRecv,
            kQ,      O::TNew, O::TArm, O::TDis,  kT,        O::KNew, kK};
}

void* HostRadioOsiBackend::AllocImpl(std::size_t size) noexcept
{
    const std::size_t eff = size ? size : 1U;
    const std::size_t need =
        (eff <= kPoolBytes) ? ((eff + kSlotBytes - 1U) / kSlotBytes) : (kMaxBlocks + 1U);
    for (std::size_t i = 0U, run = 0U; need <= kMaxBlocks && i < kMaxBlocks; ++i)
    {
        run = m_blocks[i].inUse ? 0U : (run + 1U);
        if (run != need)
        {
            continue;
        }
        const std::size_t start = i + 1U - need;
        for (std::size_t k = 0U; k < need; ++k)
        {
            m_blocks[start + k] = PoolBlock{k ? 0U : size, k ? 0U : need, true};
        }
        ++m_stats.liveAllocations;
        ++m_stats.totalAllocations;
        m_stats.liveBytes += size;
        m_stats.peakBytes =
            (m_stats.liveBytes > m_stats.peakBytes) ? m_stats.liveBytes : m_stats.peakBytes;
        return m_heap.data() + (start * kSlotBytes);
    }
    ++m_stats.allocFailures;
    return nullptr;
}

void* HostRadioOsiBackend::ReallocImpl(void* ptr, std::size_t newSize) noexcept
{
    if (!ptr || !newSize)
    {
        return ptr ? (FreeImpl(ptr), nullptr) : AllocImpl(newSize);
    }
    const std::size_t start = HostOsiOps::SlotOf(*this, ptr);
    if (start == kMaxBlocks)
    {
        return nullptr;
    }
    const std::size_t oldReq = m_blocks[start].requested;
    if (newSize > (m_blocks[start].slots * kSlotBytes))
    {
        void* fresh = AllocImpl(newSize);
        return fresh ? (std::memcpy(fresh, ptr, (oldReq < newSize) ? oldReq : newSize),
                        FreeImpl(ptr), fresh)
                     : nullptr;
    }
    m_stats.liveBytes = (m_stats.liveBytes - oldReq) + newSize;
    m_blocks[start].requested = newSize;
    m_stats.peakBytes =
        (m_stats.liveBytes > m_stats.peakBytes) ? m_stats.liveBytes : m_stats.peakBytes;
    return ptr;
}

void HostRadioOsiBackend::FreeImpl(void* ptr) noexcept
{
    const std::size_t start = HostOsiOps::SlotOf(*this, ptr);
    if (start == kMaxBlocks)
    {
        return;
    }
    const std::size_t count = m_blocks[start].slots;
    m_stats.liveBytes -= m_blocks[start].requested;
    --m_stats.liveAllocations;
    ++m_stats.totalFrees;
    for (std::size_t k = 0U; k < count && (start + k) < kMaxBlocks; ++k)
    {
        m_blocks[start + k] = PoolBlock{};
    }
}

std::uint32_t HostRadioOsiBackend::AdvanceClockUs(std::uint64_t deltaUs) noexcept
{
    const std::uint64_t targetUs = m_stats.nowUs + deltaUs;
    std::uint32_t fires = 0U;
    // Cap timer dispatches per advance call to guard against runaway periodic callbacks.
    while (fires < 64U)
    {
        std::size_t best = kMaxTimers;
        std::uint64_t bestAt = targetUs + 1ULL;
        for (std::size_t i = 0U; i < kMaxTimers; ++i)
        {
            if (m_timers[i].inUse && m_timers[i].armed && m_timers[i].fireAtUs <= targetUs &&
                m_timers[i].fireAtUs < bestAt)
            {
                bestAt = m_timers[i].fireAtUs;
                best = i;
            }
        }
        if (best == kMaxTimers)
        {
            break;
        }
        m_stats.nowUs = bestAt;
        TimerSlot& slot = m_timers[best];
        const auto cb = slot.cb;
        void* const arg = slot.arg;
        slot.armed = slot.periodic && slot.periodUs > 0ULL;
        slot.fireAtUs = slot.armed ? (bestAt + slot.periodUs) : 0ULL;
        ++fires;
        ++m_stats.timerFires;
        if (cb)
        {
            cb(arg);
        }
    }
    m_stats.nowUs = targetUs;
    return fires;
}

} // namespace gbx::api::networking
