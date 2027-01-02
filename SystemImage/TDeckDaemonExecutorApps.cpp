/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckDaemonExecutorApps.cpp
 *
 * World1 `.gbx` application launching, PSRAM-pressure LRU eviction, and
 * SD snapshot suspend/resume/kill lifecycle management.
 */

#include "TDeckDaemonExecutor.hpp"

namespace gbx::system_image
{
namespace
{

using foundation::Status;
using foundation::StatusCode;
using foundation::unexpected;

[[nodiscard]] bool IsSafePackageId(std::string_view id) noexcept
{
    if (id.empty() || id.size() > 31U || id.find("..") != std::string_view::npos)
    {
        return false;
    }
    for (const char ch : id)
    {
        const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                        (ch >= '0' && ch <= '9') || ch == '_' || ch == '-' || ch == '.';
        if (!ok)
        {
            return false;
        }
    }
    return true;
}

} // namespace

foundation::Expected<AppSlotSnapshot>
TDeckDaemonExecutor::LaunchGbxApplication(std::string_view appId, std::uint64_t nowMs) noexcept
{
    if (!IsSafePackageId(appId))
    {
        return unexpected(Status{StatusCode::InvalidArgument});
    }
    for (World1AppSlot& existing : m_apps)
    {
        if (existing.snap.state != AppSlotState::Empty && existing.snap.appId == appId)
        {
            if (existing.snap.state == AppSlotState::Suspended)
            {
                return ResumeApplication(existing.snap.processId, nowMs);
            }
            TouchApplication(existing.snap.processId, nowMs);
            return existing.snap;
        }
    }

    StorageReadContext readCtx{this, {}, {}, foundation::StaticString<31U>{appId}};
    if (!ResolveCandidate("/sd/apps/", appId, readCtx) &&
        !ResolveCandidate("/flash/apps/", appId, readCtx))
    {
        return unexpected(Status{StatusCode::NotFound});
    }
    // A missing execution port must never evict another process.
    if (!m_appTrampoline)
        return unexpected(Status{StatusCode::NotSupported});
    std::size_t idx = FindAppSlot(0U);
    // Select a victim without touching its gate or resources until the loader commits.
    if (idx >= kMaxAppSlots)
        idx = FindLruApp(true);
    if (idx >= kMaxAppSlots)
    {
        return unexpected(Status{StatusCode::QuotaExceeded});
    }

    return CommitAppLaunch(m_apps[idx], appId, readCtx, nowMs);
}

foundation::Expected<AppSlotSnapshot>
TDeckDaemonExecutor::CommitAppLaunch(World1AppSlot& slot, std::string_view appId,
                                     const StorageReadContext& readCtx,
                                     std::uint64_t nowMs) noexcept
{
    const GbxProcessId pid = AllocateAppPid();
    std::int32_t exitCode = 0;
    auto loaded = LoadIntoSlot(appId, pid, readCtx, m_appCapCeiling, slot.gate, slot.syscallTable,
                               exitCode, nowMs);
    for (std::size_t attempt = 0U; attempt < kMaxAppSlots && !loaded.has_value(); ++attempt)
    {
        const StatusCode err = loaded.error().code();
        // A rejected manifest or stack cannot be fixed by killing other apps.
        if (err != StatusCode::OutOfMemory || !EvictLruApp(nowMs))
        {
            break;
        }
        loaded = LoadIntoSlot(appId, pid, readCtx, m_appCapCeiling, slot.gate, slot.syscallTable,
                              exitCode, nowMs);
    }
    if (!loaded.has_value())
    {
        return unexpected(loaded.error());
    }
    if (exitCode != 0)
    {
        return unexpected(Status{StatusCode::ProcessFaulted});
    }

    const auto& info = loaded.value();
    if (!info.active)
    {
        AppSlotSnapshot finished{};
        finished.appId = readCtx.appId;
        finished.processId = pid;
        finished.lastExitCode = exitCode;
        ++m_appLaunchCount;
        return finished;
    }
    slot.gate.caller.capabilities = info.effectiveCapabilities;
    slot.snap = {pid,
                 AppSlotState::Running,
                 readCtx.appId,
                 readCtx.gbxPath,
                 nowMs,
                 nowMs,
                 info.contentHash64,
                 info.entryVirtualAddress,
                 info.codeBytes + info.dataBytes,
                 info.effectiveCapabilities,
                 exitCode,
                 false};
    ++m_appLaunchCount;
    return slot.snap;
}

Status TDeckDaemonExecutor::SuspendApplication(GbxProcessId processId, std::uint64_t nowMs) noexcept
{
    const std::size_t idx = FindAppSlot(processId);
    if (idx >= kMaxAppSlots || m_apps[idx].snap.state != AppSlotState::Running)
    {
        return StatusCode::NotFound;
    }
    // The arena snapshot format cannot restore relocated image pages or their MMU mappings.
    if (m_services.ImageLoader().FindLoaded(processId))
        return StatusCode::CheckpointUnsupported;
    if (!m_storageClock.Storage().CanWriteSd() || m_loaderScratch.empty())
    {
        return StatusCode::DeviceOffline;
    }
    const Status st =
        m_kernel.PsramPool().SuspendProcessToSd(processId, SnapshotHooks(), m_loaderScratch);
    if (st.is_ok())
    {
        m_apps[idx].gate.suspended = true;
        m_apps[idx].snap.state = AppSlotState::Suspended;
        m_apps[idx].snap.lastActiveMs = nowMs;
    }
    return st;
}

foundation::Expected<AppSlotSnapshot>
TDeckDaemonExecutor::ResumeApplication(GbxProcessId processId, std::uint64_t nowMs) noexcept
{
    const std::size_t idx = FindAppSlot(processId);
    if (idx >= kMaxAppSlots || m_apps[idx].snap.state != AppSlotState::Suspended)
    {
        return unexpected(Status{StatusCode::NotFound});
    }
    if (m_loaderScratch.empty())
    {
        return unexpected(Status{StatusCode::DeviceOffline});
    }
    auto arena = m_kernel.PsramPool().ResumeProcessFromSd(processId, nowMs, SnapshotHooks(),
                                                          m_loaderScratch);
    for (std::size_t attempt = 0U; attempt < kMaxAppSlots && !arena.has_value(); ++attempt)
    {
        const StatusCode err = arena.error().code();
        if ((err != StatusCode::OutOfMemory && err != StatusCode::QuotaExceeded) ||
            !EvictLruApp(nowMs))
        {
            break;
        }
        arena = m_kernel.PsramPool().ResumeProcessFromSd(processId, nowMs, SnapshotHooks(),
                                                         m_loaderScratch);
    }
    if (!arena.has_value())
    {
        return unexpected(arena.error());
    }
    m_apps[idx].gate.suspended = false;
    m_apps[idx].snap.state = AppSlotState::Running;
    m_apps[idx].snap.lastActiveMs = nowMs;
    return m_apps[idx].snap;
}

Status TDeckDaemonExecutor::KillApplication(GbxProcessId processId) noexcept
{
    const std::size_t idx = FindAppSlot(processId);
    if (!processId || idx >= kMaxAppSlots)
    {
        return StatusCode::NotFound;
    }
    Retire(processId);
    m_apps[idx] = World1AppSlot{};
    return Status::ok();
}

void TDeckDaemonExecutor::TouchApplication(GbxProcessId processId, std::uint64_t nowMs) noexcept
{
    if (const std::size_t idx = FindAppSlot(processId); processId && idx < kMaxAppSlots)
    {
        m_apps[idx].snap.lastActiveMs = nowMs;
        m_kernel.PsramPool().TouchProcess(processId, nowMs);
    }
}

void TDeckDaemonExecutor::SetApplicationPinned(GbxProcessId processId, bool pinned) noexcept
{
    if (const std::size_t idx = FindAppSlot(processId); processId && idx < kMaxAppSlots)
    {
        m_apps[idx].snap.pinned = pinned;
        m_kernel.PsramPool().SetProcessPinned(processId, pinned);
    }
}

foundation::Expected<AppSlotSnapshot>
TDeckDaemonExecutor::QueryApplication(GbxProcessId processId) const noexcept
{
    const std::size_t idx = FindAppSlot(processId);
    if (!processId || idx >= kMaxAppSlots)
    {
        return unexpected(Status{StatusCode::NotFound});
    }
    return m_apps[idx].snap;
}

std::size_t TDeckDaemonExecutor::FindLruApp(bool freeSlot) const noexcept
{
    std::size_t victim = kMaxAppSlots;
    for (std::size_t i = 0U; i < kMaxAppSlots; ++i)
    {
        const AppSlotSnapshot& a = m_apps[i].snap;
        if (a.state == AppSlotState::Empty || a.pinned ||
            (!freeSlot && a.state != AppSlotState::Running))
        {
            continue;
        }
        if (victim >= kMaxAppSlots)
        {
            victim = i;
            continue;
        }
        const bool preferSuspended = freeSlot && a.state == AppSlotState::Suspended &&
                                     m_apps[victim].snap.state != AppSlotState::Suspended;
        const bool sameTier = (!freeSlot || a.state == m_apps[victim].snap.state);
        if (preferSuspended || (sameTier && a.lastActiveMs < m_apps[victim].snap.lastActiveMs))
        {
            victim = i;
        }
    }
    return victim;
}

bool TDeckDaemonExecutor::EvictLruApp(std::uint64_t nowMs) noexcept
{
    const auto victim = FindLruApp(false);
    if (victim >= kMaxAppSlots)
    {
        return false;
    }
    const GbxProcessId pid = m_apps[victim].snap.processId;
    if (SuspendApplication(pid, nowMs).is_ok())
    {
        ++m_lruEvictions;
        return true;
    }
    const bool killed = KillApplication(pid).is_ok();
    m_lruEvictions += killed ? 1U : 0U;
    return killed;
}

} // namespace gbx::system_image
