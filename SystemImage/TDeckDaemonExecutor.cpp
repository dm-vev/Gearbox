/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckDaemonExecutor.cpp
 *
 * Real per-daemon execution and tick-driven heartbeat supervision for all 14
 * OS daemons with external `.gbx` loading and live in-image service fallback.
 */

#include "TDeckDaemonExecutor.hpp"

namespace gbx::system_image
{
namespace
{

using foundation::Status;
using foundation::StatusCode;
using foundation::unexpected;

constexpr GbxCapabilityMask kBaseCaps = GBX_CAP_VFS_READ | GBX_CAP_VFS_WRITE |
                                        GBX_CAP_IPC_ENDPOINT_BIND | GBX_CAP_IPC_ENDPOINT_CONNECT |
                                        GBX_CAP_MEMORY_MAP_EXECUTABLE | GBX_CAP_USER_SERVICE_MASK;
constexpr GbxCapabilityMask kStorageCaps =
    kBaseCaps | GBX_CAP_FLASH_SYSTEM | GBX_CAP_VFS_RESOURCE_MANAGER;
constexpr GbxCapabilityMask kFlashCaps = kBaseCaps | GBX_CAP_FLASH_SYSTEM;
constexpr GbxCapabilityMask kDmaCaps = kBaseCaps | GBX_CAP_MEMORY_PIN_DMA;

struct DaemonMeta
{
    DaemonId id;
    std::string_view canonical;
    std::string_view alias;
    GbxCapabilityMask capabilities;
};

constexpr std::array<DaemonMeta, TDeckDaemonExecutor::kDaemonCount> kDaemonMeta{{
    {DaemonId::Init, "init", "init_watchd", kBaseCaps | GBX_CAP_PROCESS_SPAWN},
    {DaemonId::StorageMount, "storage_mount", "storaged", kStorageCaps},
    {DaemonId::SettingsBroker, "settings_broker", "settingsd", kFlashCaps},
    {DaemonId::PowerProfile, "power_profile", "powerd", kBaseCaps},
    {DaemonId::NotificationCenter, "notification_center", "notifyd", kBaseCaps},
    {DaemonId::PackageRegistry, "package_registry", "pkgd", kBaseCaps},
    {DaemonId::InputMethod, "input_method", "imed", kBaseCaps},
    {DaemonId::AudioMixer, "audio_mixer", "audiod", kDmaCaps},
    {DaemonId::Navigation, "navigation", "navd", kBaseCaps},
    {DaemonId::MeshRadio, "mesh_radio", "meshd", kBaseCaps},
    {DaemonId::NetworkManager, "network_manager", "netd", kBaseCaps},
    {DaemonId::CompanionSync, "companion_sync", "syncd", kBaseCaps},
    {DaemonId::SecurityVault, "security_vault", "vaultd", kFlashCaps},
    {DaemonId::DisplayCompositor, "display_compositor", "compositor", kDmaCaps},
}};

static_assert(kDaemonMeta[0U].id == DaemonId::Init);
static_assert(kDaemonMeta[13U].id == DaemonId::DisplayCompositor);

} // namespace

TDeckDaemonExecutor::TDeckDaemonExecutor(TDeckKernelRuntime& kernel,
                                         TDeckStorageClock& storageClock,
                                         TDeckLiveServices& services,
                                         std::span<std::uint8_t> loaderScratch) noexcept
    : m_kernel(kernel)
    , m_storageClock(storageClock)
    , m_services(services)
    , m_loaderScratch(loaderScratch)
{
    for (std::size_t i = 0U; i < kDaemonCount; ++i)
    {
        m_daemons[i].snap.id = kDaemonMeta[i].id;
    }
}

bool TDeckDaemonExecutor::ResolveDaemonId(std::string_view name, DaemonId& outId) noexcept
{
    for (const DaemonMeta& meta : kDaemonMeta)
    {
        if (meta.canonical == name || meta.alias == name)
        {
            outId = meta.id;
            return true;
        }
    }
    return false;
}

std::string_view TDeckDaemonExecutor::CanonicalDaemonName(DaemonId id) noexcept
{
    const auto idx = static_cast<std::size_t>(id);
    return (idx < kDaemonCount) ? kDaemonMeta[idx].canonical : std::string_view{};
}

environment::init_supervisor::DaemonIpcCallbacks
TDeckDaemonExecutor::MakeSupervisorCallbacks() noexcept
{
    return {this,
            [](void* ctx, std::string_view name, std::string_view path) noexcept
            {
                auto* self = static_cast<TDeckDaemonExecutor*>(ctx);
                return self->StartDaemon(name, path, self->m_lastTickMs);
            },
            [](void* ctx, std::string_view name) noexcept
            { return static_cast<TDeckDaemonExecutor*>(ctx)->StopDaemon(name); },
            [](void* ctx, std::string_view name) noexcept
            {
                const auto* self = static_cast<const TDeckDaemonExecutor*>(ctx);
                return self->PollHeartbeat(name, self->m_lastTickMs);
            }};
}

Status TDeckDaemonExecutor::StartDaemon(std::string_view name, std::string_view binaryPath,
                                        std::uint64_t nowMs) noexcept
{
    DaemonId id{};
    if (!ResolveDaemonId(name, id))
    {
        return StatusCode::NotFound;
    }
    const auto idx = static_cast<std::size_t>(id);
    DaemonSlot& slot = m_daemons[idx];
    const DaemonMeta& meta = kDaemonMeta[idx];
    if (slot.snap.mode != DaemonExecMode::Stopped)
    {
        if (auto st = StopDaemon(name); !st)
            return st;
    }

    StorageReadContext readCtx{this, {}, {}, foundation::StaticString<31U>{meta.canonical}};
    if (ResolveCandidate(binaryPath, {}, readCtx) ||
        ResolveCandidate("/flash/daemons/", meta.canonical, readCtx) ||
        ResolveCandidate("/sd/daemons/", meta.canonical, readCtx))
    {
        const auto pid = static_cast<GbxProcessId>(100U + idx);
        std::int32_t exitCode = 0;
        const auto loaded = LoadIntoSlot(meta.canonical, pid, readCtx, meta.capabilities, slot.gate,
                                         slot.syscallTable, exitCode, nowMs);
        if (loaded.has_value() && loaded->active && exitCode == 0)
        {
            const auto& info = loaded.value();
            slot.gate.caller.capabilities = info.effectiveCapabilities;
            slot.snap = {id,
                         DaemonExecMode::ExternalGbx,
                         pid,
                         nowMs,
                         nowMs,
                         0U,
                         slot.snap.restartCount + 1U,
                         0U,
                         info.contentHash64,
                         info.entryVirtualAddress,
                         info.effectiveCapabilities,
                         readCtx.gbxPath};
            return Status::ok();
        }
        ++m_externalLoadFailures;
        return loaded ? Status{StatusCode::ProcessFaulted} : loaded.error();
    }

    if (!m_inImageHooks.startService || !m_inImageHooks.pollService)
        return StatusCode::NotSupported;
    if (m_inImageHooks.startService != nullptr)
    {
        if (const Status st = m_inImageHooks.startService(m_inImageHooks.context, id, nowMs);
            !st.is_ok())
        {
            return st;
        }
    }
    if (!IsDaemonAlive(DaemonSlotSnapshot{id, DaemonExecMode::InImageService}, nowMs))
    {
        return StatusCode::DeviceOffline;
    }

    const auto pid = static_cast<GbxProcessId>(200U + idx);
    slot.syscallTable = InitGate(slot.gate, pid, meta.capabilities);
    slot.snap = {id,
                 DaemonExecMode::InImageService,
                 pid,
                 nowMs,
                 nowMs,
                 0U,
                 slot.snap.restartCount + 1U,
                 0U,
                 0ULL,
                 0U,
                 meta.capabilities,
                 {}};
    (void)slot.snap.loadedPath.append("in-image:");
    (void)slot.snap.loadedPath.append(meta.canonical);
    return Status::ok();
}

Status TDeckDaemonExecutor::StopDaemon(std::string_view name) noexcept
{
    DaemonId id{};
    if (!ResolveDaemonId(name, id))
    {
        return StatusCode::NotFound;
    }
    DaemonSlot& slot = m_daemons[static_cast<std::size_t>(id)];
    if (slot.snap.mode == DaemonExecMode::ExternalGbx && slot.snap.processId != 0U)
    {
        Retire(slot.snap.processId);
    }
    else if (slot.snap.mode == DaemonExecMode::InImageService &&
             m_inImageHooks.stopService != nullptr)
    {
        if (const auto st = m_inImageHooks.stopService(m_inImageHooks.context, id); !st)
            return st;
    }
    const std::uint32_t restarts = slot.snap.restartCount;
    slot = DaemonSlot{};
    slot.snap.id = id;
    slot.snap.restartCount = restarts;
    return Status::ok();
}

void TDeckDaemonExecutor::TickHeartbeats(std::uint64_t nowMs) noexcept
{
    m_lastTickMs = nowMs;
    for (DaemonSlot& slot : m_daemons)
    {
        DaemonSlotSnapshot& snap = slot.snap;
        if (snap.mode == DaemonExecMode::Stopped || nowMs < snap.lastHeartbeatMs)
        {
            continue;
        }
        if (snap.mode == DaemonExecMode::ExternalGbx)
        {
            if (nowMs - snap.lastHeartbeatMs > m_heartbeatTimeoutMs)
                ++snap.missedHeartbeats;
            continue;
        }
        if (IsDaemonAlive(snap, nowMs))
        {
            snap.lastHeartbeatMs = nowMs;
            ++snap.heartbeatCount;
        }
        else
        {
            ++snap.missedHeartbeats;
        }
    }
}

bool TDeckDaemonExecutor::PollHeartbeat(std::string_view name, std::uint64_t nowMs) const noexcept
{
    DaemonId id{};
    if (!ResolveDaemonId(name, id))
    {
        return false;
    }
    const DaemonSlotSnapshot& snap = m_daemons[static_cast<std::size_t>(id)].snap;
    return snap.mode != DaemonExecMode::Stopped && nowMs >= snap.lastHeartbeatMs &&
           (nowMs - snap.lastHeartbeatMs) <= m_heartbeatTimeoutMs && IsDaemonAlive(snap, nowMs);
}

Status TDeckDaemonExecutor::RecordHeartbeat(DaemonId id, std::uint64_t nowMs) noexcept
{
    const auto idx = static_cast<std::size_t>(id);
    if (idx >= kDaemonCount || m_daemons[idx].snap.mode == DaemonExecMode::Stopped ||
        nowMs < m_daemons[idx].snap.lastHeartbeatMs)
    {
        return StatusCode::NotFound;
    }
    m_daemons[idx].snap.lastHeartbeatMs = nowMs;
    ++m_daemons[idx].snap.heartbeatCount;
    return Status::ok();
}

foundation::Expected<DaemonSlotSnapshot>
TDeckDaemonExecutor::QueryDaemon(DaemonId id) const noexcept
{
    const auto idx = static_cast<std::size_t>(id);
    if (idx >= kDaemonCount)
    {
        return unexpected(Status{StatusCode::NotFound});
    }
    return m_daemons[idx].snap;
}

DaemonExecutorStats TDeckDaemonExecutor::Stats() const noexcept
{
    DaemonExecutorStats stats{};
    stats.externalLoadFailures = m_externalLoadFailures;
    if (m_world)
    {
        stats.openHandles = m_world->HandleCount();
        stats.liveObjects = m_world->ObjectCount();
    }
    stats.lruEvictions = m_lruEvictions;
    stats.appLaunchCount = m_appLaunchCount;
    for (const DaemonSlot& d : m_daemons)
    {
        stats.externalDaemons += (d.snap.mode == DaemonExecMode::ExternalGbx) ? 1U : 0U;
        stats.inImageDaemons += (d.snap.mode == DaemonExecMode::InImageService) ? 1U : 0U;
    }
    stats.daemonsRunning = stats.externalDaemons + stats.inImageDaemons;
    for (const World1AppSlot& a : m_apps)
    {
        stats.appsRunning += (a.snap.state == AppSlotState::Running) ? 1U : 0U;
        stats.appsSuspended += (a.snap.state == AppSlotState::Suspended) ? 1U : 0U;
    }
    return stats;
}

bool TDeckDaemonExecutor::IsDaemonAlive(const DaemonSlotSnapshot& snap,
                                        std::uint64_t nowMs) const noexcept
{
    if (snap.mode == DaemonExecMode::ExternalGbx)
    {
        return m_services.ImageLoader().FindLoaded(snap.processId) != nullptr &&
               m_kernel.PsramPool().FindLease(snap.processId) != nullptr;
    }
    if (m_inImageHooks.pollService != nullptr &&
        !m_inImageHooks.pollService(m_inImageHooks.context, snap.id, nowMs))
    {
        return false;
    }
    return (snap.id != DaemonId::StorageMount) || m_storageClock.IsFlashMounted();
}

} // namespace gbx::system_image
