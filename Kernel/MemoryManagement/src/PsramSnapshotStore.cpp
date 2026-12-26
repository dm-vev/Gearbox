#include "gbx/Kernel/MemoryManagement/PsramPoolManager.hpp"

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
    const std::size_t payloadBudget = 16U + lease.byteSize;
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
        !writer.WriteU32(lease.pinned ? 1U : 0U).is_ok() ||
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
    const foundation::Status writeSt =
        callbacks.writeSnapshot(callbacks.context, std::string_view{pathBuf.data()},
                                scratch.subspan(payloadBudget, sealedLen.value()));
    if (!writeSt.is_ok())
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
    if (const foundation::Status pst = FormatStatePath(ownerId, pathBuf); !pst.is_ok())
    {
        return foundation::unexpected(pst);
    }
    const auto readLen =
        callbacks.readSnapshot(callbacks.context, std::string_view{pathBuf.data()}, scratch);
    if (!readLen.has_value())
    {
        return foundation::unexpected(readLen.error());
    }
    const auto payload = foundation::CheckpointEnvelope::Verify(
        kSnapshotMagic, kSnapshotSchemaVersion, scratch.subspan(0U, readLen.value()));
    if (!payload.has_value())
    {
        return foundation::unexpected(payload.error());
    }

    foundation::BinaryReader reader{payload.value()};
    const auto pidRes = reader.ReadU32();
    const auto quotaRes = reader.ReadU32();
    const auto sizeRes = reader.ReadU32();
    const auto pinnedRes = reader.ReadU32();
    if (!pidRes.has_value() || !quotaRes.has_value() || !sizeRes.has_value() ||
        !pinnedRes.has_value() || pidRes.value() != ownerId)
    {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::CheckpointCorrupt});
    }
    const std::size_t neededPages = PagesForBytes(sizeRes.value());
    const std::uint16_t startPage = FindContiguousRun(neededPages);
    if (startPage >= m_totalPages)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfMemory});
    }
    std::uint8_t* ptr = m_backingBase + (static_cast<std::size_t>(startPage) * kPageSizeBytes);
    const std::size_t backedBytes = neededPages * kPageSizeBytes;
    if (sizeRes.value() > backedBytes)
    {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::CheckpointCorrupt});
    }
    if (!reader.ReadBytes(std::span<std::uint8_t>{ptr, sizeRes.value()}).is_ok() ||
        !reader.IsAtEnd())
    {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::CheckpointCorrupt});
    }
    const auto arenaRes = m_arenaManager.CreateArena(ownerId, ptr, backedBytes, quotaRes.value());
    if (!arenaRes.has_value())
    {
        return foundation::unexpected(arenaRes.error());
    }
    SetPageRun(startPage, static_cast<std::uint16_t>(neededPages), true);
    m_leases[idx] = PsramAllocationLease{ownerId,
                                         startPage,
                                         static_cast<std::uint16_t>(neededPages),
                                         ptr,
                                         backedBytes,
                                         quotaRes.value(),
                                         nowTick,
                                         pinnedRes.value() != 0U,
                                         false,
                                         true};
    ++m_resumeCount;
    return arenaRes.value();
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
