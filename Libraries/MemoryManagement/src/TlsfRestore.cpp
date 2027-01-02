// Layer 1 — restore a single TLSF pool in place. Never follow serialized pointers.
#include "gbx/MemoryManagement/TlsfAllocator.hpp"
#include "gbx/MemoryManagement/TlsfBlockHeader.hpp"
#include <cstring>

namespace gbx::memory
{
foundation::Status TlsfAllocator::RestorePool(std::uint8_t* pool,
                                              std::span<const std::uint8_t> bytes,
                                              std::uint32_t used) noexcept
{
    using Ops = detail::TlsfBlockOps<BlockHeader>;
    constexpr auto header = Ops::kHeaderOverhead;
    constexpr auto corrupt = foundation::StatusCode::CheckpointCorrupt;
    foundation::ScopedLock guard(lock_);
    if (!pool || used > stats_.quota_bytes || stats_.used_bytes != 0 || !stats_.free_bytes)
        return corrupt;
    const auto address = reinterpret_cast<std::uintptr_t>(pool);
    const auto start = detail::AlignUpAddress(address, kMinimumAlignment) - address;
    if (start > bytes.size() || detail::AlignDownSize(bytes.size() - start, kMinimumAlignment) !=
                                    stats_.free_bytes + 2U * header)
        return corrupt;
    const auto end = start + stats_.free_bytes + header;
    // Validate the entire chain, including its sentinel, before touching any allocator state.
    auto offset = start;
    std::size_t total = 0;
    bool prevFree = false;
    while (true)
    {
        std::size_t flags{};
        std::memcpy(&flags, bytes.data() + offset + offsetof(BlockHeader, size_and_flags),
                    sizeof(flags));
        const auto length = flags & detail::kSizeMask;
        const bool free = flags & detail::kBlockFreeBit;
        if (prevFree != bool(flags & detail::kPrevPhysicalFreeBit) || (prevFree && free))
            return corrupt;
        if (offset == end)
        {
            if (length || free || total != used)
                return corrupt;
            break;
        }
        if (length < Ops::kMinPayloadBytes || length % kMinimumAlignment || end - offset < header ||
            length > end - offset - header)
            return corrupt;
        if (!free)
            total += length;
        prevFree = free;
        offset += header + length;
    }

    std::memcpy(pool, bytes.data(), bytes.size());
    first_level_bitmap_ = 0;
    second_level_bitmaps_.fill(0);
    blocks_ = {};
    stats_.free_bytes = 0;
    stats_.peak_used_bytes = stats_.used_bytes = used;
    BlockHeader* prev = nullptr;
    for (auto* block = reinterpret_cast<BlockHeader*>(pool + start);;
         block = Ops::NextPhysical(block))
    {
        block->prev_physical = prev;
        if (!Ops::BlockSize(block))
            break;
        if (Ops::IsFree(block))
        {
            Ops::InsertFree(block, blocks_, first_level_bitmap_, second_level_bitmaps_);
            stats_.free_bytes += static_cast<std::uint32_t>(Ops::BlockSize(block));
        }
        else
            ++stats_.allocation_count;
        prev = block;
    }
    return foundation::Status::ok();
}
} // namespace gbx::memory
