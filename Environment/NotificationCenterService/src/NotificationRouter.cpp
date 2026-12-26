/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   NotificationRouter.cpp
 *
 * Implementation of notification coalescing, priority eviction, mute/quiet
 * gating, lock-screen redaction, and per-app unread counter tracking.
 */
#include "gbx/Environment/NotificationCenterService/NotificationRouter.hpp"

#include "gbx/Foundation/AsciiText.hpp"

namespace gbx::environment::notification_center_service
{

foundation::Expected<NotificationDecision>
NotificationRouter::Enqueue(const NotificationItem& item) noexcept
{
    const std::string_view rawAppId = item.appId.view();
    const std::string_view appId = foundation::AsciiText::TrimWhitespace(rawAppId);
    if (appId.empty() || appId.size() != rawAppId.size() ||
        static_cast<std::uint8_t>(item.priority) >
            static_cast<std::uint8_t>(AlertPriority::CriticalSystem))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (item.title.empty() && item.priority != AlertPriority::SilentBadge)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }

    QueueSlot* slot = FindCoalesceSlot(item);
    bool coalesced = false;
    if (slot != nullptr)
    {
        coalesced = true;
        if (slot->coalescedCount < 999U)
        {
            slot->coalescedCount = static_cast<std::uint16_t>(slot->coalescedCount + 1U);
        }
        slot->item = item;
    }
    else
    {
        slot = AllocateOrEvictSlot(item.priority);
        if (slot == nullptr)
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::QuotaExceeded});
        }
        const bool wasOccupied = slot->occupied;
        slot->occupied = true;
        slot->id = m_nextId++;
        slot->coalescedCount = 1U;
        slot->item = item;
        if (!wasOccupied)
        {
            m_queueCount += 1U;
        }
    }

    const foundation::Status unreadSt =
        IncrementUnread(appId, item.priority == AlertPriority::PriorityDirect);
    if (!unreadSt.is_ok() && unreadSt.code() != foundation::StatusCode::QuotaExceeded)
    {
        return foundation::unexpected(unreadSt);
    }

    return BuildDecision(*slot, coalesced);
}

foundation::Expected<NotificationDecision> NotificationRouter::PopHighestPriority() noexcept
{
    QueueSlot* best = nullptr;
    for (QueueSlot& slot : m_queue)
    {
        if (!slot.occupied)
        {
            continue;
        }
        if (best == nullptr)
        {
            best = &slot;
            continue;
        }
        const std::uint8_t candPrio = static_cast<std::uint8_t>(slot.item.priority);
        const std::uint8_t bestPrio = static_cast<std::uint8_t>(best->item.priority);
        if (candPrio > bestPrio ||
            (candPrio == bestPrio && slot.item.createdAtMs < best->item.createdAtMs) ||
            (candPrio == bestPrio && slot.item.createdAtMs == best->item.createdAtMs &&
             slot.id < best->id))
        {
            best = &slot;
        }
    }
    if (best == nullptr)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::QueueEmpty});
    }

    const NotificationDecision decision = BuildDecision(*best, best->coalescedCount > 1U);
    *best = QueueSlot{};
    m_queueCount -= 1U;
    return decision;
}

foundation::Status NotificationRouter::DismissById(std::uint64_t id) noexcept
{
    for (QueueSlot& slot : m_queue)
    {
        if (slot.occupied && slot.id == id)
        {
            slot = QueueSlot{};
            m_queueCount -= 1U;
            return foundation::Status::ok();
        }
    }
    return foundation::StatusCode::NotFound;
}

std::size_t NotificationRouter::ClearAppNotifications(std::string_view appId) noexcept
{
    std::size_t removed = 0U;
    for (QueueSlot& slot : m_queue)
    {
        if (slot.occupied && slot.item.appId.view() == appId)
        {
            slot = QueueSlot{};
            m_queueCount -= 1U;
            removed += 1U;
        }
    }
    return removed;
}

foundation::Status NotificationRouter::SetUnreadCount(std::string_view appId, std::uint16_t count,
                                                      bool hasPriority) noexcept
{
    const std::string_view trimmed = foundation::AsciiText::TrimWhitespace(appId);
    if (trimmed.empty() || trimmed.size() != appId.size())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    AppUnreadSlot* existing = FindUnreadSlot(appId);
    if (existing != nullptr)
    {
        if (count == 0U)
        {
            *existing = AppUnreadSlot{};
        }
        else
        {
            existing->unreadCount = count;
            existing->hasPriorityUnread = hasPriority;
        }
        return foundation::Status::ok();
    }
    if (count == 0U)
    {
        return foundation::Status::ok();
    }
    for (AppUnreadSlot& slot : m_unread)
    {
        if (!slot.occupied)
        {
            if (!slot.appId.assign(appId))
            {
                return foundation::StatusCode::PathTooLong;
            }
            slot.occupied = true;
            slot.unreadCount = count;
            slot.hasPriorityUnread = hasPriority;
            return foundation::Status::ok();
        }
    }
    return foundation::StatusCode::QuotaExceeded;
}

foundation::Status NotificationRouter::IncrementUnread(std::string_view appId,
                                                       bool isPriority) noexcept
{
    const std::string_view trimmed = foundation::AsciiText::TrimWhitespace(appId);
    if (trimmed.empty() || trimmed.size() != appId.size())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    AppUnreadSlot* existing = FindUnreadSlot(appId);
    if (existing != nullptr)
    {
        if (existing->unreadCount < 0xFFFFU)
        {
            existing->unreadCount = static_cast<std::uint16_t>(existing->unreadCount + 1U);
        }
        existing->hasPriorityUnread = existing->hasPriorityUnread || isPriority;
        return foundation::Status::ok();
    }
    return SetUnreadCount(appId, 1U, isPriority);
}

std::uint16_t NotificationRouter::UnreadCountForApp(std::string_view appId) const noexcept
{
    for (const AppUnreadSlot& slot : m_unread)
    {
        if (slot.occupied && slot.appId.view() == appId)
        {
            return slot.unreadCount;
        }
    }
    return 0U;
}

std::uint16_t NotificationRouter::TotalUnreadCount() const noexcept
{
    std::uint32_t total = 0U;
    for (const AppUnreadSlot& slot : m_unread)
    {
        if (slot.occupied)
        {
            total += slot.unreadCount;
        }
    }
    return static_cast<std::uint16_t>((total > 0xFFFFU) ? 0xFFFFU : total);
}

bool NotificationRouter::HasAnyPriorityUnread() const noexcept
{
    for (const AppUnreadSlot& slot : m_unread)
    {
        if (slot.occupied && slot.unreadCount > 0U && slot.hasPriorityUnread)
        {
            return true;
        }
    }
    return false;
}

NotificationRouter::QueueSlot*
NotificationRouter::FindCoalesceSlot(const NotificationItem& item) noexcept
{
    if (item.collapseKey.empty())
    {
        return nullptr;
    }
    for (QueueSlot& slot : m_queue)
    {
        if (slot.occupied && slot.item.appId.view() == item.appId.view() &&
            slot.item.collapseKey.view() == item.collapseKey.view())
        {
            return &slot;
        }
    }
    return nullptr;
}

NotificationRouter::QueueSlot*
NotificationRouter::AllocateOrEvictSlot(AlertPriority incomingPriority) noexcept
{
    for (QueueSlot& slot : m_queue)
    {
        if (!slot.occupied)
        {
            return &slot;
        }
    }
    QueueSlot* victim = nullptr;
    // Never allow a lower-priority incoming notification to evict a higher one.
    for (QueueSlot& slot : m_queue)
    {
        if (static_cast<std::uint8_t>(slot.item.priority) <=
            static_cast<std::uint8_t>(incomingPriority))
        {
            const bool lowerPriority =
                victim != nullptr && (static_cast<std::uint8_t>(slot.item.priority) <
                                      static_cast<std::uint8_t>(victim->item.priority));
            const bool samePriorityOlder =
                victim != nullptr && (slot.item.priority == victim->item.priority) &&
                (slot.item.createdAtMs < victim->item.createdAtMs ||
                 (slot.item.createdAtMs == victim->item.createdAtMs && slot.id < victim->id));
            if (victim == nullptr || lowerPriority || samePriorityOlder)
            {
                victim = &slot;
            }
        }
    }
    return victim;
}

NotificationDecision NotificationRouter::BuildDecision(const QueueSlot& slot,
                                                       bool coalesced) const noexcept
{
    NotificationDecision decision{};
    decision.id = slot.id;
    decision.priority = slot.item.priority;
    decision.coalesced = coalesced;
    decision.totalUnread = TotalUnreadCount();

    // CriticalSystem alerts bypass mute, quiet mode, and lock-screen redaction.
    const bool isCritical = (slot.item.priority == AlertPriority::CriticalSystem);
    const bool isBadgeOnly = (slot.item.priority == AlertPriority::SilentBadge);
    decision.showBanner = !isBadgeOnly && (isCritical || !m_quietMode);
    decision.playCue =
        !isBadgeOnly && slot.item.requestAudibleCue && (isCritical || !m_profileMuted);

    if (m_screenLocked && slot.item.hidePreviewWhenLocked && !isCritical)
    {
        decision.redactedForLockScreen = true;
        if (!decision.visibleText.assign(kLockedRedactedText))
        {
            decision.visibleText.clear();
        }
        return decision;
    }
    if (!decision.visibleText.assign(slot.item.title.view()))
    {
        decision.visibleText.clear();
    }
    if (!slot.item.body.empty() && decision.visibleText.append(": "))
    {
        const bool bodyAppended = decision.visibleText.append(slot.item.body.view());
        (void)bodyAppended; // Truncation to fixed preview buffer is intentional.
    }
    return decision;
}

AppUnreadSlot* NotificationRouter::FindUnreadSlot(std::string_view appId) noexcept
{
    for (AppUnreadSlot& slot : m_unread)
    {
        if (slot.occupied && slot.appId.view() == appId)
        {
            return &slot;
        }
    }
    return nullptr;
}

} // namespace gbx::environment::notification_center_service
