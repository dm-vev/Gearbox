/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   LiveCompositorRuntime.hpp
 *
 * Live display compositor coordinator for timed notification banners and unread badges.
 */
#pragma once

#include <cstdint>
#include <string_view>

#include "gbx/Environment/DisplayCompositor/FrameCompositor.hpp"
#include "gbx/Foundation/StaticString.hpp"

namespace gbx::environment::display_compositor
{

struct LiveBannerState
{
    foundation::StaticString<79U> text{};
    std::uint64_t expiresAtMs{0ULL};
    std::uint64_t notificationId{0ULL};
    bool visible{false};
};

struct LiveCompositorSnapshot
{
    std::uint16_t unreadBadgeCount{0U};
    bool hasPriorityUnread{false};
    bool bannerVisible{false};
    std::uint64_t frameSequence{0ULL};
    std::uint32_t pixelsComposed{0U};
};

// Coordinates FrameCompositor with live notification banners and unread badge counter dirty
// tracking (zero full-screen idle redraws when nothing changes).
class LiveCompositorRuntime
{
public:
    static constexpr std::int32_t kBannerY = 204;
    static constexpr std::int32_t kBannerHeight = 18;
    static constexpr std::int32_t kStatusBarHeight = 18;
    static constexpr std::uint64_t kDefaultBannerDurationMs = 3500ULL;

    explicit LiveCompositorRuntime(
        api::graphics::ColorRgb565 clearColor = api::graphics::colors::kBlack) noexcept;

    void ShowBanner(std::string_view text, std::uint64_t notificationId, std::uint64_t nowMs,
                    std::uint64_t durationMs = kDefaultBannerDurationMs) noexcept;
    void SetUnreadBadgeCount(std::uint16_t totalUnread, bool hasPriorityUnread) noexcept;
    void SetScreenLocked(bool locked) noexcept;

    [[nodiscard]] CompositeReport RenderFrame(api::graphics::Rgb565Canvas& target,
                                              std::uint64_t nowMs) noexcept;

    [[nodiscard]] const LiveBannerState& ActiveBanner() const noexcept;
    [[nodiscard]] FrameCompositor& Compositor() noexcept;
    [[nodiscard]] LiveCompositorSnapshot Snapshot() const noexcept;

private:
    FrameCompositor m_compositor;
    LiveBannerState m_banner{};
    std::uint16_t m_unreadCount{0U};
    bool m_hasPriorityUnread{false};
    std::uint32_t m_lastPixelsComposed{0U};
};

} // namespace gbx::environment::display_compositor
