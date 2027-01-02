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
    auto* gate = ResolveGate(ctx);
    if (!gate || !gate->executor || !gate->session || !gate->caller.processId ||
        gate->session->identity.processId != gate->caller.processId || gate->session->exiting)
        return Status{StatusCode::InvalidState}.raw();
    if (gate->suspended)
        return Status{StatusCode::ProcessSuspended}.raw();
    auto& session = *gate->session;
    const auto valid = [&](const auto* p)
    {
        using T = std::remove_cvref_t<decltype(*p)>;
        return session.Buffer<T>(reinterpret_cast<std::uintptr_t>(p)) != nullptr;
    };
    if (!valid(frame) || (outValue0 && !valid(outValue0)) || (outValue1 && !valid(outValue1)))
        return Status{StatusCode::InvalidVirtualAddress}.raw();
    if (outValue0 && outValue0 == outValue1)
        return Status{StatusCode::InvalidArgument}.raw();

    auto* self = gate->executor;
    const auto backend = self->m_syscallBackend;
    const auto request = *frame;
    std::uintptr_t low{}, high{};
    auto* lo = outValue0 ? &low : nullptr;
    auto* hi = outValue1 ? &high : nullptr;
    void* context = backend.invoke == &DispatchWorld1 ? gate : backend.context;
    auto st = backend.invoke ? gate->callGate.DispatchCall(gate->caller, request, backend.invoke,
                                                           context, lo, hi)
                             : gate->callGate.AuthorizeCall(gate->caller, request);
    if (st && !backend.invoke)
        st = request.syscall_number == GBX_SYSCALL_CLOCK_READ
                 ? self->m_world->Clock(request, lo, hi)
                 : Status{StatusCode::NotSupported};
    if (ResolveGate(ctx) != gate)
        return Status{StatusCode::ProcessFaulted}.raw();
    if (session.exiting)
    {
        if (!gate->launching)
            self->Exit(gate->caller.processId);
        return st.raw();
    }
    if (st && outValue0)
        *outValue0 = low;
    if (st && outValue1)
        *outValue1 = high;
    return st.raw();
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
    return unexpected(Status{StatusCode::NotFound});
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
        const bool isEmpty =
            (m_apps[i].snap.state == AppSlotState::Empty && !m_apps[i].gate.launching);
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
    if (!m_world)
        return unexpected(Status{StatusCode::InvalidState});
    if (!m_appTrampoline)
        return unexpected(Status{StatusCode::NotSupported});
    if (readCtx.manifestPath.empty())
        return unexpected(Status{StatusCode::NotFound});
    StorageReadContext mutableCtx = readCtx;
    GateSlotState pending{};
    const auto table = InitGate(pending, pid, GBX_CAP_NONE);
    auto bind = [&]() noexcept -> void*
    {
        if (gate.caller.processId)
        {
            if (!KillApplication(gate.caller.processId))
                return nullptr;
            ++m_lruEvictions;
        }
        gate = pending;
        return RegisterGate(gate);
    };
    outExitCode = 0;
    const std::span<char> mfBuf{reinterpret_cast<char*>(m_loaderScratch.data()),
                                kManifestScratchBytes};
    const auto image = m_loaderScratch.subspan(kManifestScratchBytes);
    auto loaded = m_services.ImageLoader().LoadFromSd(
        id, pid, GBX_HANDLE_INVALID, {&mutableCtx, &HookReadImage}, image, mfBuf, table, ceiling,
        {}, nullptr, outExitCode, nowMs, bind);
    if (!loaded)
    {
        if (gate.caller.processId == pid)
            RevokeGate(gate);
        return loaded;
    }
    outTable = loaded->boundSyscallTable;
    gate.caller.capabilities = loaded->effectiveCapabilities;
    GbxCapabilityProfile profile{};
    std::memcpy(&profile,
                image.data() + offsetof(GbxPackageHeader, manifest) +
                    offsetof(GbxExecutableImageManifest, capabilities),
                sizeof(profile));
    profile.mask = gate.caller.capabilities;
    const auto* instance = m_services.ImageLoader().FindLoaded(pid);
    if (instance)
        gate.session = m_world->Start(*instance, profile);
    if (!gate.session)
    {
        Retire(pid);
        return unexpected(Status{StatusCode::QuotaExceeded});
    }
    gate.launching = true;
    outExitCode = m_appTrampoline(loaded->entryVirtualAddress, &outTable, pid, GBX_HANDLE_INVALID);
    if (!gate.session || gate.caller.processId != pid)
        return unexpected(Status{StatusCode::ProcessFaulted});
    gate.launching = false;
    if (gate.session->exiting || outExitCode)
    {
        if (gate.session->exiting)
            outExitCode = gate.session->exitCode;
        Retire(pid);
        if (outExitCode)
            return unexpected(Status{StatusCode::ProcessFaulted});
        return kernel::loader::LoadedGbxInstance{.processId = pid, .appId = loaded->appId};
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
            nullptr, &HookSlotSyscall};
}

} // namespace gbx::system_image
