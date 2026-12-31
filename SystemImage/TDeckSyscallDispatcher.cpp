/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckSyscallDispatcher.cpp
 * Real World1 syscall dispatcher behind `WorldCallGate::DispatchCall`.
 */

#include "TDeckSyscallDispatcher.hpp"

#include <cstring>

#include "gbx/Api/Security/CryptoBackendHook.hpp"
#include "gbx/Kernel/Abi/Messaging/MessageChannel.h"
#if defined(__XTENSA__)
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#endif

namespace gbx::system_image
{
namespace
{

namespace fnd = gbx::foundation;
namespace msg = gbx::kernel::messaging;

[[nodiscard]] std::uint32_t ReadHostTrngWord(std::uint64_t seed) noexcept
{
    std::uint64_t s = seed ^ 0x9E3779B97F4A7C15ULL;
    s ^= s << 13U;
    s ^= s >> 7U;
    s ^= s << 17U;
    return static_cast<std::uint32_t>(s & 0xFFFFFFFFULL);
}

[[nodiscard]] bool IsExecutableEsp32S3Address(std::uintptr_t addr) noexcept
{
    if (addr == 0U || (addr & 3U) != 0U)
    {
        return false;
    }
    return (addr >= 0x3C000000U && addr < 0x3D000000U) ||
           (addr >= 0x40370000U && addr < 0x403E0000U) ||
           (addr >= 0x42000000U && addr < 0x44000000U);
}

[[nodiscard]] msg::CallerIdentity SystemVfsIdentity() noexcept
{
    GbxCapabilityProfile caps{};
    caps.struct_size = sizeof(GbxCapabilityProfile);
    caps.mask = GBX_CAP_VFS_READ | GBX_CAP_VFS_WRITE | GBX_CAP_IPC_ENDPOINT_CONNECT;
    constexpr std::uint8_t kVfsAccess = GBX_CAP_SCOPE_ACCESS_READ | GBX_CAP_SCOPE_ACCESS_WRITE;
    caps.rules[0] = {GBX_SCOPE_VFS_PATH_PREFIX, kVfsAccess, 1U, "/"};
    caps.rule_count = 1U;
    return msg::CallerIdentity{1U, GBX_SECURITY_DOMAIN_SYSTEM, caps};
}

} // namespace

TDeckSyscallDispatcher::TDeckSyscallDispatcher(TDeckKernelRuntime& kernel,
                                               TDeckStorageClock& storageClock,
                                               TDeckKernelIpcBridge& ipcBridge,
                                               TDeckDaemonExecutor& daemonExec) noexcept
    : m_kernel(kernel)
    , m_storageClock(storageClock)
    , m_ipcBridge(ipcBridge)
    , m_daemonExec(daemonExec)
{
}

World1SyscallBackend TDeckSyscallDispatcher::MakeBackend() noexcept
{
    return World1SyscallBackend{this, &TDeckSyscallDispatcher::HookInvoke};
}

kernel::loader::AppLaunchFn TDeckSyscallDispatcher::MakeAppTrampoline() noexcept
{
    return &TDeckSyscallDispatcher::HostOrXtensaTrampoline;
}

GbxStatus TDeckSyscallDispatcher::HookInvoke(void* ctx, const GbxSystemCallFrame* frame,
                                             std::uintptr_t* outValue0,
                                             std::uintptr_t* outValue1) noexcept
{
    auto* self = static_cast<TDeckSyscallDispatcher*>(ctx);
    if (self == nullptr || frame == nullptr)
    {
        return static_cast<GbxStatus>(fnd::StatusCode::InvalidArgument);
    }
    return self->HandleCall(*frame, outValue0, outValue1);
}

std::int32_t TDeckSyscallDispatcher::HostOrXtensaTrampoline(std::uintptr_t entryAddr,
                                                            const GbxSystemCallTableV1* table,
                                                            GbxProcessId pid,
                                                            GbxHandle bootstrapChannel) noexcept
{
#if defined(__XTENSA__)
    if (!IsExecutableEsp32S3Address(entryAddr) || table == nullptr)
    {
        return -1;
    }
    using EntryFn = std::int32_t (*)(const GbxSystemCallTableV1*, GbxProcessId, GbxHandle);
    auto fn = reinterpret_cast<EntryFn>(entryAddr);
    return fn(table, pid, bootstrapChannel);
#else
    (void)IsExecutableEsp32S3Address(entryAddr);
    (void)table;
    (void)pid;
    (void)bootstrapChannel;
    return 0;
#endif
}

void FillEntropyBytes(std::uint8_t* dst, std::size_t len, std::uint64_t seedBase) noexcept
{
    const auto* backend = api::security::ActiveCryptoBackend();
    std::size_t off = 0U;
    while (off < len)
    {
        std::uint32_t w = ReadHostTrngWord(seedBase + off);
        if (backend != nullptr && backend->trngWordFn != nullptr)
        {
            (void)backend->trngWordFn(backend->context, &w);
        }
        const std::size_t chunk = ((len - off) < 4U) ? (len - off) : 4U;
        std::memcpy(dst + off, &w, chunk);
        off += chunk;
    }
}

GbxStatus TDeckSyscallDispatcher::HandleCall(const GbxSystemCallFrame& frame,
                                             std::uintptr_t* outValue0,
                                             std::uintptr_t* outValue1) noexcept
{
    ++m_syscallsHandled;
    const auto sc = frame.syscall_number;
    if (sc == GBX_SYSCALL_CLOCK_READ && outValue0 != nullptr)
    {
        const std::uint64_t val =
            (frame.arg0 == 1U)
                ? static_cast<std::uint64_t>(m_storageClock.NowUtc().unix_seconds > 0LL
                                                 ? m_storageClock.NowUtc().unix_seconds
                                                 : 0LL)
                : m_storageClock.RtcAdapter().ReadMonotonicRtcUs();
        *outValue0 = static_cast<std::uintptr_t>(val & 0xFFFFFFFFULL);
        if (outValue1 != nullptr)
        {
            *outValue1 = static_cast<std::uintptr_t>((sizeof(std::uintptr_t) > 4U) ? (val >> 32U)
                                                                                   : (val >> 32U));
        }
        return static_cast<GbxStatus>(fnd::StatusCode::Ok);
    }
    if (sc == GBX_SYSCALL_CLOCK_GET_TIMEZONE && outValue0 != nullptr)
    {
        *outValue0 = static_cast<std::uintptr_t>(
            static_cast<std::intptr_t>(m_storageClock.Clock().TimeZone().utc_offset_seconds / 60));
        return static_cast<GbxStatus>(fnd::StatusCode::Ok);
    }
    if (sc == GBX_SYSCALL_SYSTEM_INFO && outValue0 != nullptr)
    {
        *outValue0 = (static_cast<std::uintptr_t>(GBX_ABI_VERSION_MAJOR) << 16U) | 2U;
        if (outValue1 != nullptr)
        {
            *outValue1 = 0x54444B50U; // "TDKP"
        }
        return static_cast<GbxStatus>(fnd::StatusCode::Ok);
    }
    if (sc == GBX_SYSCALL_SYSTEM_MEMORY_STATS && outValue0 != nullptr)
    {
        const auto stats = m_kernel.PsramPool().Stats();
        *outValue0 = stats.freePages;
        if (outValue1 != nullptr)
        {
            *outValue1 = stats.totalPages;
        }
        return static_cast<GbxStatus>(fnd::StatusCode::Ok);
    }
    if (sc == GBX_SYSCALL_ENTROPY_READ && frame.arg0 != 0U && frame.arg1 > 0U && frame.arg1 <= 64U)
    {
        auto* dst = reinterpret_cast<std::uint8_t*>(frame.arg0);
        FillEntropyBytes(dst, frame.arg1, m_storageClock.RtcAdapter().ReadMonotonicRtcUs());
        return static_cast<GbxStatus>(fnd::StatusCode::Ok);
    }
    if (sc == GBX_SYSCALL_PROCESS_EXIT)
    {
        m_lastExitCode = static_cast<std::int32_t>(frame.arg0);
        return static_cast<GbxStatus>(fnd::StatusCode::Ok);
    }
    if (sc == GBX_SYSCALL_DIAG_LOG_WRITE && frame.arg0 != 0U && frame.arg1 > 0U &&
        frame.arg1 <= 128U)
    {
#if defined(__XTENSA__)
        bootloader::esp32s3::HardwareBringup::Instance().LogLine(
            std::string_view{reinterpret_cast<const char*>(frame.arg0), frame.arg1});
#endif
        return static_cast<GbxStatus>(fnd::StatusCode::Ok);
    }
    if (sc == GBX_SYSCALL_HANDLE_CLOSE ||
        (sc >= GBX_SYSCALL_VFS_OPEN && sc <= GBX_SYSCALL_VFS_CLOSE_FD))
    {
        return HandleVfsCall(frame, outValue0, outValue1);
    }
    return HandleIpcCall(frame, outValue0, outValue1);
}

GbxStatus TDeckSyscallDispatcher::HandleVfsCall(const GbxSystemCallFrame& frame,
                                                std::uintptr_t* outValue0,
                                                std::uintptr_t* outValue1) noexcept
{
    const auto caller = SystemVfsIdentity();
    auto& vfs = m_storageClock.Vfs();
    const auto sc = frame.syscall_number;
    if (sc == GBX_SYSCALL_HANDLE_CLOSE || sc == GBX_SYSCALL_VFS_CLOSE_FD)
    {
        const auto fd = static_cast<kernel::virtual_file_system::VfsDescriptor>(frame.arg0);
        return vfs.Close(fd, caller.processId).raw();
    }
    if (sc == GBX_SYSCALL_VFS_OPEN && frame.arg0 != 0U && frame.arg1 > 0U && outValue0 != nullptr)
    {
        const std::string_view path{reinterpret_cast<const char*>(frame.arg0), frame.arg1};
        const auto fd = vfs.Open(path, static_cast<std::uint32_t>(frame.arg2), caller);
        if (!fd.has_value())
        {
            return fd.error().raw();
        }
        *outValue0 = static_cast<std::uintptr_t>(fd.value());
        return static_cast<GbxStatus>(fnd::StatusCode::Ok);
    }
    if (sc == GBX_SYSCALL_VFS_READV && frame.arg1 != 0U && outValue0 != nullptr)
    {
        const auto fd = static_cast<kernel::virtual_file_system::VfsDescriptor>(frame.arg0);
        const auto n = vfs.Read(fd, caller.processId, static_cast<std::uint64_t>(frame.arg3),
                                std::span<std::uint8_t>{reinterpret_cast<std::uint8_t*>(frame.arg1),
                                                        static_cast<std::size_t>(frame.arg2)});
        if (!n.has_value())
        {
            return n.error().raw();
        }
        *outValue0 = n.value();
        return static_cast<GbxStatus>(fnd::StatusCode::Ok);
    }
    if (sc == GBX_SYSCALL_VFS_WRITEV && frame.arg1 != 0U && outValue0 != nullptr)
    {
        const auto fd = static_cast<kernel::virtual_file_system::VfsDescriptor>(frame.arg0);
        const auto n = vfs.Write(
            fd, caller.processId, static_cast<std::uint64_t>(frame.arg3),
            std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(frame.arg1),
                                          static_cast<std::size_t>(frame.arg2)});
        if (!n.has_value())
        {
            return n.error().raw();
        }
        *outValue0 = n.value();
        return static_cast<GbxStatus>(fnd::StatusCode::Ok);
    }
    if (sc == GBX_SYSCALL_VFS_STAT && frame.arg0 != 0U && frame.arg1 > 0U && outValue0 != nullptr)
    {
        const std::string_view path{reinterpret_cast<const char*>(frame.arg0), frame.arg1};
        const auto st = vfs.Stat(path, caller);
        if (!st.has_value())
        {
            return st.error().raw();
        }
        *outValue0 = static_cast<std::uintptr_t>(st->sizeBytes);
        if (outValue1 != nullptr)
        {
            *outValue1 = static_cast<std::uintptr_t>(st->type);
        }
        return static_cast<GbxStatus>(fnd::StatusCode::Ok);
    }
    if (sc == GBX_SYSCALL_VFS_CREATE_DIRECTORY && frame.arg0 != 0U && frame.arg1 > 0U)
    {
        return vfs.Mkdir({reinterpret_cast<const char*>(frame.arg0), frame.arg1}, caller).raw();
    }
    if (sc == GBX_SYSCALL_VFS_UNLINK && frame.arg0 != 0U && frame.arg1 > 0U)
    {
        return vfs.Unlink({reinterpret_cast<const char*>(frame.arg0), frame.arg1}, caller).raw();
    }
    if (sc == GBX_SYSCALL_VFS_SYNC && frame.arg0 != 0U && frame.arg1 > 0U)
    {
        return vfs.SyncMount({reinterpret_cast<const char*>(frame.arg0), frame.arg1}, caller).raw();
    }
    return static_cast<GbxStatus>(fnd::StatusCode::NotSupported);
}

GbxStatus TDeckSyscallDispatcher::HandleIpcCall(const GbxSystemCallFrame& frame,
                                                std::uintptr_t* outValue0,
                                                std::uintptr_t* outValue1) noexcept
{
    const auto caller = TDeckKernelIpcBridge::KernelServerIdentity();
    const auto sc = frame.syscall_number;
    if (sc == GBX_SYSCALL_BOOTSTRAP_ENDPOINT_LOOKUP && frame.arg0 != 0U && frame.arg1 > 0U &&
        outValue0 != nullptr)
    {
        const std::string_view name{reinterpret_cast<const char*>(frame.arg0), frame.arg1};
        const auto eid = m_kernel.Rpc().FindEndpoint(name, caller);
        if (!eid.has_value())
        {
            return eid.error().raw();
        }
        *outValue0 = static_cast<std::uintptr_t>(eid.value());
        return static_cast<GbxStatus>(fnd::StatusCode::Ok);
    }
    if (sc == GBX_SYSCALL_CHANNEL_SEND_RECEIVE && outValue0 != nullptr)
    {
        const auto eid = static_cast<msg::RpcEndpointId>(frame.arg0);
        const auto* reqPtr = reinterpret_cast<const std::uint8_t*>(frame.arg1);
        const auto reqLen = static_cast<std::size_t>(frame.arg2);
        auto* repPtr = reinterpret_cast<std::uint8_t*>(frame.arg3);
        const auto repCap = static_cast<std::size_t>(frame.arg4);
        const auto nowMs = m_storageClock.RtcAdapter().ReadMonotonicRtcUs() / 1000ULL;
        const auto now = fnd::MonotonicTime{nowMs * 1000000ULL};
        const auto tok = m_kernel.Rpc().BeginCall(
            eid, caller, m_syscallsHandled, 0U, std::span<const std::uint8_t>{reqPtr, reqLen},
            fnd::Deadline::after(now, fnd::Duration::from_milliseconds(200)));
        if (!tok.has_value())
        {
            return tok.error().raw();
        }
        m_ipcBridge.ServicePendingRpc(nowMs);
        const auto rep = m_kernel.Rpc().PollReply(tok.value(), caller.processId, now);
        if (!rep.has_value())
        {
            return rep.error().raw();
        }
        if (repPtr != nullptr && rep->payloadLength <= repCap)
        {
            std::memcpy(repPtr, rep->payload.data(), rep->payloadLength);
        }
        *outValue0 = rep->payloadLength;
        if (outValue1 != nullptr)
        {
            *outValue1 = static_cast<std::uintptr_t>(rep->status.raw());
        }
        return rep->status.raw();
    }
    if (sc == GBX_SYSCALL_SERVICE_HEARTBEAT)
    {
        const auto nowMs = m_storageClock.RtcAdapter().ReadMonotonicRtcUs() / 1000ULL;
        return m_daemonExec.RecordHeartbeat(static_cast<DaemonId>(frame.arg0), nowMs).raw();
    }
    return static_cast<GbxStatus>(fnd::StatusCode::NotSupported);
}

} // namespace gbx::system_image
