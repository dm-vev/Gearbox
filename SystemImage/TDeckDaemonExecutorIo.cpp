/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckDaemonExecutorIo.cpp
 *
 * Storage/VFS path resolution, `.gbx` loader slot binding, SD snapshot hooks,
 * and per-slot `WorldCallGate` syscall dispatch bridge for `TDeckDaemonExecutor`.
 */

#include "TDeckDaemonExecutor.hpp"

#include <cstring>

#include "gbx/Foundation/Format.hpp"

namespace gbx::system_image
{
namespace
{

using foundation::Status;
using foundation::StatusCode;
using foundation::unexpected;

[[nodiscard]] bool JoinPath(std::span<char> dst, std::string_view a, std::string_view b,
                            std::string_view c = {}) noexcept
{
    foundation::BufferWriter writer{dst};
    writer.write(a).write(b).write(c);
    return !writer.truncated();
}

} // namespace

GbxStatus TDeckDaemonExecutor::HookSlotSyscall(void* ctx, const GbxSystemCallFrame* frame,
                                               std::uintptr_t* outValue0,
                                               std::uintptr_t* outValue1) noexcept
{
    if (ctx == nullptr || frame == nullptr)
    {
        return static_cast<GbxStatus>(StatusCode::InvalidArgument);
    }
    auto* gate = static_cast<GateSlotState*>(ctx);
    TDeckDaemonExecutor* self = gate->executor;
    if (self != nullptr && self->m_syscallBackend.invoke != nullptr)
    {
        return gate->callGate
            .DispatchCall(gate->caller, *frame, self->m_syscallBackend.invoke,
                          self->m_syscallBackend.context, outValue0, outValue1)
            .raw();
    }
    if (const Status auth = gate->callGate.AuthorizeCall(gate->caller, *frame); !auth.is_ok())
    {
        return auth.raw();
    }
    if (frame->syscall_number == GBX_SYSCALL_CLOCK_READ && outValue0 != nullptr && self != nullptr)
    {
        const std::uint64_t nowUs = self->m_storageClock.RtcAdapter().ReadMonotonicRtcUs();
        *outValue0 = static_cast<std::uintptr_t>(nowUs & 0xFFFFFFFFULL);
        if (outValue1 != nullptr)
        {
            *outValue1 = static_cast<std::uintptr_t>(nowUs >> 32U);
        }
        return static_cast<GbxStatus>(StatusCode::Ok);
    }
    return static_cast<GbxStatus>(StatusCode::NotSupported);
}

foundation::Expected<std::size_t>
TDeckDaemonExecutor::HookReadImage(void* ctx, std::string_view path,
                                   std::span<std::uint8_t> outBuffer) noexcept
{
    auto* rc = static_cast<StorageReadContext*>(ctx);
    if (!path.ends_with("/manifest.json"))
    {
        return rc->self->ReadFileAt(rc->gbxPath.view(), outBuffer);
    }
    if (!rc->manifestPath.empty())
    {
        return rc->self->ReadFileAt(rc->manifestPath.view(), outBuffer);
    }
    std::array<char, 160> buf{};
    foundation::BufferWriter writer{buf};
    writer.write("{\"id\":\"")
        .write(rc->appId.view())
        .write(
            "\",\"psram_quota_bytes\":131072,\"main_thread_stack_bytes\":8192,\"capabilities\":0}");
    if (writer.truncated() || writer.size() > outBuffer.size())
    {
        return unexpected(Status{StatusCode::BufferTooSmall});
    }
    std::memcpy(outBuffer.data(), buf.data(), writer.size());
    return writer.size();
}

kernel::memory::StateSnapshotCallbacks TDeckDaemonExecutor::SnapshotHooks() noexcept
{
    return {
        this,
        [](void* ctx, std::string_view path, std::span<const std::uint8_t> data) noexcept
        {
            return path.starts_with("/sd/") ? static_cast<TDeckDaemonExecutor*>(ctx)
                                                  ->m_storageClock.Storage()
                                                  .WriteSdAtomic(path.substr(4U), data)
                                            : StatusCode::InvalidArgument;
        },
        [](void* ctx, std::string_view path, std::span<std::uint8_t> out) noexcept
        {
            return path.starts_with("/sd/")
                       ? static_cast<TDeckDaemonExecutor*>(ctx)->m_storageClock.Storage().ReadSd(
                             path.substr(4U), out)
                       : unexpected(Status{StatusCode::InvalidArgument});
        }};
}

bool TDeckDaemonExecutor::FileExistsAt(std::string_view path) const noexcept
{
    auto& storage = m_storageClock.Storage();
    if (path.starts_with("/flash/"))
    {
        return storage.FlashFileExists(path.substr(7U));
    }
    return path.starts_with("/sd/") && storage.SdFileExists(path.substr(4U));
}

foundation::Expected<std::size_t>
TDeckDaemonExecutor::ReadFileAt(std::string_view path, std::span<std::uint8_t> dst) const noexcept
{
    auto& storage = m_storageClock.Storage();
    if (path.starts_with("/flash/"))
    {
        return storage.ReadFlash(path.substr(7U), dst);
    }
    return path.starts_with("/sd/") ? storage.ReadSd(path.substr(4U), dst)
                                    : unexpected(Status{StatusCode::NotFound});
}

std::size_t TDeckDaemonExecutor::FindAppSlot(GbxProcessId processId) const noexcept
{
    for (std::size_t i = 0U; i < kMaxAppSlots; ++i)
    {
        const bool isEmpty = (m_apps[i].snap.state == AppSlotState::Empty);
        if ((processId == 0U && isEmpty) ||
            (processId != 0U && !isEmpty && m_apps[i].snap.processId == processId))
        {
            return i;
        }
    }
    return kMaxAppSlots;
}

GbxProcessId TDeckDaemonExecutor::AllocateAppPid() noexcept
{
    for (std::size_t i = 0U; i < 1024U; ++i)
    {
        const GbxProcessId candidate = m_nextAppPid++;
        if (m_nextAppPid < 300U)
        {
            m_nextAppPid = 300U;
        }
        if (candidate != 0U && FindAppSlot(candidate) >= kMaxAppSlots)
        {
            return candidate;
        }
    }
    return 300U;
}

bool TDeckDaemonExecutor::ResolveCandidate(std::string_view root, std::string_view id,
                                           StorageReadContext& outCtx) const noexcept
{
    outCtx.manifestPath.clear();
    if (root.empty())
    {
        return false;
    }
    std::array<char, 64> gbx{};
    std::array<char, 64> mf{};
    if (id.empty())
    {
        if (!FileExistsAt(root) || !outCtx.gbxPath.assign(root))
        {
            return false;
        }
        if (root.ends_with("/app.gbx") &&
            JoinPath(mf, root.substr(0U, root.size() - 7U), "manifest.json") &&
            FileExistsAt(mf.data()))
        {
            (void)outCtx.manifestPath.assign(mf.data());
        }
        return true;
    }
    if (JoinPath(gbx, root, id, "/app.gbx") && FileExistsAt(gbx.data()))
    {
        (void)outCtx.gbxPath.assign(gbx.data());
        if (JoinPath(mf, root, id, "/manifest.json") && FileExistsAt(mf.data()))
        {
            (void)outCtx.manifestPath.assign(mf.data());
        }
        return true;
    }
    return JoinPath(gbx, root, id, ".gbx") && FileExistsAt(gbx.data()) &&
           outCtx.gbxPath.assign(gbx.data());
}

foundation::Expected<kernel::loader::LoadedGbxInstance>
TDeckDaemonExecutor::LoadIntoSlot(std::string_view id, GbxProcessId pid,
                                  const StorageReadContext& readCtx, GbxCapabilityMask ceiling,
                                  GateSlotState& gate, GbxSystemCallTableV1& outTable,
                                  std::int32_t& outExitCode, std::uint64_t nowMs) noexcept
{
    if (m_loaderScratch.size() <= kManifestScratchBytes)
    {
        return unexpected(Status{StatusCode::BufferTooSmall});
    }
    StorageReadContext mutableCtx = readCtx;
    // Fail-closed: bind GBX_CAP_NONE until LoadFromSd verifies manifest and package ceiling.
    outTable = InitGate(gate, pid, GBX_CAP_NONE);
    outExitCode = 0;
    const std::span<char> mfBuf{reinterpret_cast<char*>(m_loaderScratch.data()),
                                kManifestScratchBytes};
    auto loaded = m_services.ImageLoader().LoadFromSd(
        id, pid, GBX_HANDLE_INVALID, {&mutableCtx, &HookReadImage},
        m_loaderScratch.subspan(kManifestScratchBytes), mfBuf, outTable, ceiling, {}, nullptr,
        outExitCode, nowMs);
    if (loaded.has_value())
    {
        gate.caller.capabilities = loaded.value().effectiveCapabilities;
        if (m_appTrampoline != nullptr)
        {
            outExitCode = m_appTrampoline(loaded.value().entryVirtualAddress, &outTable, pid,
                                          GBX_HANDLE_INVALID);
            if (outExitCode != 0)
            {
                gate.caller.capabilities = GBX_CAP_NONE;
                m_services.ImageLoader().TeardownProcess(pid);
            }
        }
    }
    return loaded;
}

GbxSystemCallTableV1 TDeckDaemonExecutor::InitGate(GateSlotState& gate, GbxProcessId pid,
                                                   GbxCapabilityMask caps) noexcept
{
    gate = {this, kernel::core::WorldCallGate{},
            kernel::core::CallerContext{pid, static_cast<GbxThreadId>(pid),
                                        kernel::core::ExecutionWorld::kWorld1User, caps}};
    return {static_cast<std::uint32_t>(sizeof(GbxSystemCallTableV1)),
            GbxAbiVersion{GBX_ABI_VERSION_MAJOR, GBX_ABI_VERSION_MINOR, GBX_ABI_VERSION_PATCH, 0U},
            &gate, &HookSlotSyscall};
}

} // namespace gbx::system_image
