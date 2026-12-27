/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: GbxHostSystemRuntime
 * File:   HostSystemRuntime.cpp
 *
 * POSIX/Linux host runtime backing `Api/System` handles, clocks, wait sets,
 * and shared-memory regions for deterministic host tests and `gbx_sim`.
 */

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <span>

#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/MemoryMappedRegion.hpp"
#include "gbx/Api/System/SharedMemory.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Foundation/LockFreeRingBuffer.hpp"
#include "gbx/Foundation/Synchronization.hpp"

namespace gbx::api::system
{
namespace
{
using fnd_dur = foundation::Duration;
using foundation::Deadline;
using foundation::Expected;
using foundation::MonotonicTime;
using foundation::ScopedLock;
using foundation::Status;
using foundation::StatusCode;
using foundation::unexpected;

inline constexpr std::size_t kHandleCap = 128U, kPulseCap = 64U, kWatchCap = 32U, kMapCap = 256U;
inline constexpr std::uint64_t kPollSliceNs = 1'000'000ULL;
inline constexpr std::int64_t kInfWaitMaxNs = 10'000'000LL;

struct HostWaitWatch
{
    bool occupied{false};
    RawHandleValue target{kInvalidRawHandle};
    std::uint64_t key{0U};
    SignalMask signals{};
    WaitTriggerMode mode{WaitTriggerMode::Level};
};
struct HostWaitSetState
{
    foundation::LockFreeRingBuffer<ReadyEvent, kPulseCap> pulse_queue{};
    std::array<HostWaitWatch, kWatchCap> watches{};
};
struct HostSharedMemoryState
{
    std::uint8_t* buffer{nullptr};
    std::size_t size_bytes{0U};
    MemoryPlacement placement{MemoryPlacement::PsramDefault};
    MemoryCachePolicy cache_policy{MemoryCachePolicy::WriteBack};
    bool dma_pinned{false}, handles_closed{false};
    std::uint32_t map_ref_count{0U};
};
struct HostMappingEntry
{
    bool occupied{false};
    std::uintptr_t base_addr{0U};
    std::size_t length_bytes{0U};
    HostSharedMemoryState* shm{nullptr};
};
struct HostHandleSlot
{
    bool occupied{false};
    std::uint16_t generation{1U};
    KernelObjectId object_id{};
    ObjectKind kind{ObjectKind::None};
    HandleRights rights{};
    std::uint32_t ref_count{0U};
    HostWaitSetState* wait_set{nullptr};
    HostSharedMemoryState* shm{nullptr};
};
struct HostRuntimeTable
{
    foundation::SpinLock lock{};
    std::array<HostHandleSlot, kHandleCap> slots{};
    std::array<HostMappingEntry, kMapCap> mappings{};
    std::uint32_t next_object_id{1U};
    std::atomic<std::int64_t> utc_offset_sec{0LL};
};

HostRuntimeTable& runtime() noexcept
{
    static HostRuntimeTable t{};
    return t;
}
inline auto fail(StatusCode c) noexcept
{
    return unexpected(Status{c});
}

template <typename T> void free_obj(T* p) noexcept
{
    if (p)
    {
        p->~T();
        std::free(p);
    }
}
void free_shm(HostSharedMemoryState* s) noexcept
{
    if (s)
    {
        std::free(s->buffer);
        free_obj(s);
    }
}

HostHandleSlot* lookup_locked(HostRuntimeTable& rt, RawHandleValue raw) noexcept
{
    const BorrowedHandle bh{raw};
    const auto idx = bh.slot_index();
    return (raw == kInvalidRawHandle || idx >= kHandleCap)
               ? nullptr
               : ((rt.slots[idx].occupied && rt.slots[idx].generation == bh.generation())
                      ? &rt.slots[idx]
                      : nullptr);
}

HostWaitSetState* find_ws_locked(HostRuntimeTable& rt, RawHandleValue raw) noexcept
{
    auto* s = lookup_locked(rt, raw);
    return (s && s->kind == ObjectKind::WaitSet) ? s->wait_set : nullptr;
}

RawHandleValue alloc_slot_locked(HostRuntimeTable& rt, KernelObjectId id, ObjectKind kind,
                                 HandleRights rights, std::uint32_t refs, HostWaitSetState* ws,
                                 HostSharedMemoryState* shm) noexcept
{
    for (std::uint16_t i = 0U; i < kHandleCap; ++i)
    {
        if (!rt.slots[i].occupied)
        {
            const auto gen = static_cast<std::uint16_t>((rt.slots[i].generation % 4094U) + 1U);
            rt.slots[i] = HostHandleSlot{true, gen, id, kind, rights, refs, ws, shm};
            return BorrowedHandle::compose_for_testing(i, gen, 0U).raw_value();
        }
    }
    return kInvalidRawHandle;
}

Status detach_watch(RawHandleValue ws_raw, RawHandleValue target, std::uint64_t key, bool by_key)
{
    auto& rt = runtime();
    ScopedLock g(rt.lock);
    auto* ws = find_ws_locked(rt, ws_raw);
    if (!ws)
        return StatusCode::InvalidHandle;
    bool removed = false;
    for (auto& w : ws->watches)
        if (w.occupied && (by_key ? (w.key == key) : (w.target == target)))
            w = HostWaitWatch{}, removed = true;
    return removed ? Status::ok() : StatusCode::NotFound;
}
} // namespace

MonotonicTime SystemClock::now_monotonic() noexcept
{
    struct timespec ts
    {
    };
    if (::clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
        return MonotonicTime{static_cast<std::uint64_t>(ts.tv_sec) * 1'000'000'000ULL +
                             static_cast<std::uint64_t>(ts.tv_nsec)};
    static std::atomic<std::uint64_t> fb{1'000'000ULL};
    return MonotonicTime{fb.fetch_add(1'000ULL, std::memory_order_relaxed)};
}
MonotonicTime SystemClock::now_boottime() noexcept
{
    return now_monotonic();
}
Expected<UtcTimestamp> SystemClock::now_utc() noexcept
{
    struct timespec ts
    {
    };
    return (::clock_gettime(CLOCK_REALTIME, &ts) == 0)
               ? Expected<UtcTimestamp>{UtcTimestamp{
                     static_cast<std::int64_t>(ts.tv_sec) +
                         runtime().utc_offset_sec.load(std::memory_order_acquire),
                     static_cast<std::uint32_t>(ts.tv_nsec), TimeSyncSource::Network, 1U}}
               : Expected<UtcTimestamp>{
                     UtcTimestamp::from_unix_seconds(1'797'760'000LL, TimeSyncSource::Network, 1U)};
}
Expected<fnd_dur> SystemClock::now_process_cpu() noexcept
{
    return fnd_dur::from_nanoseconds(static_cast<std::int64_t>(now_monotonic().nanoseconds()));
}
Expected<fnd_dur> SystemClock::now_thread_cpu() noexcept
{
    return now_process_cpu();
}
Expected<fnd_dur> SystemClock::read_clock(ClockKind kind) noexcept
{
    if (kind == ClockKind::WallUtc)
    {
        const auto utc = now_utc();
        return utc ? Expected<fnd_dur>{fnd_dur::from_seconds(utc.value().unix_seconds)}
                   : fail(utc.error().code());
    }
    return (kind == ClockKind::Monotonic || kind == ClockKind::BootTimeIncludingSleep ||
            kind == ClockKind::ProcessCpu || kind == ClockKind::ThreadCpu)
               ? now_process_cpu()
               : fail(StatusCode::InvalidArgument);
}
Status SystemClock::set_utc(const UtcTimestamp& timestamp) noexcept
{
    struct timespec ts
    {
    };
    if (::clock_gettime(CLOCK_REALTIME, &ts) == 0)
        runtime().utc_offset_sec.store(timestamp.unix_seconds -
                                           static_cast<std::int64_t>(ts.tv_sec),
                                       std::memory_order_release);
    return Status::ok();
}

Expected<HandleDescriptorInfo> BorrowedHandle::inspect() const noexcept
{
    auto& rt = runtime();
    ScopedLock g(rt.lock);
    auto* s = lookup_locked(rt, raw_);
    return s ? Expected<HandleDescriptorInfo>{HandleDescriptorInfo{raw_, s->object_id, s->kind,
                                                                   s->rights}}
             : fail(StatusCode::InvalidHandle);
}
Expected<DescriptorHandle> BorrowedHandle::duplicate(HandleRights att) const noexcept
{
    auto& rt = runtime();
    ScopedLock g(rt.lock);
    auto* src = lookup_locked(rt, raw_);
    if (!src)
        return fail(StatusCode::InvalidHandle);
    if (!att.is_attenuation_of(src->rights))
        return fail(StatusCode::InsufficientRights);
    const auto eff = (att == HandleRights::same_rights()) ? src->rights : att;
    const auto h = alloc_slot_locked(rt, src->object_id, src->kind, eff, src->ref_count + 1U,
                                     src->wait_set, src->shm);
    if (h == kInvalidRawHandle)
        return fail(StatusCode::OutOfMemory);
    ++src->ref_count;
    return DescriptorHandle::adopt_raw(h);
}
Status DescriptorHandle::close_raw_handle(RawHandleValue raw) noexcept
{
    auto& rt = runtime();
    HostWaitSetState* ws_del = nullptr;
    HostSharedMemoryState* shm_del = nullptr;
    {
        ScopedLock g(rt.lock);
        auto* s = lookup_locked(rt, raw);
        if (!s)
            return StatusCode::InvalidHandle;
        const auto id = s->object_id;
        auto* ws = s->wait_set;
        auto* shm = s->shm;
        *s = HostHandleSlot{.generation = s->generation};
        bool alive = false;
        for (const auto& o : rt.slots)
            if (o.occupied && o.object_id == id)
            {
                alive = true;
                break;
            }
        if (!alive)
        {
            ws_del = ws;
            if (shm)
                shm->handles_closed = true, shm_del = shm->map_ref_count ? nullptr : shm;
        }
    }
    free_obj(ws_del);
    free_shm(shm_del);
    return Status::ok();
}
Expected<DescriptorHandle> DescriptorHandle::replace_rights(HandleRights att) && noexcept
{
    auto dup = borrow().duplicate(att);
    if (dup)
        (void)reset();
    return dup;
}
Status DescriptorHandle::attenuate_in_place(HandleRights att) noexcept
{
    auto rep = std::move(*this).replace_rights(att);
    if (!rep)
        return rep.error();
    *this = std::move(rep).value();
    return Status::ok();
}

Expected<WaitSet> WaitSet::create() noexcept
{
    void* raw = std::calloc(1U, sizeof(HostWaitSetState));
    if (!raw)
        return fail(StatusCode::OutOfMemory);
    auto* ws = ::new (raw) HostWaitSetState{};
    const auto rights = HandleRights{HandleRight::Wait} | HandleRights{HandleRight::Signal} |
                        HandleRights{HandleRight::Inspect} | HandleRights{HandleRight::Control};
    auto& rt = runtime();
    ScopedLock g(rt.lock);
    const auto h = alloc_slot_locked(rt, KernelObjectId{rt.next_object_id++}, ObjectKind::WaitSet,
                                     rights, 1U, ws, nullptr);
    return (h == kInvalidRawHandle) ? (free_obj(ws), fail(StatusCode::OutOfMemory))
                                    : Expected<WaitSet>{WaitSet{DescriptorHandle::adopt_raw(h)}};
}
Status WaitSet::attach(BorrowedHandle target, std::uint64_t key, SignalMask sig,
                       WaitTriggerMode mode) const noexcept
{
    if (!is_valid() || !target.is_valid())
        return StatusCode::InvalidHandle;
    auto& rt = runtime();
    ScopedLock g(rt.lock);
    auto* ws = find_ws_locked(rt, handle_.raw_value());
    if (!ws)
        return StatusCode::InvalidHandle;
    HostWaitWatch* free_w = nullptr;
    for (auto& w : ws->watches)
    {
        if (w.occupied && (w.target == target.raw_value() || w.key == key))
            return w = HostWaitWatch{true, target.raw_value(), key, sig, mode}, Status::ok();
        if (!w.occupied && !free_w)
            free_w = &w;
    }
    if (!free_w)
        return StatusCode::OutOfMemory;
    return *free_w = HostWaitWatch{true, target.raw_value(), key, sig, mode}, Status::ok();
}
Status WaitSet::detach(BorrowedHandle target) const noexcept
{
    return (!is_valid() || !target.is_valid())
               ? StatusCode::InvalidHandle
               : detach_watch(handle_.raw_value(), target.raw_value(), 0U, false);
}
Status WaitSet::detach_by_key(std::uint64_t key) const noexcept
{
    return detach_watch(handle_.raw_value(), kInvalidRawHandle, key, true);
}
Status WaitSet::post_pulse(std::uint64_t key, std::uint16_t code, std::uint32_t val) const noexcept
{
    auto& rt = runtime();
    ScopedLock g(rt.lock);
    auto* ws = find_ws_locked(rt, handle_.raw_value());
    if (!ws)
        return StatusCode::InvalidHandle;
    ReadyEvent ev{};
    ev.registration_key = key;
    ev.observed_signals = SignalMask{WaitSignal::Readable};
    ev.pulse_code = code;
    ev.pulse_value = val;
    return ws->pulse_queue.try_push(ev) ? Status::ok() : StatusCode::QueueFull;
}
Expected<std::size_t> WaitSet::wait(std::span<ReadyEvent> out, Deadline dl) const noexcept
{
    const Deadline eff = dl.is_infinite()
                             ? Deadline::after(SystemClock::now_monotonic(),
                                               fnd_dur::from_nanoseconds(kInfWaitMaxNs))
                             : dl;
    auto& rt = runtime();
    for (;;)
    {
        {
            ScopedLock g(rt.lock);
            auto* ws = find_ws_locked(rt, handle_.raw_value());
            if (!ws)
                return fail(StatusCode::InvalidHandle);
            std::size_t n = 0U;
            while (n < out.size() && ws->pulse_queue.try_pop(out[n]))
                ++n;
            if (n > 0U)
                return n;
        }
        const auto now = SystemClock::now_monotonic();
        if (eff.is_expired(now))
            return fail(StatusCode::TimedOut);
        const auto rem = eff.absolute_nanoseconds() - now.nanoseconds();
        const auto sl = (rem < kPollSliceNs) ? rem : kPollSliceNs;
        const struct timespec req
        {
            static_cast<time_t>(sl / 1'000'000'000ULL), static_cast<long>(sl % 1'000'000'000ULL)
        };
        (void)::nanosleep(&req, nullptr);
    }
}

Expected<SharedMemory> SharedMemory::create(std::size_t size, MemoryPlacement pl, SharedMemoryFlags,
                                            MemoryCachePolicy cp) noexcept
{
    if (size == 0U)
        return fail(StatusCode::InvalidArgument);
    auto* buf = static_cast<std::uint8_t*>(std::calloc(1U, ((size + 63U) / 64U) * 64U));
    void* raw = buf ? std::calloc(1U, sizeof(HostSharedMemoryState)) : nullptr;
    if (!buf || !raw)
        return std::free(buf), fail(StatusCode::OutOfMemory);
    auto* shm = ::new (raw) HostSharedMemoryState{buf, size, pl, cp, false, false, 0U};
    auto& rt = runtime();
    ScopedLock g(rt.lock);
    const auto h =
        alloc_slot_locked(rt, KernelObjectId{rt.next_object_id++}, ObjectKind::SharedMemory,
                          HandleRights::default_memory_rights(), 1U, nullptr, shm);
    return (h == kInvalidRawHandle)
               ? (free_shm(shm), fail(StatusCode::OutOfMemory))
               : Expected<SharedMemory>{SharedMemory{DescriptorHandle::adopt_raw(h), size, pl}};
}
Expected<MemorySystemGeometry> SharedMemory::query_geometry() noexcept
{
    return MemorySystemGeometry{4096U, 0x42000000U, 0x3C000000U, 2048U, 142U};
}
Status SharedMemory::unpin_dma_handle(BorrowedHandle h) noexcept
{
    auto& rt = runtime();
    ScopedLock g(rt.lock);
    auto* s = lookup_locked(rt, h.raw_value());
    return (s && s->shm) ? (s->shm->dma_pinned = false, Status::ok()) : StatusCode::InvalidHandle;
}
Status SharedMemory::flush_cache_handle(BorrowedHandle h, CacheFlushMode, std::size_t,
                                        std::size_t) noexcept
{
    auto& rt = runtime();
    ScopedLock g(rt.lock);
    auto* s = lookup_locked(rt, h.raw_value());
    return (s && s->shm) ? Status::ok() : StatusCode::InvalidHandle;
}
Expected<MemoryMappedRegion> MemoryMappedRegion::map_handle(BorrowedHandle mem_h, std::size_t off,
                                                            std::size_t len, MapProtection prot,
                                                            MemoryMapFlags flags,
                                                            std::uintptr_t) noexcept
{
    if (prot.violates_write_xor_execute())
        return fail(StatusCode::WriteXorExecuteViolation);
    auto& rt = runtime();
    ScopedLock g(rt.lock);
    auto* s = lookup_locked(rt, mem_h.raw_value());
    if (!s || s->kind != ObjectKind::SharedMemory || !s->shm)
        return fail(StatusCode::InvalidHandle);
    if (off > s->shm->size_bytes || len > (s->shm->size_bytes - off) || len == 0U)
        return fail(StatusCode::OutOfRange);
    const auto base = reinterpret_cast<std::uintptr_t>(s->shm->buffer + off);
    for (auto& e : rt.mappings)
        if (!e.occupied)
            return e = HostMappingEntry{true, base, len, s->shm}, ++s->shm->map_ref_count,
                   Expected<MemoryMappedRegion>{
                       MemoryMappedRegion{base, len, prot, mem_h, off, flags}};
    return fail(StatusCode::OutOfMemory);
}
Status MemoryMappedRegion::unmap_raw_region(std::uintptr_t base, std::size_t len) noexcept
{
    auto& rt = runtime();
    HostSharedMemoryState* shm_del = nullptr;
    {
        ScopedLock g(rt.lock);
        for (auto& e : rt.mappings)
            if (e.occupied && e.base_addr == base && e.length_bytes == len)
            {
                auto* shm = e.shm;
                e = HostMappingEntry{};
                if (shm && shm->map_ref_count > 0U && --shm->map_ref_count == 0U &&
                    shm->handles_closed)
                    shm_del = shm;
                break;
            }
    }
    free_shm(shm_del);
    return Status::ok();
}
} // namespace gbx::api::system
