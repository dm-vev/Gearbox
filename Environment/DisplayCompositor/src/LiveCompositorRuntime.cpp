/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   LiveCompositorRuntime.cpp
 *
 * Marks minimal dirty spans for notification banners and unread counter updates.
 */
#include "gbx/Environment/DisplayCompositor/LiveCompositorRuntime.hpp"

namespace gbx::environment::display_compositor
{

LiveCompositorRuntime::LiveCompositorRuntime(api::graphics::ColorRgb565 clearColor) noexcept
    : m_compositor(clearColor)
{
}

void LiveCompositorRuntime::ShowBanner(std::string_view text, std::uint64_t notificationId,
                                       std::uint64_t nowMs, std::uint64_t durationMs) noexcept
{
    (void)m_banner.text.assign(text);
    m_banner.notificationId = notificationId;
    m_banner.expiresAtMs = (durationMs > (UINT64_MAX - nowMs)) ? UINT64_MAX : (nowMs + durationMs);
    m_banner.visible = true;
    m_compositor.MarkDirty(api::graphics::Rectangle{
        0, kBannerY, api::graphics::kTDeckDisplaySize.width, kBannerHeight});
}

void LiveCompositorRuntime::SetUnreadBadgeCount(std::uint16_t totalUnread,
                                                bool hasPriorityUnread) noexcept
{
    if (m_unreadCount != totalUnread || m_hasPriorityUnread != hasPriorityUnread)
    {
        m_unreadCount = totalUnread;
        m_hasPriorityUnread = hasPriorityUnread;
        m_compositor.MarkDirty(api::graphics::Rectangle{
            0, 0, api::graphics::kTDeckDisplaySize.width, kStatusBarHeight});
    }
}

void LiveCompositorRuntime::SetScreenLocked(bool locked) noexcept
{
    m_compositor.SetScreenLocked(locked);
    if (locked && m_banner.visible)
    {
        m_banner.visible = false;
        m_compositor.MarkDirty(api::graphics::Rectangle{
            0, kBannerY, api::graphics::kTDeckDisplaySize.width, kBannerHeight});
    }
}

CompositeReport LiveCompositorRuntime::RenderFrame(api::graphics::Rgb565Canvas& target,
                                                   std::uint64_t nowMs) noexcept
{
    if (m_banner.visible && nowMs >= m_banner.expiresAtMs)
    {
        m_banner.visible = false;
        m_compositor.MarkDirty(api::graphics::Rectangle{
            0, kBannerY, api::graphics::kTDeckDisplaySize.width, kBannerHeight});
    }
    const CompositeReport report = m_compositor.Composite(target);
    m_lastPixelsComposed = report.m_pixelsComposed;
    return report;
}

const LiveBannerState& LiveCompositorRuntime::ActiveBanner() const noexcept
{
    return m_banner;
}

FrameCompositor& LiveCompositorRuntime::Compositor() noexcept
{
    return m_compositor;
}

LiveCompositorSnapshot LiveCompositorRuntime::Snapshot() const noexcept
{
    return LiveCompositorSnapshot{m_unreadCount, m_hasPriorityUnread, m_banner.visible,
                                  m_compositor.FrameSequence(), m_lastPixelsComposed};
}

} // namespace gbx::environment::display_compositor
