/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   LiveNotificationHub.hpp
 *
 * Live notification broker routing alerts to banners, unread badges, and cues.
 */
#pragma once

#include <cstdint>
#include <string_view>

#include "gbx/Environment/NotificationCenterService/NotificationRouter.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::notification_center_service
{

// Injectable live sinks connecting NotificationRouter to compositor banner, status bar unread
// counter, and audio chime playback without leaking lower-layer dependencies.
struct NotificationOutputSinks
{
    void* context{nullptr};
    void (*showBanner)(void* ctx, std::string_view visibleText, AlertPriority priority,
                       std::uint64_t notificationId, std::uint64_t nowMs) noexcept {nullptr};
    void (*updateUnreadCounter)(void* ctx, std::uint16_t totalUnread,
                                bool hasPriorityUnread) noexcept {nullptr};
    void (*playAlertSound)(void* ctx, AlertPriority priority) noexcept {nullptr};
};

struct NotificationHubStats
{
    std::uint32_t publishedCount{0U};
    std::uint32_t bannersShown{0U};
    std::uint32_t soundsPlayed{0U};
    std::uint16_t totalUnread{0U};
};

// Live notification broker wiring NotificationRouter decisions to banners, unread counters,
// and audible alert cues while honoring quiet mode, mute profile, and lock-screen redaction.
class LiveNotificationHub
{
public:
    explicit LiveNotificationHub(
        const NotificationOutputSinks& sinks = NotificationOutputSinks{}) noexcept;

    void AttachSinks(const NotificationOutputSinks& sinks) noexcept;
    void SetQuietMode(bool enabled) noexcept;
    void SetProfileMuted(bool muted) noexcept;
    void SetScreenLocked(bool locked) noexcept;

    [[nodiscard]] foundation::Expected<NotificationDecision>
    Publish(const NotificationItem& item) noexcept;
    [[nodiscard]] foundation::Status MarkAppRead(std::string_view appId) noexcept;
    [[nodiscard]] foundation::Expected<NotificationDecision> DismissNext() noexcept;

    [[nodiscard]] const NotificationRouter& Router() const noexcept;
    [[nodiscard]] NotificationHubStats Stats() const noexcept;

private:
    void SyncUnreadSink() const noexcept;

    NotificationOutputSinks m_sinks{};
    NotificationRouter m_router{};
    NotificationHubStats m_stats{};
};

} // namespace gbx::environment::notification_center_service
