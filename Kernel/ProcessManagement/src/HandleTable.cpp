// Layer 1 — bounded process handles. Drop final references outside the table lock.
#include "gbx/Kernel/ProcessManagement/HandleTable.hpp"
#include <utility>

namespace gbx::kernel::process
{
namespace
{
using foundation::StatusCode;
template <typename Slot>
foundation::Status Check(const Slot& slot, GbxHandle h, GbxHandleRights rights) noexcept
{
    if (!slot.occupied || gbx_handle_make(gbx_handle_slot(h), slot.generation, slot.flags) != h)
        return StatusCode::StaleHandle;
    if ((slot.rights & rights) != rights)
        return StatusCode::InsufficientRights;
    return {};
}
template <typename Slot> void Advance(Slot& slot) noexcept
{
    // Generation zero quarantines a spent slot until the process is retired.
    slot.generation = static_cast<std::uint16_t>((slot.generation + 1U) & GBX_HANDLE_GEN_MASK);
}
} // namespace

foundation::Expected<GbxHandle>
HandleTable::insert(foundation::ReferencePointer<KernelObject> object, GbxHandleRights rights,
                    std::uint8_t flags) noexcept
{
    if (!object || flags > 15U)
        return foundation::Status{StatusCode::InvalidArgument};
    foundation::ScopedLock guard(lock_);
    if (active_count_ < configured_limit_)
    {
        for (std::uint16_t i = 0; i < slots_.size(); ++i)
        {
            auto& slot = slots_[i];
            if (slot.occupied || !slot.generation)
                continue;
            slot = {std::move(object), rights, slot.generation, flags, true};
            ++active_count_;
            return gbx_handle_make(i, slot.generation, flags);
        }
    }
    return foundation::Status{StatusCode::HandleTableExhausted};
}
foundation::Expected<GbxHandle>
HandleTable::insert_at_slot(std::uint16_t i, foundation::ReferencePointer<KernelObject> object,
                            GbxHandleRights rights, std::uint8_t flags) noexcept
{
    if (!object || flags > 15U || i >= slots_.size())
        return foundation::Status{StatusCode::InvalidArgument};
    foundation::ScopedLock guard(lock_);
    auto& slot = slots_[i];
    if (slot.occupied)
        return foundation::Status{StatusCode::AlreadyExists};
    if (!slot.generation || active_count_ >= configured_limit_)
        return foundation::Status{StatusCode::HandleTableExhausted};
    slot = {std::move(object), rights, slot.generation, flags, true};
    ++active_count_;
    return gbx_handle_make(i, slot.generation, flags);
}
foundation::Expected<ResolvedHandle> HandleTable::lookup_any(GbxHandle h,
                                                             GbxHandleRights rights) const noexcept
{
    const auto i = gbx_handle_slot(h);
    if (!h || i >= slots_.size())
        return foundation::Status{StatusCode::InvalidHandle};
    foundation::ScopedLock guard(lock_);
    const auto& slot = slots_[i];
    if (auto st = Check(slot, h, rights); !st)
        return st;
    return ResolvedHandle{slot.object, slot.rights};
}
foundation::Expected<ResolvedHandle> HandleTable::lookup(GbxHandle h, GbxObjectType type,
                                                         GbxHandleRights rights) const noexcept
{
    auto r = lookup_any(h, rights);
    if (r && r->object->object_type() != type)
        return foundation::Status{StatusCode::WrongObjectType};
    return r;
}
foundation::Expected<GbxHandleInfo> HandleTable::query_info(GbxHandle h) const noexcept
{
    const auto r = lookup_any(h, GBX_RIGHT_INSPECT);
    if (!r)
        return r.error();
    return GbxHandleInfo{sizeof(GbxHandleInfo),    h, r->object->object_id(),
                         r->object->object_type(), 0, r->rights};
}
foundation::Expected<GbxHandle> HandleTable::duplicate(GbxHandle h, GbxHandleRights rights) noexcept
{
    auto r = lookup_any(h, GBX_RIGHT_DUPLICATE);
    if (!r)
        return r.error();
    if (rights == GBX_RIGHT_SAME_RIGHTS)
        rights = r->rights;
    if ((rights & ~r->rights) != 0U)
        return foundation::Status{StatusCode::InsufficientRights};
    return insert(std::move(r->object), rights,
                  static_cast<std::uint8_t>(h >> GBX_HANDLE_FLAGS_SHIFT));
}
foundation::Expected<GbxHandle> HandleTable::replace(GbxHandle h, GbxHandleRights rights) noexcept
{
    const auto i = gbx_handle_slot(h);
    if (!h || i >= slots_.size())
        return foundation::Status{StatusCode::InvalidHandle};
    foundation::ScopedLock guard(lock_);
    auto& slot = slots_[i];
    if (auto st = Check(slot, h, GBX_RIGHT_NONE); !st)
        return st;
    if (rights == GBX_RIGHT_SAME_RIGHTS)
        rights = slot.rights;
    if ((rights & ~slot.rights) != 0U)
        return foundation::Status{StatusCode::InsufficientRights};
    if (slot.generation == GBX_HANDLE_GEN_MASK)
    {
        for (std::uint16_t index = 0; index < slots_.size(); ++index)
        {
            auto& next = slots_[index];
            if (next.occupied || !next.generation)
                continue;
            next = {std::move(slot.object), rights, next.generation, slot.flags, true};
            slot.occupied = false;
            Advance(slot);
            return gbx_handle_make(index, next.generation, next.flags);
        }
        return foundation::Status{StatusCode::HandleTableExhausted};
    }
    slot.rights = rights;
    Advance(slot);
    return gbx_handle_make(i, slot.generation, slot.flags);
}
foundation::Expected<ResolvedHandle> HandleTable::take_for_transfer(GbxHandle h,
                                                                    GbxHandleRights rights) noexcept
{
    const auto i = gbx_handle_slot(h);
    if (!h || i >= slots_.size())
        return foundation::Status{StatusCode::InvalidHandle};
    foundation::ScopedLock guard(lock_);
    auto& slot = slots_[i];
    if (auto st = Check(slot, h, GBX_RIGHT_TRANSFER); !st)
        return st;
    if (rights == GBX_RIGHT_SAME_RIGHTS)
        rights = slot.rights;
    if ((rights & ~slot.rights) != 0U)
        return foundation::Status{StatusCode::InsufficientRights};
    slot.occupied = false;
    --active_count_;
    Advance(slot);
    return ResolvedHandle{std::move(slot.object), rights};
}
foundation::Status HandleTable::close(GbxHandle h) noexcept
{
    const auto i = gbx_handle_slot(h);
    if (!h || i >= slots_.size())
        return StatusCode::InvalidHandle;
    foundation::ReferencePointer<KernelObject> retired;
    foundation::ScopedLock guard(lock_);
    auto& slot = slots_[i];
    if (auto st = Check(slot, h, GBX_RIGHT_NONE); !st)
        return st;
    retired = std::move(slot.object);
    slot.occupied = false;
    --active_count_;
    Advance(slot);
    return {};
}
void HandleTable::close_all() noexcept
{
    std::array<foundation::ReferencePointer<KernelObject>, kMaxHandlesPerProcess> retired{};
    foundation::ScopedLock guard(lock_);
    for (auto& slot : slots_)
    {
        if (slot.occupied)
        {
            retired[--active_count_] = std::move(slot.object);
            slot.occupied = false;
            Advance(slot);
        }
        if (!slot.generation)
            slot.generation = 1;
    }
}
} // namespace gbx::kernel::process
