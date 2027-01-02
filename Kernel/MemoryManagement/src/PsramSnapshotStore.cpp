/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Memory Management (World0)
 * Module: GbxKernelMemory
 * File:   PsramSnapshotStore.cpp
 *
 * CRC-32 sealed LRU suspend/resume of per-app PSRAM arenas to /sd/sys/state/<id>.bin.
 * Restores a valid TLSF arena header first and reserves saved allocation payload bytes
 * so user data survives Suspend -> Zeroize -> Resume without corrupting TLSF metadata.
 */
#include "gbx/Kernel/MemoryManagement/PsramPoolManager.hpp"

#include <algorithm>
#include <cstring>

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::kernel::memory
{

foundation::Status PsramPoolManager::FormatStatePath(GbxProcessId ownerId,
                                                     std::span<char> outPath) noexcept
{
    if (ownerId == 0U || outPath.size() < 24U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    foundation::BufferWriter writer{outPath};
    writer.write("/sd/sys/state/").write_u64(ownerId).write(".bin");
    return writer.truncated() ? foundation::StatusCode::BufferTooSmall : foundation::Status::ok();
}

foundation::Status PsramPoolManager::SuspendProcessToSd(GbxProcessId ownerId,
                                                        const StateSnapshotCallbacks& callbacks,
                                                        std::span<std::uint8_t> scratch) noexcept
{
    if (callbacks.writeSnapshot == nullptr)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const std::size_t idx = FindLeaseIndex(ownerId);
    if (idx == kMaxLeases || !m_leases[idx].active)
    {
        return foundation::StatusCode::NotFound;
    }
    PsramAllocationLease& lease = m_leases[idx];
    if (lease.byteSize > PagesForBytes(lease.hardQuotaBytes) * kPageSizeBytes)
        return foundation::StatusCode::CheckpointUnsupported;
    const AppPsramArena* arena = m_arenaManager.FindArena(ownerId);
    const std::uint32_t usedBytes = (arena != nullptr) ? arena->QueryStats().used_bytes : 0U;
    const std::size_t payloadBudget = 20U + lease.byteSize;
    const std::size_t minScratch =
        (payloadBudget * 2U) + foundation::CheckpointHeader::kEncodedBytes;
    if (scratch.size() < minScratch)
    {
        return foundation::StatusCode::BufferTooSmall;
    }

    foundation::BinaryWriter writer{scratch.subspan(0U, payloadBudget)};
    if (!writer.WriteU32(ownerId).is_ok() ||
        !writer.WriteU32(static_cast<std::uint32_t>(lease.hardQuotaBytes)).is_ok() ||
        !writer.WriteU32(static_cast<std::uint32_t>(lease.byteSize)).is_ok() ||
        !writer.WriteU32(usedBytes).is_ok() || !writer.WriteU32(lease.pinned ? 1U : 0U).is_ok() ||
        !writer.WriteBytes(std::span<const std::uint8_t>{lease.basePointer, lease.byteSize})
             .is_ok())
    {
        return foundation::StatusCode::BufferTooSmall;
    }

    const std::size_t sealedSpace = scratch.size() - payloadBudget;
    const auto sealedLen = foundation::CheckpointEnvelope::Seal(
        kSnapshotMagic, kSnapshotSchemaVersion, writer.WrittenSpan(),
        scratch.subspan(payloadBudget, sealedSpace));
    if (!sealedLen.has_value())
    {
        return sealedLen.error();
    }

    std::array<char, 48> pathBuf{};
    if (const foundation::Status pst = FormatStatePath(ownerId, pathBuf); !pst.is_ok())
    {
        return pst;
    }
    if (const foundation::Status writeSt =
            callbacks.writeSnapshot(callbacks.context, std::string_view{pathBuf.data()},
                                    scratch.subspan(payloadBudget, sealedLen.value()));
        !writeSt.is_ok())
    {
        return writeSt;
    }

    (void)m_arenaManager.DestroyArena(ownerId, true);
    SetPageRun(lease.firstPage, lease.pageCount, false);
    lease.basePointer = nullptr;
    lease.active = false;
    lease.suspended = true;
    ++m_suspendCount;
    return foundation::Status::ok();
}

namespace
{

[[nodiscard]] foundation::Status RestorePayloadIntoArena(AppPsramArena* arena, std::uint8_t* ptr,
                                                         std::span<const std::uint8_t> savedImage,
                                                         std::uint32_t usedBytes) noexcept
{
    if (usedBytes == 0U)
    {
        return foundation::Status::ok();
    }
    void* restoredBlk = arena->Allocate(usedBytes);
    if (restoredBlk == nullptr)
    {
        return foundation::StatusCode::OutOfMemory;
    }
    const auto blkOffset =
        static_cast<std::size_t>(reinterpret_cast<std::uint8_t*>(restoredBlk) - ptr);
    if (blkOffset < savedImage.size())
    {
        const std::size_t copyLen =
            std::min(static_cast<std::size_t>(usedBytes), savedImage.size() - blkOffset);
        std::memcpy(restoredBlk, savedImage.data() + blkOffset, copyLen);
    }
    return foundation::Status::ok();
}

struct SnapshotHeader
{
    std::uint32_t ownerId{0U};
    std::uint32_t quotaBytes{0U};
    std::uint32_t backedLen{0U};
    std::uint32_t usedBytes{0U};
    std::uint32_t pinned{0U};
};

[[nodiscard]] foundation::Expected<SnapshotHeader>
DecodeSnapshotHeader(foundation::BinaryReader& reader, GbxProcessId expectedOwner) noexcept
{
    const auto pidRes = reader.ReadU32();
    const auto quotaRes = reader.ReadU32();
    const auto sizeRes = reader.ReadU32();
    const auto usedRes = reader.ReadU32();
    const auto pinnedRes = reader.ReadU32();
    if (!pidRes || !quotaRes || !sizeRes || !usedRes || !pinnedRes || *pidRes != expectedOwner)
    {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::CheckpointCorrupt});
    }
    return SnapshotHeader{*pidRes, *quotaRes, *sizeRes, *usedRes, *pinnedRes};
}

} // namespace

foundation::Expected<AppPsramArena*>
PsramPoolManager::ResumeProcessFromSd(GbxProcessId ownerId, std::uint64_t nowTick,
                                      const StateSnapshotCallbacks& callbacks,
                                      std::span<std::uint8_t> scratch) noexcept
{
    if (!m_initialized || callbacks.readSnapshot == nullptr)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::size_t idx = FindLeaseIndex(ownerId);
    if (idx == kMaxLeases || !m_leases[idx].suspended)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
    }
    std::array<char, 48> pathBuf{};
    if (const auto pst = FormatStatePath(ownerId, pathBuf); !pst.is_ok())
    {
        return foundation::unexpected(pst);
    }
    const auto readLen = callbacks.readSnapshot(callbacks.context, pathBuf.data(), scratch);
    if (!readLen.has_value())
    {
        return foundation::unexpected(readLen.error());
    }
    const auto payload = foundation::CheckpointEnvelope::Verify(
        kSnapshotMagic, kSnapshotSchemaVersion, scratch.subspan(0U, *readLen));
    if (!payload.has_value())
    {
        return foundation::unexpected(payload.error());
    }
    foundation::BinaryReader reader{*payload};
    const auto hdr = DecodeSnapshotHeader(reader, ownerId);
    if (!hdr.has_value())
    {
        return foundation::unexpected(hdr.error());
    }
    const std::size_t neededPages = PagesForBytes(hdr->backedLen);
    const std::uint16_t startPage = FindContiguousRun(neededPages);
    if (startPage >= m_totalPages)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfMemory});
    }
    const std::size_t backedBytes = neededPages * kPageSizeBytes;
    if (hdr->backedLen > backedBytes || (payload->size() - reader.BytesRead()) != hdr->backedLen)
    {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::CheckpointCorrupt});
    }
    const auto savedImage = payload->subspan(reader.BytesRead(), hdr->backedLen);
    std::uint8_t* ptr = m_backingBase + (static_cast<std::size_t>(startPage) * kPageSizeBytes);
    const auto arenaRes = m_arenaManager.CreateArena(ownerId, ptr, backedBytes, hdr->quotaBytes);
    if (!arenaRes.has_value())
    {
        return foundation::unexpected(arenaRes.error());
    }
    if (const auto rSt = RestorePayloadIntoArena(*arenaRes, ptr, savedImage, hdr->usedBytes);
        !rSt.is_ok())
    {
        (void)m_arenaManager.DestroyArena(ownerId, true);
        return foundation::unexpected(rSt);
    }
    SetPageRun(startPage, static_cast<std::uint16_t>(neededPages), true);
    m_leases[idx] =
        PsramAllocationLease{ownerId, startPage,         static_cast<std::uint16_t>(neededPages),
                             ptr,     backedBytes,       hdr->quotaBytes,
                             nowTick, hdr->pinned != 0U, false,
                             true};
    ++m_resumeCount;
    return *arenaRes;
}

foundation::Expected<std::size_t>
PsramPoolManager::ReclaimLruForBytes(std::size_t requiredBytes, GbxProcessId protectedOwnerId,
                                     const StateSnapshotCallbacks& callbacks,
                                     std::span<std::uint8_t> scratch) noexcept
{
    const std::size_t neededPages = PagesForBytes(requiredBytes);
    std::size_t suspended = 0U;
    while (LargestFreeRunPages() < neededPages)
    {
        const std::size_t victimIdx = FindLruVictim(protectedOwnerId);
        if (victimIdx == kMaxLeases)
        {
            return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfMemory});
        }
        const GbxProcessId victimPid = m_leases[victimIdx].ownerId;
        if (const foundation::Status st = SuspendProcessToSd(victimPid, callbacks, scratch);
            !st.is_ok())
        {
            return foundation::unexpected(st);
        }
        ++suspended;
    }
    return suspended;
}

} // namespace gbx::kernel::memory
