/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   LiveNotificationHub.cpp
 *
 * Connects NotificationRouter verdicts to compositor banners, unread counters, and audio.
 */
#include "gbx/Environment/NotificationCenterService/LiveNotificationHub.hpp"

namespace gbx::environment::notification_center_service
{

LiveNotificationHub::LiveNotificationHub(const NotificationOutputSinks& sinks) noexcept
    : m_sinks(sinks)
{
}

void LiveNotificationHub::AttachSinks(const NotificationOutputSinks& sinks) noexcept
{
    m_sinks = sinks;
}

void LiveNotificationHub::SetQuietMode(bool enabled) noexcept
{
    m_router.SetQuietMode(enabled);
}

void LiveNotificationHub::SetProfileMuted(bool muted) noexcept
{
    m_router.SetProfileMuted(muted);
}

void LiveNotificationHub::SetScreenLocked(bool locked) noexcept
{
    m_router.SetScreenLocked(locked);
}

void LiveNotificationHub::SyncUnreadSink() const noexcept
{
    if (m_sinks.updateUnreadCounter != nullptr)
    {
        m_sinks.updateUnreadCounter(m_sinks.context, m_router.TotalUnreadCount(),
                                    m_router.HasAnyPriorityUnread());
    }
}

foundation::Expected<NotificationDecision>
LiveNotificationHub::Publish(const NotificationItem& item) noexcept
{
    const auto decision = m_router.Enqueue(item);
    if (!decision.has_value())
    {
        return decision;
    }
    ++m_stats.publishedCount;
    m_stats.totalUnread = decision.value().totalUnread;
    if (decision.value().showBanner && m_sinks.showBanner != nullptr)
    {
        m_sinks.showBanner(m_sinks.context, decision.value().visibleText.view(),
                           decision.value().priority, decision.value().id, item.createdAtMs);
        ++m_stats.bannersShown;
    }
    if (decision.value().playCue && m_sinks.playAlertSound != nullptr)
    {
        m_sinks.playAlertSound(m_sinks.context, decision.value().priority);
        ++m_stats.soundsPlayed;
    }
    SyncUnreadSink();
    return decision;
}

foundation::Status LiveNotificationHub::MarkAppRead(std::string_view appId) noexcept
{
    (void)m_router.ClearAppNotifications(appId);
    const foundation::Status st = m_router.SetUnreadCount(appId, 0U, false);
    m_stats.totalUnread = m_router.TotalUnreadCount();
    SyncUnreadSink();
    return st;
}

foundation::Expected<NotificationDecision> LiveNotificationHub::DismissNext() noexcept
{
    return m_router.PopHighestPriority();
}

const NotificationRouter& LiveNotificationHub::Router() const noexcept
{
    return m_router;
}

NotificationHubStats LiveNotificationHub::Stats() const noexcept
{
    return m_stats;
}

} // namespace gbx::environment::notification_center_service
