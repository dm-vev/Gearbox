/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   StorageMountBroker.cpp
 *
 * Implementation of safe eject gating, handle accounting, read-only fault
 * fallback, and CRC-32 volume snapshot checksumming. Zero heap.
 */
#include "gbx/Environment/StorageMountService/StorageMountBroker.hpp"

#include <array>
#include <cstdint>

#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::environment::storage_mount_service
{

StorageMountBroker::StorageMountBroker(StorageMountConfig config) noexcept
    : m_config(config)
{
    if (m_config.criticalFreeBytesThreshold > m_config.lowFreeBytesThreshold)
    {
        m_config.criticalFreeBytesThreshold = m_config.lowFreeBytesThreshold;
    }
    if (m_config.maxWriteErrorsBeforeReadOnly == 0U)
    {
        m_config.maxWriteErrorsBeforeReadOnly = 1U;
    }
}

foundation::Status StorageMountBroker::Mount(std::uint64_t totalBytes, std::uint64_t freeBytes,
                                             bool requestReadOnly) noexcept
{
    if (m_state == MountState::MountedReadWrite || m_state == MountState::MountedReadOnly ||
        m_state == MountState::DrainingForEject)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (totalBytes == 0ULL || freeBytes > totalBytes)
    {
        return foundation::StatusCode::InvalidArgument;
    }

    m_generation += 1ULL;
    m_totalBytes = totalBytes;
    m_freeBytes = freeBytes;
    m_openHandles = 0U;
    m_dirtyWriters = 0U;
    m_writeErrorCount = 0U;
    m_readOnlyLocked = requestReadOnly;
    m_state = requestReadOnly ? MountState::MountedReadOnly : MountState::MountedReadWrite;
    m_spaceAlert = EvaluateSpaceAlert(freeBytes);
    return foundation::Status::ok();
}

foundation::Status StorageMountBroker::AcquireHandle(bool isWriter) noexcept
{
    if (m_state == MountState::DrainingForEject)
    {
        return foundation::StatusCode::Busy;
    }
    if (!IsMounted())
    {
        return foundation::StatusCode::MediaRemoved;
    }
    if (isWriter && m_state != MountState::MountedReadWrite)
    {
        return foundation::StatusCode::ReadOnlyFileSystem;
    }
    if (m_openHandles == UINT32_MAX || (isWriter && m_dirtyWriters == UINT32_MAX))
    {
        return foundation::StatusCode::QuotaExceeded;
    }
    m_openHandles += 1U;
    if (isWriter)
    {
        m_dirtyWriters += 1U;
    }
    return foundation::Status::ok();
}

foundation::Status StorageMountBroker::ReleaseHandle(bool isWriter) noexcept
{
    if (m_openHandles == 0U || (isWriter && m_dirtyWriters == 0U))
    {
        return foundation::StatusCode::InvalidState;
    }
    m_openHandles -= 1U;
    if (isWriter)
    {
        m_dirtyWriters -= 1U;
    }
    return foundation::Status::ok();
}

foundation::Status StorageMountBroker::UpdateFreeSpace(std::uint64_t freeBytes) noexcept
{
    if (!IsMounted() && m_state != MountState::DrainingForEject)
    {
        return foundation::StatusCode::MediaRemoved;
    }
    if (freeBytes > m_totalBytes)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_freeBytes = freeBytes;
    m_spaceAlert = EvaluateSpaceAlert(freeBytes);
    return foundation::Status::ok();
}

foundation::Expected<bool> StorageMountBroker::RecordWriteError() noexcept
{
    if (m_state != MountState::MountedReadWrite)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    if (m_writeErrorCount < UINT32_MAX)
    {
        m_writeErrorCount += 1U;
    }
    // Escalate permanently to read-only until unmount once write faults hit threshold.
    if (m_writeErrorCount >= m_config.maxWriteErrorsBeforeReadOnly)
    {
        m_readOnlyLocked = true;
        m_state = MountState::MountedReadOnly;
        return true;
    }
    return false;
}

foundation::Status StorageMountBroker::BeginSafeEject() noexcept
{
    if (!IsMounted())
    {
        return foundation::StatusCode::InvalidState;
    }
    m_state = MountState::DrainingForEject;
    return foundation::Status::ok();
}

foundation::Status StorageMountBroker::CancelEject() noexcept
{
    if (m_state != MountState::DrainingForEject)
    {
        return foundation::StatusCode::InvalidState;
    }
    m_state = m_readOnlyLocked ? MountState::MountedReadOnly : MountState::MountedReadWrite;
    return foundation::Status::ok();
}

foundation::Status StorageMountBroker::CompleteSafeEject() noexcept
{
    if (m_state != MountState::DrainingForEject)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (!CanSafelyEject())
    {
        return foundation::StatusCode::Busy;
    }
    m_generation += 1ULL;
    m_state = MountState::Ejected;
    ResetVolumeCounters();
    return foundation::Status::ok();
}

foundation::Status StorageMountBroker::Unmount() noexcept
{
    if (!IsMounted() && m_state != MountState::DrainingForEject)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (m_openHandles > 0U || m_dirtyWriters > 0U)
    {
        return foundation::StatusCode::Busy;
    }
    m_generation += 1ULL;
    m_state = MountState::Unmounted;
    ResetVolumeCounters();
    return foundation::Status::ok();
}

foundation::Status StorageMountBroker::ForceSurpriseRemoval() noexcept
{
    if (m_state == MountState::Unmounted || m_state == MountState::Ejected)
    {
        return foundation::StatusCode::InvalidState;
    }
    m_generation += 1ULL;
    m_state = MountState::Unmounted;
    ResetVolumeCounters();
    return foundation::Status::ok();
}

foundation::Status StorageMountBroker::ReportHardwareFault() noexcept
{
    m_generation += 1ULL;
    m_state = MountState::Faulted;
    ResetVolumeCounters();
    return foundation::Status::ok();
}

bool StorageMountBroker::IsMounted() const noexcept
{
    return m_state == MountState::MountedReadWrite || m_state == MountState::MountedReadOnly;
}

bool StorageMountBroker::CanSafelyEject() const noexcept
{
    return (IsMounted() || m_state == MountState::DrainingForEject) && m_openHandles == 0U &&
           m_dirtyWriters == 0U;
}

VolumeSnapshot StorageMountBroker::Snapshot() const noexcept
{
    return VolumeSnapshot{
        m_state,       m_spaceAlert,   m_generation,      m_totalBytes,     m_freeBytes,
        m_openHandles, m_dirtyWriters, m_writeErrorCount, CanSafelyEject(),
    };
}

std::uint32_t StorageMountBroker::SnapshotChecksum() const noexcept
{
    const VolumeSnapshot snap = Snapshot();
    std::array<std::uint8_t, 40U> buf{};
    foundation::BinaryWriter writer{buf};
    const bool ok =
        writer.WriteU8(static_cast<std::uint8_t>(snap.state)).is_ok() &&
        writer.WriteU8(static_cast<std::uint8_t>(snap.spaceAlert)).is_ok() &&
        writer.WriteU8(snap.safeToEject ? 1U : 0U).is_ok() &&
        writer.WriteU64(snap.generation).is_ok() && writer.WriteU64(snap.totalBytes).is_ok() &&
        writer.WriteU64(snap.freeBytes).is_ok() && writer.WriteU32(snap.openHandles).is_ok() &&
        writer.WriteU32(snap.dirtyWriters).is_ok() && writer.WriteU32(snap.writeErrorCount).is_ok();
    if (!ok)
    {
        return 0U;
    }
    return foundation::Crc32::Compute(writer.WrittenSpan());
}

SpaceAlertLevel StorageMountBroker::EvaluateSpaceAlert(std::uint64_t freeBytes) const noexcept
{
    if (freeBytes <= m_config.criticalFreeBytesThreshold)
    {
        return SpaceAlertLevel::Critical;
    }
    if (freeBytes <= m_config.lowFreeBytesThreshold)
    {
        return SpaceAlertLevel::Low;
    }
    return SpaceAlertLevel::Normal;
}

void StorageMountBroker::ResetVolumeCounters() noexcept
{
    m_totalBytes = 0ULL;
    m_freeBytes = 0ULL;
    m_openHandles = 0U;
    m_dirtyWriters = 0U;
    m_writeErrorCount = 0U;
    m_readOnlyLocked = false;
    m_spaceAlert = SpaceAlertLevel::Normal;
}

} // namespace gbx::environment::storage_mount_service
