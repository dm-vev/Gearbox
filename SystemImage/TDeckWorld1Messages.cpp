// System image — bounded nonblocking channel and pulse delivery.
#include "TDeckStorageClock.hpp"
#include "TDeckWorld1.hpp"
#include <algorithm>
#include <cstring>

namespace gbx::system_image
{
namespace
{
using foundation::Status;
using foundation::StatusCode;
namespace ipc = api::ipc;
Status Send(World1Session& s, World1Object& sender, const World1Frame& f) noexcept
{
    if (!sender.peer)
        return StatusCode::PeerClosed;
    auto& dest = *sender.peer;
    if (f.arg5 || f.flags > 1)
        return StatusCode::NotSupported;
    const auto* header = s.Buffer<ipc::MessageHeader>(f.arg1);
    if (!header)
        return StatusCode::InvalidVirtualAddress;
    const auto msg = *header;
    if (auto st = msg.validate(dest.stats.max_queued_bytes); !st)
        return st;
    if (msg.handle_count)
        return StatusCode::InvalidArgument;
    if (dest.stats.queued_messages)
        return StatusCode::QueueFull;
    const auto* segments =
        f.flags ? s.Buffer<foundation::ConstScatterBuffer>(f.arg2, f.arg3) : nullptr;
    if (f.flags && (!segments || f.arg3 > 64))
        return StatusCode::InvalidArgument;
    std::size_t copied = 0;
    for (std::size_t i = 0; i < (segments ? f.arg3 : 1U); ++i)
    {
        const auto n = segments ? segments[i].length : f.arg3;
        if (!n)
            continue;
        const auto p = segments ? reinterpret_cast<std::uintptr_t>(segments[i].data) : f.arg2;
        const auto* data = s.Buffer<std::uint8_t>(p, n);
        if (!data || n > msg.payload_bytes - copied)
            return StatusCode::InvalidArgument;
        std::memcpy(dest.bytes.data() + copied, data, n);
        copied += n;
    }
    if (copied != msg.payload_bytes)
        return StatusCode::MalformedPayload;
    dest.header = msg;
    dest.stats.queued_bytes = msg.payload_bytes;
    dest.stats.queued_messages = 1;
    ++sender.stats.total_messages_sent;
    dest.update_signals(0, GBX_SIGNAL_READABLE);
    sender.update_signals(GBX_SIGNAL_WRITABLE, 0);
    return {};
}
Status Receive(World1Session& s, World1Object& obj, const World1Frame& f) noexcept
{
    if (f.flags == 0x10)
    {
        auto* out = s.Buffer<ipc::ChannelStats>(f.arg1);
        if (!out)
            return StatusCode::InvalidVirtualAddress;
        *out = obj.stats;
        out->peer_closed = !obj.peer;
        return {};
    }
    if (f.flags > 2U)
        return StatusCode::NotSupported;
    if (!obj.stats.queued_messages)
        return obj.peer ? StatusCode::WouldBlock : StatusCode::PeerClosed;
    auto* packet = s.Buffer<ipc::ReceivedChannelPacket>(f.arg1);
    if (!packet)
        return StatusCode::InvalidVirtualAddress;
    const auto size = obj.stats.queued_bytes;
    if (!f.flags && f.arg3 < size)
        return StatusCode::BufferTooSmall;
    const auto n = f.flags == 2 ? 0U : std::min<std::size_t>(size, f.arg3);
    if (n)
    {
        auto* dst = s.Buffer<std::uint8_t>(f.arg2, n);
        if (!dst)
            return StatusCode::InvalidVirtualAddress;
        std::memcpy(dst, obj.bytes.data(), n);
    }
    *packet = {};
    packet->header = obj.header;
    packet->sender_process_id = api::system::ProcessId{obj.owner};
    packet->actual_payload_bytes = size;
    packet->copied_payload_bytes = static_cast<std::uint32_t>(n);
    if (f.flags != 2)
    {
        obj.stats.queued_messages = obj.stats.queued_bytes = 0;
        ++obj.stats.total_messages_received;
        obj.update_signals(GBX_SIGNAL_READABLE, 0);
        if (obj.peer)
            obj.peer->update_signals(0, GBX_SIGNAL_WRITABLE);
    }
    return {};
}
Status Pulse(World1Session& s, World1Object& obj, const World1Frame& f) noexcept
{
    if (f.syscall_number == GBX_SYSCALL_CHANNEL_SEND_PULSE)
    {
        if (f.flags)
            return StatusCode::NotSupported;
        auto* input = s.Buffer<ipc::Pulse>(f.arg1);
        if (!input)
            return StatusCode::InvalidVirtualAddress;
        auto pulse = ipc::Pulse::make_user(input->code, input->value64, input->priority,
                                           ipc::PulseFlags{input->flags});
        if (!pulse)
            return pulse.error();
        if (obj.cursor == obj.limit)
            return StatusCode::QueueFull;
        pulse->sender_process_id = obj.owner;
        std::memcpy(obj.bytes.data() + obj.cursor * sizeof(ipc::Pulse), &*pulse,
                    sizeof(ipc::Pulse));
        ++obj.cursor;
        ++obj.stats.total_messages_sent;
        obj.update_signals(0, GBX_SIGNAL_READABLE);
        return {};
    }
    if (f.flags == 0x22U)
    {
        auto* out = s.Buffer<ipc::PulseQueueStats>(f.arg1);
        if (!out)
            return StatusCode::InvalidVirtualAddress;
        *out = {static_cast<std::uint32_t>(obj.limit), static_cast<std::uint32_t>(obj.cursor), 0U,
                obj.stats.total_messages_sent, obj.stats.total_messages_received};
        return {};
    }
    if (f.flags != 0x20 && f.flags != 0x21)
        return StatusCode::NotSupported;
    if (!obj.cursor)
        return StatusCode::WouldBlock;
    auto* out = s.Buffer<ipc::Pulse>(f.arg1);
    if (!out)
        return StatusCode::InvalidVirtualAddress;
    std::memcpy(out, obj.bytes.data(), sizeof(*out));
    std::memmove(obj.bytes.data(), obj.bytes.data() + sizeof(*out), --obj.cursor * sizeof(*out));
    ++obj.stats.total_messages_received;
    if (!obj.cursor)
        obj.update_signals(GBX_SIGNAL_READABLE, 0);
    return {};
}
} // namespace
Status TDeckWorld1::Pair(World1Session& s, GbxObjectType type, std::uint32_t maxBytes,
                         std::uintptr_t* low, std::uintptr_t* high) noexcept
{
    if (!low || !high || low == high)
        return StatusCode::InvalidArgument;
    auto a = Create(s, type);
    auto b = Create(s, type);
    if (!a || !b)
        return StatusCode::HandleTableExhausted;
    auto& left = static_cast<World1Object&>(*a);
    auto& right = static_cast<World1Object&>(*b);
    left.peer = &right;
    right.peer = &left;
    if (type == GBX_OBJ_CHANNEL)
    {
        left.stats.max_queued_messages = 1U;
        left.stats.max_queued_bytes = std::min<std::uint32_t>(maxBytes, left.bytes.size());
        right.stats = left.stats;
        left.update_signals(0, GBX_SIGNAL_WRITABLE);
        right.update_signals(0, GBX_SIGNAL_WRITABLE);
    }
    const auto rights = GBX_RIGHT_READ | GBX_RIGHT_WRITE | GBX_RIGHT_DUPLICATE | GBX_RIGHT_INSPECT |
                        GBX_RIGHT_WAIT | GBX_RIGHT_SIGNAL;
    auto first = s.handles.insert(std::move(a), rights);
    if (!first)
        return first.error();
    auto second = s.handles.insert(std::move(b), rights);
    if (!second)
    {
        (void)s.handles.close(*first);
        return second.error();
    }
    *low = *first;
    *high = *second;
    return {};
}
Status TDeckWorld1::Messages(World1Session& s, const World1Frame& f, std::uintptr_t* low,
                             std::uintptr_t* high) noexcept
{
    if (f.syscall_number == GBX_SYSCALL_CHANNEL_CREATE_PAIR)
    {
        ipc::ChannelOptions options{};
        if (f.arg0)
        {
            const auto* p = s.Buffer<ipc::ChannelOptions>(f.arg0);
            if (!p)
                return StatusCode::InvalidArgument;
            options = *p;
        }
        if (auto st = options.validate(); !st)
            return st;
        return Pair(s, GBX_OBJ_CHANNEL, options.max_queued_bytes(), low, high);
    }
    if (f.syscall_number == GBX_SYSCALL_PORT_CREATE)
    {
        if (!low || !f.arg0)
            return StatusCode::InvalidArgument;
        auto p = Create(s, GBX_OBJ_PORT);
        if (!p)
            return StatusCode::HandleTableExhausted;
        auto& port = static_cast<World1Object&>(*p);
        if (f.arg0 > port.bytes.size() / sizeof(ipc::Pulse))
            return StatusCode::QuotaExceeded;
        port.limit = f.arg0;
        auto handle =
            s.handles.insert(std::move(p), GBX_RIGHT_READ | GBX_RIGHT_WRITE | GBX_RIGHT_WAIT |
                                               GBX_RIGHT_INSPECT | GBX_RIGHT_DUPLICATE);
        if (!handle)
            return handle.error();
        *low = *handle;
        return {};
    }
    const bool receive = f.syscall_number == GBX_SYSCALL_CHANNEL_RECEIVE;
    if (!receive && f.syscall_number != GBX_SYSCALL_CHANNEL_SEND_PULSE &&
        f.syscall_number != GBX_SYSCALL_CHANNEL_SEND_ASYNC)
        return StatusCode::NotSupported;
    if (f.arg0 > UINT32_MAX)
        return StatusCode::InvalidHandle;
    auto h = s.handles.lookup_any(static_cast<GbxHandle>(f.arg0),
                                  receive ? GBX_RIGHT_READ : GBX_RIGHT_WRITE);
    if (!h)
        return h.error();
    auto& obj = static_cast<World1Object&>(*h->object);
    if (obj.object_type() == GBX_OBJ_PORT &&
        (receive || f.syscall_number == GBX_SYSCALL_CHANNEL_SEND_PULSE))
        return Pulse(s, obj, f);
    if (obj.object_type() != GBX_OBJ_CHANNEL || f.syscall_number == GBX_SYSCALL_CHANNEL_SEND_PULSE)
        return StatusCode::WrongObjectType;
    return receive ? Receive(s, obj, f) : Send(s, obj, f);
}
} // namespace gbx::system_image
