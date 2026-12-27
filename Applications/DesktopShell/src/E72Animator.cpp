/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   E72Animator.cpp
 *
 * Fixed-point easing curves and interpolation updates for shell transitions.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include "gbx/Applications/DesktopShell/E72Animator.hpp"

#include <algorithm>

namespace gbx::apps::desktop_shell::e72_ui
{

std::uint16_t E72Animator::EaseOutCubicQ8(std::uint32_t elapsed, std::uint32_t duration) noexcept
{
    if (duration == 0U || elapsed >= duration)
    {
        return 256U;
    }
    const std::uint32_t u = (elapsed * 256U) / duration;
    const std::uint32_t inv = 256U - u;
    const std::uint32_t cube = (inv * inv * inv + 32768U) >> 16;
    return static_cast<std::uint16_t>(256U - std::min<std::uint32_t>(cube, 256U));
}

std::uint16_t E72Animator::EaseOutQuadQ8(std::uint32_t elapsed, std::uint32_t duration) noexcept
{
    if (duration == 0U || elapsed >= duration)
    {
        return 256U;
    }
    const std::uint32_t u = (elapsed * 256U) / duration;
    const std::uint32_t inv = 256U - u;
    const std::uint32_t sq = (inv * inv + 128U) >> 8;
    return static_cast<std::uint16_t>(256U - std::min<std::uint32_t>(sq, 256U));
}

std::uint16_t E72Animator::EaseInOutCubicQ8(std::uint32_t elapsed, std::uint32_t duration) noexcept
{
    if (duration == 0U || elapsed >= duration)
    {
        return 256U;
    }
    const std::uint32_t u = (elapsed * 256U) / duration;
    if (u < 128U)
    {
        return static_cast<std::uint16_t>((4U * u * u * u + 32768U) >> 16);
    }
    const std::uint32_t inv = 256U - u;
    const std::uint32_t tail = (4U * inv * inv * inv + 32768U) >> 16;
    return static_cast<std::uint16_t>(256U - std::min<std::uint32_t>(tail, 256U));
}

void E72Animator::Tick(std::uint64_t nowMs) noexcept
{
    m_nowMs = nowMs;
    if (!m_enabled)
    {
        m_menuActive = false;
        m_focusActive = false;
        m_popupActive = false;
        m_modeActive = false;
        m_folderActive = false;
        return;
    }
    const std::uint32_t phase =
        static_cast<std::uint32_t>(((nowMs % kSwirlPeriodMs) * 36U) / kSwirlPeriodMs);
    m_swirlDeg = static_cast<std::uint16_t>(phase * 10U);
    const auto done = [nowMs](bool active, std::uint64_t start, std::uint32_t dur) noexcept
    { return active && nowMs >= start && (nowMs - start) >= dur; };
    if (done(m_menuActive, m_menuStartMs, kMenuDurationMs))
    {
        m_menuActive = false;
    }
    if (done(m_focusActive, m_focusStartMs, kFocusDurationMs))
    {
        m_focusActive = false;
    }
    if (done(m_popupActive, m_popupStartMs, kPopupDurationMs))
    {
        m_popupActive = false;
    }
    if (done(m_modeActive, m_modeStartMs, kModeDurationMs))
    {
        m_modeActive = false;
    }
    if (done(m_folderActive, m_folderStartMs, kFolderDurationMs))
    {
        m_folderActive = false;
    }
}

void E72Animator::StartMenuOpen(std::uint64_t nowMs) noexcept
{
    m_nowMs = nowMs;
    if (!m_enabled)
    {
        return;
    }
    m_menuStartMs = nowMs;
    m_menuActive = true;
    m_menuReverse = false;
}

void E72Animator::StartMenuClose(std::uint64_t nowMs) noexcept
{
    m_nowMs = nowMs;
    if (!m_enabled)
    {
        return;
    }
    m_menuStartMs = nowMs;
    m_menuActive = true;
    m_menuReverse = true;
}

void E72Animator::StartFocusGlide(const AnimRect& from, const AnimRect& to,
                                  std::uint64_t nowMs) noexcept
{
    m_nowMs = nowMs;
    m_focusFrom = from;
    m_focusTo = to;
    m_focusStartMs = nowMs;
    m_focusActive = m_enabled;
}

void E72Animator::StartPopup(bool opening, std::uint64_t nowMs) noexcept
{
    m_nowMs = nowMs;
    m_popupStartMs = nowMs;
    m_popupReverse = !opening;
    m_popupActive = m_enabled;
}

void E72Animator::StartModeSlide(std::int8_t direction, std::uint64_t nowMs) noexcept
{
    m_nowMs = nowMs;
    m_modeDir = direction;
    m_modeStartMs = nowMs;
    m_modeActive = m_enabled;
}

void E72Animator::StartFolderZoom(std::int16_t originX, std::int16_t originY, bool opening,
                                  std::uint64_t nowMs) noexcept
{
    m_nowMs = nowMs;
    m_folderOx = originX;
    m_folderOy = originY;
    m_folderReverse = !opening;
    m_folderStartMs = nowMs;
    m_folderActive = m_enabled;
}

bool E72Animator::IsAnimating() const noexcept
{
    return m_menuActive || m_focusActive || m_popupActive || m_modeActive || m_folderActive;
}

std::uint16_t E72Animator::MenuProgressQ8() const noexcept
{
    if (!m_menuActive)
    {
        return 256U;
    }
    const auto elapsed = static_cast<std::uint32_t>(m_nowMs - m_menuStartMs);
    const std::uint16_t q = EaseOutCubicQ8(elapsed, kMenuDurationMs);
    return m_menuReverse ? static_cast<std::uint16_t>(256U - q) : q;
}

AnimRect E72Animator::CurrentFocusRect(const AnimRect& fallback) const noexcept
{
    if (!m_focusActive)
    {
        return fallback;
    }
    const auto elapsed = static_cast<std::uint32_t>(m_nowMs - m_focusStartMs);
    const std::int32_t q = EaseOutCubicQ8(elapsed, kFocusDurationMs);
    const auto lerp = [q](std::int16_t a, std::int16_t b) noexcept
    { return static_cast<std::int16_t>(a + (((b - a) * q + 128) >> 8)); };
    return {lerp(m_focusFrom.x, m_focusTo.x), lerp(m_focusFrom.y, m_focusTo.y),
            lerp(m_focusFrom.w, m_focusTo.w), lerp(m_focusFrom.h, m_focusTo.h)};
}

std::int32_t E72Animator::PopupOffsetY() const noexcept
{
    if (!m_popupActive)
    {
        return 0;
    }
    const auto elapsed = static_cast<std::uint32_t>(m_nowMs - m_popupStartMs);
    const std::int32_t q = EaseOutQuadQ8(elapsed, kPopupDurationMs);
    const std::int32_t p = m_popupReverse ? (256 - q) : q;
    return ((256 - p) * 164 + 128) >> 8;
}

std::uint8_t E72Animator::PopupAlpha() const noexcept
{
    if (!m_popupActive)
    {
        return 255U;
    }
    const auto elapsed = static_cast<std::uint32_t>(m_nowMs - m_popupStartMs);
    const std::uint32_t q = EaseOutQuadQ8(elapsed, kPopupDurationMs);
    const std::uint32_t p = m_popupReverse ? (256U - q) : q;
    return static_cast<std::uint8_t>(std::min<std::uint32_t>((p * 255U) >> 8, 255U));
}

std::int32_t E72Animator::ModeSlideOffsetX() const noexcept
{
    if (!m_modeActive)
    {
        return 0;
    }
    const auto elapsed = static_cast<std::uint32_t>(m_nowMs - m_modeStartMs);
    const std::int32_t q = EaseInOutCubicQ8(elapsed, kModeDurationMs);
    const std::int32_t rem = ((256 - q) * 320 + 128) >> 8;
    return (m_modeDir >= 0) ? rem : -rem;
}

std::uint16_t E72Animator::FolderScaleQ8() const noexcept
{
    if (!m_folderActive)
    {
        return 256U;
    }
    const auto elapsed = static_cast<std::uint32_t>(m_nowMs - m_folderStartMs);
    const std::uint32_t q = EaseOutCubicQ8(elapsed, kFolderDurationMs);
    const std::uint32_t p = m_folderReverse ? (256U - q) : q;
    return static_cast<std::uint16_t>(61U + ((195U * p) >> 8));
}

std::uint8_t E72Animator::FolderAlpha() const noexcept
{
    if (!m_folderActive)
    {
        return 255U;
    }
    const auto elapsed = static_cast<std::uint32_t>(m_nowMs - m_folderStartMs);
    const std::uint32_t q = EaseOutCubicQ8(elapsed, kFolderDurationMs);
    const std::uint32_t p = m_folderReverse ? (256U - q) : q;
    return static_cast<std::uint8_t>(std::min<std::uint32_t>((p * 255U) >> 8, 255U));
}

} // namespace gbx::apps::desktop_shell::e72_ui
