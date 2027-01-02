/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   E72Animator.hpp
 *
 * Fixed-point UI animation state for focus slides, popups, and transitions.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <cstdint>

namespace gbx::apps::desktop_shell::e72_ui
{

/// @brief Compact screen-space rectangle used for animated focus interpolation.
struct AnimRect
{
    std::int16_t x{0};
    std::int16_t y{0};
    std::int16_t w{0};
    std::int16_t h{0};
};

/// @brief Fixed-point 30 FPS theme-transition animator kept under 100 bytes.
class E72Animator final
{
public:
#if defined(GEARBOX_TARGET_ESP32S3)
    // Keep the panel timings tuned for the T-Deck SPI transfer cadence.
    static constexpr std::uint32_t kMenuDurationMs = 240U;
    static constexpr std::uint32_t kFocusDurationMs = 170U;
    static constexpr std::uint32_t kPopupDurationMs = 200U;
    static constexpr std::uint32_t kModeDurationMs = 240U;
    static constexpr std::uint32_t kFolderDurationMs = 220U;
#else
    // Nominal E72 transition timings at 30 FPS.
    static constexpr std::uint32_t kMenuDurationMs = 180U;
    static constexpr std::uint32_t kFocusDurationMs = 110U;
    static constexpr std::uint32_t kPopupDurationMs = 140U;
    static constexpr std::uint32_t kModeDurationMs = 180U;
    static constexpr std::uint32_t kFolderDurationMs = 160U;
#endif
    static constexpr std::uint32_t kSwirlPeriodMs = 1200U;

    /// @brief Enables or disables transition animations (jumps straight to target when disabled).
    void SetEnabled(bool enabled) noexcept { m_enabled = enabled; }
    [[nodiscard]] bool Enabled() const noexcept { return m_enabled; }

    /// @brief Advances all active transitions to @p nowMs and retires finished animations.
    void Tick(std::uint64_t nowMs) noexcept;

    void StartMenuOpen(std::uint64_t nowMs) noexcept;
    void StartMenuClose(std::uint64_t nowMs) noexcept;
    void StartFocusGlide(const AnimRect& from, const AnimRect& to, std::uint64_t nowMs) noexcept;
    void StartPopup(bool opening, std::uint64_t nowMs) noexcept;
    void StartModeSlide(std::int8_t direction, std::uint64_t nowMs) noexcept;
    void StartFolderZoom(std::int16_t originX, std::int16_t originY, bool opening,
                         std::uint64_t nowMs) noexcept;

    [[nodiscard]] bool IsAnimating() const noexcept;
    [[nodiscard]] AnimRect FocusRect() const noexcept { return CurrentFocusRect(m_focusTo); }
    [[nodiscard]] bool FocusOnly() const noexcept
    {
        return m_focusActive && !m_menuActive && !m_popupActive && !m_modeActive && !m_folderActive;
    }
    [[nodiscard]] std::uint16_t MenuProgressQ8() const noexcept;
    [[nodiscard]] bool MenuIsOpenAnim() const noexcept { return m_menuActive; }
    [[nodiscard]] bool FocusActive() const noexcept { return m_focusActive; }
    [[nodiscard]] AnimRect CurrentFocusRect(const AnimRect& fallback) const noexcept;
    [[nodiscard]] std::int32_t PopupOffsetY() const noexcept;
    [[nodiscard]] std::uint8_t PopupAlpha() const noexcept;
    [[nodiscard]] std::int32_t ModeSlideOffsetX() const noexcept;
    [[nodiscard]] std::uint16_t FolderScaleQ8() const noexcept;
    [[nodiscard]] std::uint8_t FolderAlpha() const noexcept;
    [[nodiscard]] std::int16_t FolderOriginX() const noexcept { return m_folderOx; }
    [[nodiscard]] std::int16_t FolderOriginY() const noexcept { return m_folderOy; }
    [[nodiscard]] bool FolderActive() const noexcept { return m_folderActive; }
    [[nodiscard]] std::uint16_t SwirlAngleDeg() const noexcept { return m_swirlDeg; }

private:
    static std::uint16_t EaseOutCubicQ8(std::uint32_t elapsed, std::uint32_t duration) noexcept;
    static std::uint16_t EaseOutQuadQ8(std::uint32_t elapsed, std::uint32_t duration) noexcept;
    static std::uint16_t EaseInOutCubicQ8(std::uint32_t elapsed, std::uint32_t duration) noexcept;

    std::uint64_t m_nowMs{0ULL};
    std::uint64_t m_menuStartMs{0ULL};
    std::uint64_t m_focusStartMs{0ULL};
    std::uint64_t m_popupStartMs{0ULL};
    std::uint64_t m_modeStartMs{0ULL};
    std::uint64_t m_folderStartMs{0ULL};
    AnimRect m_focusFrom{};
    AnimRect m_focusTo{};
    std::int16_t m_folderOx{160};
    std::int16_t m_folderOy{117};
    std::uint16_t m_swirlDeg{0U};
    std::int8_t m_modeDir{1};
    bool m_enabled{true};
    bool m_menuActive{false};
    bool m_menuReverse{false};
    bool m_focusActive{false};
    bool m_popupActive{false};
    bool m_popupReverse{false};
    bool m_modeActive{false};
    bool m_folderActive{false};
    bool m_folderReverse{false};
};

} // namespace gbx::apps::desktop_shell::e72_ui
