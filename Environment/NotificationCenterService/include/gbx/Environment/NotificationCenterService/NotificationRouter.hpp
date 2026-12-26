/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   NotificationRouter.hpp
 *
 * Bounded priority notification queue with collapse-key coalescing,
 * mute/profile gating, lock-screen redaction, and per-app unread counters.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::notification_center_service
{

/// Urgency tier governing eviction, banner display, and audio cue policy.
enum class AlertPriority : std::uint8_t
{
    SilentBadge = 0U,
    Normal = 1U,
    PriorityDirect = 2U,
    CriticalSystem = 3U,
};

/// Inbound notification descriptor submitted to NotificationRouter.
struct NotificationItem
{
    static constexpr std::size_t kMaxAppIdBytes = 31U;
    static constexpr std::size_t kMaxCollapseKeyBytes = 31U;
    static constexpr std::size_t kMaxTitleBytes = 63U;
    static constexpr std::size_t kMaxBodyBytes = 127U;

    foundation::StaticString<kMaxAppIdBytes> appId{};
    foundation::StaticString<kMaxCollapseKeyBytes> collapseKey{};
    foundation::StaticString<kMaxTitleBytes> title{};
    foundation::StaticString<kMaxBodyBytes> body{};
    AlertPriority priority{AlertPriority::Normal};
    bool hidePreviewWhenLocked{false};
    bool requestAudibleCue{true};
    std::uint64_t createdAtMs{0ULL};
};

/// Routing decision emitted after applying coalescing, mute, and lock policy.
struct NotificationDecision
{
    std::uint64_t id{0ULL};
    AlertPriority priority{AlertPriority::Normal};
    bool coalesced{false};
    bool showBanner{false};
    bool playCue{false};
    bool redactedForLockScreen{false};
    foundation::StaticString<NotificationItem::kMaxBodyBytes> visibleText{};
    std::uint16_t totalUnread{0U};
};

/// Per-application unread counter slot tracked inside NotificationRouter.
struct AppUnreadSlot
{
    bool occupied{false};
    bool hasPriorityUnread{false};
    std::uint16_t unreadCount{0U};
    foundation::StaticString<NotificationItem::kMaxAppIdBytes> appId{};
};

/// Bounded priority notification queue with mute/profile gating, lock-screen redaction,
/// and per-application unread counter aggregation.
class NotificationRouter
{
public:
    static constexpr std::size_t kQueueCapacity = 32U;
    static constexpr std::size_t kMaxTrackedApps = 16U;
    static constexpr std::string_view kLockedRedactedText = "Новое уведомление";

    NotificationRouter() noexcept = default;

    void SetProfileMuted(bool muted) noexcept { m_profileMuted = muted; }
    void SetQuietMode(bool quiet) noexcept { m_quietMode = quiet; }
    void SetScreenLocked(bool locked) noexcept { m_screenLocked = locked; }

    [[nodiscard]] bool IsProfileMuted() const noexcept { return m_profileMuted; }
    [[nodiscard]] bool IsQuietMode() const noexcept { return m_quietMode; }
    [[nodiscard]] bool IsScreenLocked() const noexcept { return m_screenLocked; }

    [[nodiscard]] foundation::Expected<NotificationDecision>
    Enqueue(const NotificationItem& item) noexcept;
    [[nodiscard]] foundation::Expected<NotificationDecision> PopHighestPriority() noexcept;
    [[nodiscard]] foundation::Status DismissById(std::uint64_t id) noexcept;
    [[nodiscard]] std::size_t ClearAppNotifications(std::string_view appId) noexcept;
    [[nodiscard]] std::size_t PendingCount() const noexcept { return m_queueCount; }

    [[nodiscard]] foundation::Status SetUnreadCount(std::string_view appId, std::uint16_t count,
                                                    bool hasPriority = false) noexcept;
    [[nodiscard]] foundation::Status IncrementUnread(std::string_view appId,
                                                     bool isPriority = false) noexcept;
    [[nodiscard]] std::uint16_t UnreadCountForApp(std::string_view appId) const noexcept;
    [[nodiscard]] std::uint16_t TotalUnreadCount() const noexcept;
    [[nodiscard]] bool HasAnyPriorityUnread() const noexcept;

private:
    struct QueueSlot
    {
        bool occupied{false};
        std::uint64_t id{0ULL};
        std::uint16_t coalescedCount{1U};
        NotificationItem item{};
    };

    [[nodiscard]] QueueSlot* FindCoalesceSlot(const NotificationItem& item) noexcept;
    [[nodiscard]] QueueSlot* AllocateOrEvictSlot(AlertPriority incomingPriority) noexcept;
    [[nodiscard]] NotificationDecision BuildDecision(const QueueSlot& slot,
                                                     bool coalesced) const noexcept;
    [[nodiscard]] AppUnreadSlot* FindUnreadSlot(std::string_view appId) noexcept;

    std::array<QueueSlot, kQueueCapacity> m_queue{};
    std::size_t m_queueCount{0U};
    std::uint64_t m_nextId{1ULL};
    std::array<AppUnreadSlot, kMaxTrackedApps> m_unread{};
    bool m_profileMuted{false};
    bool m_quietMode{false};
    bool m_screenLocked{false};
};

} // namespace gbx::environment::notification_center_service
