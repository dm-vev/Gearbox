/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment (World1 System Services)
 * Module: GbxEnvironment (StorageMountService)
 * File:   StoragePersistenceCoordinator.cpp
 *
 * Implements dual-tier `/flash` + `/sd` path routing, mount-state gating,
 * automatic read-only fallback on repeated SD write faults, and clean eject.
 */

#include "gbx/Environment/StorageMountService/StoragePersistenceCoordinator.hpp"

namespace gbx::environment::storage_mount_service
{
namespace
{

using foundation::Expected;
using foundation::StaticString;
using foundation::Status;
using foundation::StatusCode;

} // namespace

StoragePersistenceCoordinator::StoragePersistenceCoordinator(IStorageFileAdapter& fileAdapter,
                                                             StorageMountConfig sdConfig) noexcept
    : m_adapter(fileAdapter)
    , m_sdBroker(sdConfig)
{
}

bool StoragePersistenceCoordinator::BuildFullPath(std::string_view root,
                                                  std::string_view relativePath,
                                                  StaticString<kMaxFullPathBytes>& outPath) noexcept
{
    while (!relativePath.empty() && relativePath.front() == '/')
    {
        relativePath.remove_prefix(1U);
    }
    if (relativePath.empty())
    {
        return outPath.assign(root);
    }
    return outPath.assign(root) && outPath.append_char('/') && outPath.append(relativePath);
}

Status StoragePersistenceCoordinator::InitializeFlashTier() noexcept
{
    const auto geom = m_adapter.QueryVolumeGeometry(kFlashRoot);
    if (!geom.has_value())
    {
        m_flashReady = false;
        return geom.error();
    }
    m_flashGeometry = geom.value();

    static constexpr std::string_view kFlashDirs[] = {"/flash/config", "/flash/clock",
                                                      "/flash/logs"};
    for (const std::string_view dir : kFlashDirs)
    {
        const Status mkSt = m_adapter.MakeDirectory(dir);
        if (!mkSt.is_ok() && mkSt.code() != StatusCode::AlreadyExists)
        {
            return mkSt;
        }
    }
    m_flashReady = true;
    return m_adapter.SyncVolume(kFlashRoot);
}

Status StoragePersistenceCoordinator::MountSdCard(bool readOnly) noexcept
{
    const auto geom = m_adapter.QueryVolumeGeometry(kSdRoot);
    if (!geom.has_value())
    {
        return geom.error();
    }
    if (const Status mtSt =
            m_sdBroker.Mount(geom.value().totalBytes, geom.value().freeBytes, readOnly);
        !mtSt.is_ok())
    {
        return mtSt;
    }
    if (!readOnly)
    {
        static constexpr std::string_view kSdDirs[] = {"/sd/notes", "/sd/pim", "/sd/files",
                                                       "/sd/logs"};
        for (const std::string_view dir : kSdDirs)
        {
            const Status mkSt = m_adapter.MakeDirectory(dir);
            if (!mkSt.is_ok() && mkSt.code() != StatusCode::AlreadyExists)
            {
                return mkSt;
            }
        }
        return m_adapter.SyncVolume(kSdRoot);
    }
    return Status::ok();
}

Status StoragePersistenceCoordinator::BeginSafeSdEject() noexcept
{
    return m_sdBroker.BeginSafeEject();
}

Status StoragePersistenceCoordinator::CompleteSafeSdEject() noexcept
{
    if (!m_sdBroker.CanSafelyEject())
    {
        return StatusCode::Busy;
    }
    const Status syncSt = m_adapter.SyncVolume(kSdRoot);
    const Status ejSt = m_sdBroker.CompleteSafeEject();
    return ejSt.is_ok() ? syncSt : ejSt;
}

Status StoragePersistenceCoordinator::NotifySdSurpriseRemoval() noexcept
{
    return m_sdBroker.ForceSurpriseRemoval();
}

Status StoragePersistenceCoordinator::WriteFlashAtomic(std::string_view relativePath,
                                                       std::span<const std::uint8_t> data) noexcept
{
    if (!m_flashReady)
    {
        return StatusCode::InvalidState;
    }
    StaticString<kMaxFullPathBytes> fullPath{};
    if (!BuildFullPath(kFlashRoot, relativePath, fullPath))
    {
        return StatusCode::PathTooLong;
    }
    return m_adapter.WriteFileAtomic(fullPath.view(), data);
}

Expected<std::size_t>
StoragePersistenceCoordinator::ReadFlash(std::string_view relativePath,
                                         std::span<std::uint8_t> outBuffer) noexcept
{
    if (!m_flashReady)
    {
        return foundation::unexpected(Status{StatusCode::InvalidState});
    }
    StaticString<kMaxFullPathBytes> fullPath{};
    if (!BuildFullPath(kFlashRoot, relativePath, fullPath))
    {
        return foundation::unexpected(Status{StatusCode::PathTooLong});
    }
    return m_adapter.ReadFile(fullPath.view(), outBuffer);
}

Status StoragePersistenceCoordinator::DeleteFlash(std::string_view relativePath) noexcept
{
    if (!m_flashReady)
    {
        return StatusCode::InvalidState;
    }
    StaticString<kMaxFullPathBytes> fullPath{};
    if (!BuildFullPath(kFlashRoot, relativePath, fullPath))
    {
        return StatusCode::PathTooLong;
    }
    return m_adapter.DeleteFile(fullPath.view());
}

bool StoragePersistenceCoordinator::FlashFileExists(std::string_view relativePath) noexcept
{
    StaticString<kMaxFullPathBytes> fullPath{};
    return m_flashReady && BuildFullPath(kFlashRoot, relativePath, fullPath) &&
           m_adapter.FileExists(fullPath.view());
}

Status StoragePersistenceCoordinator::EnsureFlashDirectory(std::string_view relativePath) noexcept
{
    if (!m_flashReady)
    {
        return StatusCode::InvalidState;
    }
    StaticString<kMaxFullPathBytes> fullPath{};
    if (!BuildFullPath(kFlashRoot, relativePath, fullPath))
    {
        return StatusCode::PathTooLong;
    }
    return m_adapter.MakeDirectory(fullPath.view());
}

Status StoragePersistenceCoordinator::WriteSdAtomic(std::string_view relativePath,
                                                    std::span<const std::uint8_t> data) noexcept
{
    if (const Status acq = m_sdBroker.AcquireHandle(true); !acq.is_ok())
    {
        return acq;
    }
    StaticString<kMaxFullPathBytes> fullPath{};
    if (!BuildFullPath(kSdRoot, relativePath, fullPath))
    {
        (void)m_sdBroker.ReleaseHandle(true);
        return StatusCode::PathTooLong;
    }
    const Status wrSt = m_adapter.WriteFileAtomic(fullPath.view(), data);
    (void)m_sdBroker.ReleaseHandle(true);
    if (!wrSt.is_ok())
    {
        if (wrSt.code() == StatusCode::MediaRemoved)
        {
            (void)m_sdBroker.ForceSurpriseRemoval();
        }
        else
        {
            (void)m_sdBroker.RecordWriteError();
        }
        return wrSt;
    }
    (void)RefreshSdFreeSpace();
    return Status::ok();
}

Expected<std::size_t>
StoragePersistenceCoordinator::ReadSd(std::string_view relativePath,
                                      std::span<std::uint8_t> outBuffer) noexcept
{
    if (const Status acq = m_sdBroker.AcquireHandle(false); !acq.is_ok())
    {
        return foundation::unexpected(acq);
    }
    StaticString<kMaxFullPathBytes> fullPath{};
    if (!BuildFullPath(kSdRoot, relativePath, fullPath))
    {
        (void)m_sdBroker.ReleaseHandle(false);
        return foundation::unexpected(Status{StatusCode::PathTooLong});
    }
    const auto rdRes = m_adapter.ReadFile(fullPath.view(), outBuffer);
    (void)m_sdBroker.ReleaseHandle(false);
    if (!rdRes.has_value() && rdRes.error().code() == StatusCode::MediaRemoved)
    {
        (void)m_sdBroker.ForceSurpriseRemoval();
    }
    return rdRes;
}

Status StoragePersistenceCoordinator::DeleteSd(std::string_view relativePath) noexcept
{
    if (const Status acq = m_sdBroker.AcquireHandle(true); !acq.is_ok())
    {
        return acq;
    }
    StaticString<kMaxFullPathBytes> fullPath{};
    if (!BuildFullPath(kSdRoot, relativePath, fullPath))
    {
        (void)m_sdBroker.ReleaseHandle(true);
        return StatusCode::PathTooLong;
    }
    const Status delSt = m_adapter.DeleteFile(fullPath.view());
    (void)m_sdBroker.ReleaseHandle(true);
    if (delSt.is_ok())
    {
        (void)RefreshSdFreeSpace();
    }
    return delSt;
}

bool StoragePersistenceCoordinator::SdFileExists(std::string_view relativePath) noexcept
{
    StaticString<kMaxFullPathBytes> fullPath{};
    return m_sdBroker.IsMounted() && BuildFullPath(kSdRoot, relativePath, fullPath) &&
           m_adapter.FileExists(fullPath.view());
}

Status StoragePersistenceCoordinator::EnsureSdDirectory(std::string_view relativePath) noexcept
{
    if (const Status acq = m_sdBroker.AcquireHandle(true); !acq.is_ok())
    {
        return acq;
    }
    StaticString<kMaxFullPathBytes> fullPath{};
    if (!BuildFullPath(kSdRoot, relativePath, fullPath))
    {
        (void)m_sdBroker.ReleaseHandle(true);
        return StatusCode::PathTooLong;
    }
    const Status mkSt = m_adapter.MakeDirectory(fullPath.view());
    (void)m_sdBroker.ReleaseHandle(true);
    return mkSt;
}

Status StoragePersistenceCoordinator::SyncAllMounted() noexcept
{
    Status st = m_flashReady ? m_adapter.SyncVolume(kFlashRoot) : Status::ok();
    if (m_sdBroker.IsMounted())
    {
        const Status sdSt = m_adapter.SyncVolume(kSdRoot);
        if (st.is_ok())
        {
            st = sdSt;
        }
    }
    return st;
}

Status StoragePersistenceCoordinator::RefreshSdFreeSpace() noexcept
{
    const auto geom = m_adapter.QueryVolumeGeometry(kSdRoot);
    if (!geom.has_value())
    {
        return geom.error();
    }
    return m_sdBroker.UpdateFreeSpace(geom.value().freeBytes);
}

} // namespace gbx::environment::storage_mount_service
