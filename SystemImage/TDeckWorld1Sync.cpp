// System image — nonblocking synchronization on the Core 0 event pump.
#include "TDeckStorageClock.hpp"
#include "TDeckWorld1.hpp"
#include "gbx/Api/System/SystemRuntimeHooks.hpp"
#include "gbx/Api/System/Timer.hpp"
#include <cstring>
namespace gbx::system_image
{
namespace
{
using api::system::JoinU64;
using foundation::Status;
using foundation::StatusCode;
Status Result64(std::uint64_t value, std::uintptr_t* low, std::uintptr_t* high) noexcept
{
    if (!low || !high)
        return StatusCode::InvalidArgument;
    *low = api::system::Lo32(value);
    *high = api::system::Hi32(value);
    return {};
}
Status Timer(World1Session& s, World1Object& obj, const World1Frame& f, std::uint64_t now,
             std::uintptr_t* low, std::uintptr_t* high) noexcept
{
    if (obj.object_type() != GBX_OBJ_TIMER)
        return StatusCode::WrongObjectType;
    if (f.syscall_number == GBX_SYSCALL_TIMER_CANCEL)
    {
        obj.cursor = obj.limit = 0;
        obj.update_signals(GBX_SIGNAL_EXPIRED, 0);
        return {};
    }
    if (f.syscall_number == GBX_SYSCALL_TIMER_ARM)
    {
        const auto period = JoinU64(f.arg3, f.arg4);
        if (f.flags > 1 || (f.flags && !period))
            return StatusCode::InvalidArgument;
        obj.cursor = std::max<std::uint64_t>(1, JoinU64(f.arg1, f.arg2));
        obj.limit = f.flags ? period : 0;
        obj.update_signals(GBX_SIGNAL_EXPIRED, 0);
        return {};
    }
    const auto remaining = obj.cursor > now ? obj.cursor - now : 0;
    const auto elapsed =
        obj.cursor && !remaining ? (obj.limit ? (now - obj.cursor) / obj.limit : 0) + 1U : 0U;
    if (!f.flags)
        return Result64(remaining, low, high);
    if (f.flags == 1)
    {
        auto* out = s.Buffer<api::system::TimerSnapshot>(f.arg1);
        if (!out)
            return StatusCode::InvalidVirtualAddress;
        *out = {};
        out->is_armed = obj.cursor != 0;
        out->is_periodic = obj.limit != 0;
        out->remaining =
            foundation::Duration::from_nanoseconds(static_cast<std::int64_t>(remaining));
        out->period = foundation::Duration::from_nanoseconds(static_cast<std::int64_t>(obj.limit));
        out->pending_expirations = elapsed;
        return {};
    }
    if (f.flags != 2)
        return StatusCode::InvalidArgument;
    if (!elapsed)
        return StatusCode::WouldBlock;
    if (auto st = Result64(elapsed, low, high); !st)
        return st;
    obj.cursor = obj.limit && elapsed <= (UINT64_MAX - obj.cursor) / obj.limit
                     ? obj.cursor + elapsed * obj.limit
                     : 0;
    obj.update_signals(GBX_SIGNAL_EXPIRED, 0);
    return {};
}
struct Watch
{
    GbxHandle handle{};
    std::uint32_t signals{};
    std::uint64_t key{};
    bool once{};
};
Status WatchList(World1Session& s, World1Object& obj, const World1Frame& f, std::uint64_t now,
                 std::uintptr_t* low, api::system::ReadyEvent* out) noexcept
{
    const auto op = f.syscall_number;
    std::uint8_t* empty = nullptr;
    for (std::size_t i = 0; i + sizeof(Watch) <= obj.bytes.size(); i += sizeof(Watch))
    {
        Watch w;
        auto* p = obj.bytes.data() + i;
        std::memcpy(&w, p, sizeof(w));
        if (!w.handle)
        {
            if (!empty)
                empty = p;
            continue;
        }
        if (op == GBX_SYSCALL_WAITSET_WAIT)
        {
            if (*low == f.arg2)
                break;
            auto target = s.handles.lookup_any(w.handle, GBX_RIGHT_WAIT);
            if (!target)
            {
                std::memset(p, 0, sizeof(w));
                continue;
            }
            auto& item = static_cast<World1Object&>(*target->object);
            if (item.object_type() == GBX_OBJ_TIMER && item.cursor && now >= item.cursor)
                item.update_signals(0, GBX_SIGNAL_EXPIRED);
            const auto bits = item.active_signals() & w.signals;
            if (!bits)
                continue;
            out[(*low)++] = {api::system::BorrowedHandle{w.handle},
                             api::system::SignalMask{bits},
                             static_cast<api::system::ObjectKind>(item.object_type()),
                             0,
                             0,
                             w.key,
                             foundation::MonotonicTime{now}};
            if (w.once)
                std::memset(p, 0, sizeof(w));
        }
        else if ((op == GBX_SYSCALL_WAITSET_REMOVE && f.flags) ? w.key == JoinU64(f.arg1, f.arg2)
                                                               : w.handle == f.arg1)
        {
            if (op == GBX_SYSCALL_WAITSET_REMOVE)
            {
                std::memset(p, 0, sizeof(w));
                return {};
            }
            empty = p;
            break;
        }
    }
    if (op == GBX_SYSCALL_WAITSET_WAIT)
        return *low ? Status{} : Status{StatusCode::WouldBlock};
    if (op == GBX_SYSCALL_WAITSET_REMOVE)
        return StatusCode::NotFound;
    if (!empty)
        return StatusCode::QuotaExceeded;
    const Watch w{static_cast<GbxHandle>(f.arg1), static_cast<std::uint32_t>(f.arg4),
                  JoinU64(f.arg2, f.arg3), f.flags != 0};
    std::memcpy(empty, &w, sizeof(w));
    return {};
}
Status WaitSet(World1Session& s, World1Object& obj, const World1Frame& f, std::uint64_t now,
               std::uintptr_t* low) noexcept
{
    if (obj.object_type() != GBX_OBJ_WAIT_SET)
        return StatusCode::WrongObjectType;
    if (f.syscall_number == GBX_SYSCALL_WAITSET_POST_PULSE)
    {
        if (!f.arg3 || f.arg3 > UINT16_MAX)
            return StatusCode::InvalidArgument;
        if (obj.limit)
            return StatusCode::QueueFull;
        obj.cursor = JoinU64(f.arg1, f.arg2);
        obj.limit =
            (static_cast<std::uint64_t>(f.arg3) << 32U) | static_cast<std::uint32_t>(f.arg4);
        return {};
    }
    auto* out = s.Buffer<api::system::ReadyEvent>(f.arg1, f.arg2);
    const auto op = f.syscall_number;
    if (op == GBX_SYSCALL_WAITSET_WAIT)
    {
        if (!out || !low || !f.arg2)
            return StatusCode::InvalidArgument;
        *low = 0;
        if (obj.limit)
        {
            *out = {{},
                    {},
                    {},
                    static_cast<std::uint16_t>(obj.limit >> 32U),
                    static_cast<std::uint32_t>(obj.limit),
                    obj.cursor,
                    foundation::MonotonicTime{now}};
            obj.limit = 0;
            *low = 1;
        }
    }
    else if (op == GBX_SYSCALL_WAITSET_ADD)
    {
        if (f.arg1 > UINT32_MAX || f.arg4 > UINT32_MAX)
            return StatusCode::InvalidArgument;
        if (f.flags > 1 || !f.arg4)
            return StatusCode::NotSupported;
        auto target = s.handles.lookup_any(f.arg1, GBX_RIGHT_WAIT);
        if (!target)
            return target.error();
    }
    return WatchList(s, obj, f, now, low, out);
}
Status Signal(World1Object& obj, const World1Frame& f, std::uintptr_t* low) noexcept
{
    if (f.flags == 1 || f.flags == 2)
    {
        const auto bits = obj.active_signals();
        if (low)
            *low = bits;
        if (f.flags == 1)
            return low ? Status{} : Status{StatusCode::InvalidArgument};
        if (!(bits & f.arg1))
            return StatusCode::WouldBlock;
        if (obj.object_type() == GBX_OBJ_EVENT && obj.limit)
            obj.update_signals(GBX_SIGNAL_READABLE, 0);
        return {};
    }
    if (f.flags || ((f.arg1 | f.arg2) & ~0x0F000001U))
        return StatusCode::InvalidArgument;
    auto* target = f.syscall_number == GBX_SYSCALL_OBJECT_SIGNAL_PEER ? obj.peer : &obj;
    if (!target)
        return StatusCode::PeerClosed;
    target->update_signals(f.arg1, f.arg2);
    return {};
}
} // namespace
Status TDeckWorld1::Synchronize(World1Session& s, const World1Frame& f, std::uintptr_t* low,
                                std::uintptr_t* high) noexcept
{
    const auto op = f.syscall_number;
    if (op == GBX_SYSCALL_EVENT_PAIR_CREATE)
        return Pair(s, GBX_OBJ_EVENT_PAIR, 0, low, high);
    if (op == GBX_SYSCALL_EVENT_CREATE || op == GBX_SYSCALL_SEMAPHORE_CREATE ||
        op == GBX_SYSCALL_TIMER_CREATE || op == GBX_SYSCALL_WAITSET_CREATE)
    {
        if (!low)
            return StatusCode::InvalidArgument;
        if (op == GBX_SYSCALL_SEMAPHORE_CREATE && (!f.arg1 || f.arg0 > f.arg1))
            return StatusCode::InvalidArgument;
        if (op == GBX_SYSCALL_TIMER_CREATE && f.arg0 > 1)
            return StatusCode::NotSupported;
        const auto type = op == GBX_SYSCALL_EVENT_CREATE     ? GBX_OBJ_EVENT
                          : op == GBX_SYSCALL_TIMER_CREATE   ? GBX_OBJ_TIMER
                          : op == GBX_SYSCALL_WAITSET_CREATE ? GBX_OBJ_WAIT_SET
                                                             : GBX_OBJ_SEMAPHORE;
        auto resource = Create(s, type);
        if (!resource)
            return StatusCode::HandleTableExhausted;
        auto& item = static_cast<World1Object&>(*resource);
        if (type == GBX_OBJ_SEMAPHORE)
        {
            item.cursor = f.arg0;
            item.limit = f.arg1;
        }
        if (type == GBX_OBJ_EVENT)
            item.limit = f.arg0;
        if ((type == GBX_OBJ_EVENT && f.arg1) || item.cursor)
            item.update_signals(0, GBX_SIGNAL_READABLE);
        auto h = s.handles.insert(std::move(resource),
                                  GBX_RIGHT_WAIT | GBX_RIGHT_INSPECT | GBX_RIGHT_CONTROL |
                                      GBX_RIGHT_DUPLICATE |
                                      (type == GBX_OBJ_EVENT ? GBX_RIGHT_SIGNAL : 0U));
        if (!h)
            return h.error();
        *low = *h;
        return {};
    }
    if (op >= GBX_SYSCALL_FUTEX_WAIT && op <= GBX_SYSCALL_FUTEX_REQUEUE)
        return StatusCode::NotSupported;
    if (f.arg0 > UINT32_MAX)
        return StatusCode::InvalidHandle;
    const bool signal = op == GBX_SYSCALL_OBJECT_SIGNAL || op == GBX_SYSCALL_OBJECT_SIGNAL_PEER;
    const auto rights = signal ? (f.flags ? GBX_RIGHT_WAIT : GBX_RIGHT_SIGNAL)
                        : (op == GBX_SYSCALL_SEMAPHORE_WAIT || op == GBX_SYSCALL_WAITSET_WAIT ||
                           op == GBX_SYSCALL_TIMER_QUERY)
                            ? GBX_RIGHT_WAIT
                            : GBX_RIGHT_CONTROL;
    auto h = s.handles.lookup_any(f.arg0, rights);
    if (!h)
        return h.error();
    auto& obj = static_cast<World1Object&>(*h->object);
    if (signal)
        return Signal(obj, f, low);
    const auto now = m_clock.RtcAdapter().ReadMonotonicRtcUs() * 1000ULL;
    if (op >= GBX_SYSCALL_TIMER_ARM && op <= GBX_SYSCALL_TIMER_QUERY)
        return Timer(s, obj, f, now, low, high);
    if (op >= GBX_SYSCALL_WAITSET_ADD && op <= GBX_SYSCALL_WAITSET_POST_PULSE)
        return WaitSet(s, obj, f, now, low);
    if (op != GBX_SYSCALL_SEMAPHORE_WAIT && op != GBX_SYSCALL_SEMAPHORE_POST)
        return StatusCode::NotSupported;
    if (obj.object_type() != GBX_OBJ_SEMAPHORE)
        return StatusCode::WrongObjectType;
    if (op == GBX_SYSCALL_SEMAPHORE_POST)
    {
        if (!f.arg1 || f.arg1 > obj.limit - obj.cursor)
            return StatusCode::OutOfRange;
        obj.cursor += f.arg1;
        obj.update_signals(0, GBX_SIGNAL_READABLE);
    }
    else
    {
        if (!obj.cursor)
            return StatusCode::WouldBlock;
        if (!--obj.cursor)
            obj.update_signals(GBX_SIGNAL_READABLE, 0);
    }
    return {};
}
} // namespace gbx::system_image
