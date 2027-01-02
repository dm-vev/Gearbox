// System image — authorized per-process dispatch, on the Core 0 executor.
#include "TDeckWorld1.hpp"
#include "TDeckStorageClock.hpp"
#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Kernel/Abi/Core/Clock.h"
#include "gbx/Kernel/Abi/Core/SystemInfo.h"
#include <cstring>

namespace gbx::system_image
{
using foundation::Status;
using foundation::StatusCode;

void World1Object::destroy_self() noexcept
{
    if (peer)
    {
        peer->peer = nullptr;
        peer->update_signals(GBX_SIGNAL_WRITABLE, GBX_SIGNAL_PEER_CLOSED);
    }
    if (router && fd)
        (void)router->Close(fd, owner);
    slot->reset();
}
TDeckWorld1::ObjectRef TDeckWorld1::Create(World1Session& session, GbxObjectType type) noexcept
{
    for (auto& slot : m_objects)
    {
        if (slot)
            continue;
        auto& object = slot.emplace(m_nextId++, type, session.identity.processId);
        object.slot = &slot;
        return ObjectRef::adopt(&object);
    }
    return {};
}
std::size_t TDeckWorld1::ObjectCount() const noexcept
{
    std::size_t count = 0;
    for (const auto& object : m_objects)
        count += object.has_value();
    return count;
}
std::size_t TDeckWorld1::HandleCount() const noexcept
{
    std::size_t count = 0;
    for (const auto& session : m_sessions)
        count += session.handles.active_count();
    return count;
}
World1Session* TDeckWorld1::Start(const kernel::loader::LoadedGbxInstance& image,
                                  const GbxCapabilityProfile& profile) noexcept
{
    for (auto& s : m_sessions)
    {
        if (s.identity.processId)
            continue;
        s.identity.processId = image.processId;
        s.identity.capabilities = profile;
        s.exiting = false;
        s.exitCode = 0;
        s.image = &image;
        return &s;
    }
    return nullptr;
}
void TDeckWorld1::Finish(GbxProcessId pid) noexcept
{
    for (auto& s : m_sessions)
    {
        if (!pid || s.identity.processId != pid)
            continue;
        s.image = nullptr;
        s.handles.close_all();
        (void)m_clock.Vfs().CloseAllForProcess(pid);
        s.identity = {};
        s.exiting = true;
        return;
    }
}
Status TDeckWorld1::Clock(const World1Frame& f, std::uintptr_t* low, std::uintptr_t* high) noexcept
{
    if (!low || f.flags)
        return StatusCode::InvalidArgument;
    std::uint64_t value{};
    if (f.arg0 == GBX_CLOCK_WALL_UTC)
        value = static_cast<std::uint64_t>(m_clock.NowUtc().unix_seconds);
    else if (f.arg0 == GBX_CLOCK_MONOTONIC || f.arg0 == GBX_CLOCK_BOOTTIME)
    {
        const auto ns = foundation::checked_mul<std::uint64_t>(
            m_clock.RtcAdapter().ReadMonotonicRtcUs(), 1000U);
        if (!ns)
            return StatusCode::OutOfRange;
        value = *ns;
    }
    else
        return StatusCode::NotSupported;
    *low = static_cast<std::uint32_t>(value);
    if (high)
        *high = static_cast<std::uint32_t>(value >> 32U);
    return {};
}

namespace
{
Status HandleOperation(World1Session& s, const World1Frame& f, std::uintptr_t* low) noexcept
{
    if (f.arg0 > UINT32_MAX || f.flags)
        return StatusCode::InvalidArgument;
    const auto raw = static_cast<GbxHandle>(f.arg0);
    if (f.syscall_number == GBX_SYSCALL_HANDLE_CLOSE ||
        f.syscall_number == GBX_SYSCALL_VFS_CLOSE_FD)
        return s.handles.close(raw);
    if (f.syscall_number == GBX_SYSCALL_HANDLE_INFO)
    {
        auto* out = s.Buffer<GbxHandleInfo>(f.arg1);
        if (!out)
            return StatusCode::InvalidVirtualAddress;
        auto info = s.handles.query_info(raw);
        if (!info)
            return info.error();
        *out = *info;
        return {};
    }
    if (!low || f.arg1 > UINT32_MAX)
        return StatusCode::InvalidArgument;
    const auto rights = static_cast<GbxHandleRights>(f.arg1);
    const auto h = f.syscall_number == GBX_SYSCALL_HANDLE_REPLACE
                       ? s.handles.replace(raw, rights)
                       : s.handles.duplicate(raw, rights);
    if (!h)
        return h.error();
    *low = *h;
    return {};
}
Status SystemInfo(World1Session& s, const World1Frame& f, std::uintptr_t* low,
                  std::uintptr_t* high) noexcept
{
    if (!f.arg0 && !low)
        return StatusCode::InvalidArgument;
    if (f.arg0)
    {
        auto* out = s.Buffer<GbxHardwareInfo>(f.arg0);
        if (!out)
            return StatusCode::InvalidVirtualAddress;
        *out = {sizeof(GbxHardwareInfo),
                {GBX_ABI_VERSION_MAJOR, GBX_ABI_VERSION_MINOR, GBX_ABI_VERSION_PATCH, 0},
                2,
                240,
                512U * 1024U,
                8U * 1024U * 1024U,
                16U * 1024U * 1024U,
                65536,
                320,
                240,
                "LilyGO T-Deck Plus"};
    }
    if (low)
        *low = GBX_ABI_VERSION_MAJOR;
    if (high)
        *high = s.identity.processId;
    return {};
}
} // namespace
Status TDeckWorld1::Invoke(World1Session& s, const World1Frame& f, std::uintptr_t* low,
                           std::uintptr_t* high) noexcept
{
    if (!s.identity.processId || s.exiting)
        return StatusCode::InvalidState;
    switch (f.syscall_number)
    {
    case GBX_SYSCALL_CLOCK_READ:
        return Clock(f, low, high);
    case GBX_SYSCALL_SYSTEM_INFO:
        return SystemInfo(s, f, low, high);
    case GBX_SYSCALL_HANDLE_CLOSE:
    case GBX_SYSCALL_HANDLE_INFO:
    case GBX_SYSCALL_HANDLE_REPLACE:
    case GBX_SYSCALL_HANDLE_DUPLICATE:
    case GBX_SYSCALL_VFS_CLOSE_FD:
        return HandleOperation(s, f, low);
    case GBX_SYSCALL_PROCESS_EXIT:
        s.exitCode = static_cast<std::int32_t>(f.arg0);
        s.exiting = true;
        return {};
    case GBX_SYSCALL_PROCESS_INFO:
        if (!low || f.arg0 != 0)
            return StatusCode::InvalidArgument;
        *low = s.identity.processId;
        if (high)
            *high = s.handles.active_count();
        return {};
    default:
        break;
    }
    switch (gbx_syscall_extract_domain(f.syscall_number))
    {
    case GBX_SYSCALL_DOMAIN_MESSAGING:
        return Messages(s, f, low, high);
    case GBX_SYSCALL_DOMAIN_VIRTUAL_FILE_SYSTEM:
        return Files(s, f, low, high);
    case GBX_SYSCALL_DOMAIN_SYNCHRONIZATION:
        return Synchronize(s, f, low, high);
    default:
        return StatusCode::NotSupported;
    }
}
} // namespace gbx::system_image
