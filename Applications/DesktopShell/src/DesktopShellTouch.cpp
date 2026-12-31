/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellTouch.cpp
 * Gesture-driven touch dispatch across Home, Menu, Calc, Media, Maps, and apps.
 */
#include "DesktopShellAppSeeds.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include <algorithm>
#include <array>
#include "DesktopShellMapsState.hpp"
#include "DesktopShellMediaState.hpp"

namespace gbx::apps::desktop_shell
{
namespace
{
using K = api::input::TouchGestureKind;
using SK = ShellKey;
using Ev = api::input::TouchGestureEvent;
using namespace e72_ui;
using i32 = std::int32_t;
using sz = std::size_t;
using u8 = std::uint8_t;
using u64 = std::uint64_t;

[[nodiscard]] constexpr i32 AbsI32(i32 v) noexcept { return (v < 0) ? -v : v; }
[[nodiscard]] constexpr bool IsTap(K k) noexcept { return k == K::Tap || k == K::DoubleTap; }
[[nodiscard]] constexpr bool InRect(i32 x, i32 y, i32 x0, i32 y0, i32 x1, i32 y1) noexcept
{
    return x >= x0 && x <= x1 && y >= y0 && y <= y1;
}
[[nodiscard]] constexpr sz ClampSz(i32 v, i32 hi) noexcept
{
    return static_cast<sz>(std::clamp<i32>(v, 0, hi));
}
[[nodiscard]] constexpr bool IsEdgeOrigin(const Ev& g) noexcept
{
    return g.startX <= api::input::TouchGestureRecognizer::kEdgeRightStartMaxX ||
           g.startY >= api::input::TouchGestureRecognizer::kEdgeUpStartMinY;
}
[[nodiscard]] constexpr sz FolderSlotCount(E72FolderId f) noexcept
{
    return (f == E72FolderId::Office || f == E72FolderId::ControlPanel)
               ? 6U
               : (f == E72FolderId::Media ? 4U : (f == E72FolderId::Games ? 3U : 12U));
}
[[nodiscard]] constexpr u8 SubTabCount(ActiveAppId a) noexcept
{
    return (a == ActiveAppId::Profiles)
               ? 5U
               : ((a == ActiveAppId::Clock || a == ActiveAppId::PocketPim)
                      ? 4U
                      : (a == ActiveAppId::SecurityVault ? 3U : 0U));
}
void SendKey(DesktopShell& sh, SK key, char ch, u64 nowMs) noexcept
{
    sh.HandleInput(ShellInputEvent{key, ch, true}, nowMs);
}
void ActivateRow(DesktopShell& sh, sz row, u64 nowMs) noexcept
{
    sh.SetActiveCursor(row);
    SendKey(sh, SK::Enter, '\0', nowMs);
}
void ScrollVertical(DesktopShell& sh, const Ev& g, u64 nowMs) noexcept
{
    const bool dragV = (g.kind == K::DragStep && !IsEdgeOrigin(g) &&
                        AbsI32(g.deltaY) >= AbsI32(g.deltaX) && g.deltaY != 0);
    if (g.kind == K::SwipeUp || g.kind == K::SwipeDown || dragV)
    {
        SendKey(sh, (g.kind == K::SwipeUp || (dragV && g.deltaY < 0)) ? SK::Down : SK::Up, '\0',
                nowMs);
    }
}

} // namespace

struct TouchDispatch
{
    static void SoftKey(DesktopShell& sh, i32 x, u64 nowMs) noexcept
    {
        if (x < 116 || x > 204)
        {
            const bool sel = (sh.m_modalKind != MenuModalKind::None) ||
                             (sh.m_viewMode == ShellViewMode::TaskSwitcher) ||
                             (sh.m_viewMode == ShellViewMode::OobeWizard);
            return SendKey(sh, (x > 204) ? SK::Back : (sel ? SK::Enter : SK::Menu), '\0', nowMs);
        }
        const bool closeSw = (sh.m_modalKind == MenuModalKind::None) &&
                             (sh.m_viewMode == ShellViewMode::TaskSwitcher);
        sh.m_modalKind = MenuModalKind::None;
        sh.m_taskCursor = 0U;
        sh.m_viewMode = closeSw ? ShellViewMode::HomeGrid : ShellViewMode::TaskSwitcher;
    }

    static void Modal(DesktopShell& sh, const Ev& g, u64 nowMs) noexcept
    {
        (g.kind == K::EdgeSwipeRight || (IsTap(g.kind) && !InRect(g.x, g.y, 76, 55, 273, 210)))
            ? SendKey(sh, SK::Back, '\0', nowMs)
            : (IsTap(g.kind) ? (sh.m_modalCursor = ClampSz((g.y >= 59) ? ((g.y - 59) / 21) : 0, 5),
                                SendKey(sh, SK::Enter, '\0', nowMs))
                             : ScrollVertical(sh, g, nowMs));
    }

    static void Home(DesktopShell& sh, const Ev& g, u64 nowMs) noexcept
    {
        if (IsTap(g.kind))
        {
            if (sh.m_homeMode == E72HomeMode::Basic)
            {
                return sh.OpenMainMenu(nowMs);
            }
            if (InRect(g.x, g.y, 3, 28, 61, 85) || InRect(g.x, g.y, 234, 190, 310, 212))
            {
                return sh.OpenApp((g.x <= 61) ? ActiveAppId::Clock : ActiveAppId::MailClient,
                                  nowMs);
            }
            if (InRect(g.x, g.y, 76, 25, 309, 61) || InRect(g.x, g.y, 65, 64, 319, 178))
            {
                sh.m_standbyFocus =
                    (g.y <= 61) ? ClampSz((g.x - 76) / 39, 5) : (6U + ClampSz((g.y - 64) / 23, 4));
                SendKey(sh, SK::Enter, '\0', nowMs);
            }
            return;
        }
        const E72HomeMode nextMode = (sh.m_homeMode == E72HomeMode::Business)
                                         ? E72HomeMode::Personal
                                         : E72HomeMode::Business;
        (g.kind == K::EdgeSwipeUp)                            ? sh.OpenMainMenu(nowMs)
        : (g.kind == K::SwipeLeft || g.kind == K::SwipeRight) ? sh.SetHomeMode(nextMode, nowMs)
        : (g.kind == K::EdgeSwipeRight || g.kind == K::LongPress)
            ? SendKey(sh, (g.kind == K::LongPress) ? SK::Char : SK::Back,
                      (g.kind == K::LongPress) ? ' ' : '\0', nowMs)
            : ScrollVertical(sh, g, nowMs);
    }

    static void Menu(DesktopShell& sh, const Ev& g, u64 nowMs) noexcept
    {
        if (IsTap(g.kind))
        {
            const sz count = FolderSlotCount(sh.m_activeFolder);
            const bool grid =
                (sh.m_menuStyle == E72MenuStyle::Grid) && InRect(g.x, g.y, 0, 26, 319, 211);
            const bool list =
                (sh.m_menuStyle == E72MenuStyle::List) && InRect(g.x, g.y, 2, 28, 309, 207);
            const sz first = (sh.m_homeCursor >= 5U) ? (sh.m_homeCursor - 4U) : 0U;
            const sz idx = grid ? (ClampSz((g.y - 26) / 62, 2) * 4U + ClampSz(g.x / 80, 3))
                                : (list ? (first + ClampSz((g.y - 28) / 36, 4)) : count);
            if (idx < count)
            {
                sh.m_homeCursor = idx;
                sh.ActivateMenuSlot(idx, nowMs);
            }
            return;
        }
        (g.kind == K::EdgeSwipeUp)                            ? sh.ReturnHome()
        : (g.kind == K::SwipeLeft || g.kind == K::SwipeRight) ? sh.ToggleMenuStyle()
        : (g.kind == K::EdgeSwipeRight || g.kind == K::LongPress)
            ? SendKey(sh, (g.kind == K::LongPress) ? SK::Menu : SK::Back, '\0', nowMs)
            : ScrollVertical(sh, g, nowMs);
    }

    static void TaskSearch(DesktopShell& sh, const Ev& g, u64 nowMs) noexcept
    {
        if (g.kind == K::EdgeSwipeRight || g.kind == K::EdgeSwipeUp)
        {
            return sh.ReturnHome();
        }
        if (sh.m_viewMode == ShellViewMode::TaskSwitcher)
        {
            return IsTap(g.kind) ? (InRect(g.x, g.y, 22, 58, 298, 178)
                                        ? (sh.m_taskCursor = ClampSz((g.x - 22) / 69, 3),
                                           sh.OpenApp(sh.m_recentApps[sh.m_taskCursor], nowMs))
                                        : sh.ReturnHome())
                                 : static_cast<void>(0);
        }
        (IsTap(g.kind) && InRect(g.x, g.y, 0, 28, 319, 183))
            ? (sh.m_searchCursor = static_cast<sz>((g.y - 28) / 26),
               SendKey(sh, SK::Enter, '\0', nowMs))
            : ScrollVertical(sh, g, nowMs);
    }

    static bool Calc(DesktopShell& sh, const Ev& g, u64 nowMs) noexcept
    {
        if (!IsTap(g.kind))
        {
            return false;
        }
        if ((sh.m_activeSubTab % 3U) == 0U && InRect(g.x, g.y, 4, 96, 319, 215))
        {
            const sz k = ClampSz((g.y - 96) / 29, 3) * 4U + ClampSz((g.x - 4) / 63, 3);
            SendKey(sh, SK::Char,
                    (g.x >= 256) ? ((g.y < 152) ? 'C' : '=') : views::app_seeds::kCalcPadKeys[k],
                    nowMs);
        }
        return (sh.m_activeSubTab % 3U) == 0U ||
               (InRect(g.x, g.y, 0, 22, 319, 45) &&
                (sh.SetActiveSubTab(static_cast<u8>(ClampSz((g.x * 3) / 320, 2))), true));
    }

    static bool Media(DesktopShell& sh, const Ev& g, u64 nowMs) noexcept
    {
        namespace md = views::media_detail;
        auto* st = sh.ActiveStateAs<md::MediaViewState>();
        const bool tap = IsTap(g.kind);
        if (st == nullptr || !(tap || g.kind == K::DragStep))
        {
            return false;
        }
        if (tap && st->tab != md::kTabLibrary && InRect(g.x, g.y, 0, 22, 319, 45))
        {
            return (st->tab = static_cast<u8>(ClampSz(g.x / 80, 3)), sh.SetActiveCursor(0U), true);
        }
        if (st->tab == md::kTabLibrary && tap && InRect(g.x, g.y, 0, 26, 319, 213))
        {
            return ActivateRow(sh, ClampSz((g.y - 26) / 30, 5), nowMs), true;
        }
        if (st->tab == md::kTabPlaying && InRect(g.x, g.y, 44, 135, 276, 165))
        {
            const u64 pct = static_cast<u64>(std::clamp<i32>(((g.x - 56) * 100) / 208, 0, 100));
            const auto liveTr = st->deck.CurrentTrack();
            if (st->liveMode && !liveTr.has_value()) return true;
            const sz i = std::min(st->deck.CurrentTrackIndex(), md::kSeedTracks.size() - 1U);
            const std::uint32_t dur = liveTr ? liveTr->durationMs : md::kSeedTracks[i].durationMs;
            return (void)st->deck.SeekMs(static_cast<std::uint32_t>((dur * pct) / 100ULL)), true;
        }
        if (st->tab == md::kTabPlaying && tap && InRect(g.x, g.y, 84, 168, 236, 215))
        {
            return SendKey(sh, (g.x < 135) ? SK::Left : ((g.x <= 185) ? SK::Enter : SK::Right),
                           '\0', nowMs),
                   true;
        }
        if (st->tab == md::kTabEq && InRect(g.x, g.y, 0, 48, 310, 214))
        {
            const auto b = static_cast<u8>(ClampSz((g.x - 36) / 55, 4));
            const auto db =
                static_cast<std::int8_t>(std::clamp<i32>(12 - ((g.y - 102) * 24) / 84, -12, 12));
            (tap && g.y <= 82)
                ? SendKey(sh, SK::Enter, '\0', nowMs)
                : ((g.x >= 34 && g.y >= 84) ? (st->focusBand = b, st->dbValues[b] = db, void())
                                            : void());
            return true;
        }
        return (st->tab == md::kTabVoice && tap && InRect(g.x, g.y, 0, 78, 319, 144))
                   ? (st->recBtnFocus = (g.x < 112) ? 0U : ((g.x < 208) ? 1U : 2U),
                      SendKey(sh, SK::Enter, '\0', nowMs), true)
                   : false;
    }

    static bool Maps(DesktopShell& sh, const Ev& g, u64 nowMs) noexcept
    {
        namespace mp = views::maps_detail;
        auto* st = sh.ActiveStateAs<mp::MapsViewState>();
        const bool tap = IsTap(g.kind);
        if (st == nullptr)
        {
            return false;
        }
        if (st->popupOpen && tap)
        {
            InRect(g.x, g.y, 4, 74, 172, 215) ? (st->popupCursor = ClampSz((g.y - 78) / 21, 5),
                                                 SendKey(sh, SK::Enter, '\0', nowMs))
                                              : static_cast<void>(st->popupOpen = false);
            return true;
        }
        if (tap && InRect(g.x, g.y, 0, 22, 319, 45))
        {
            st->tab = static_cast<u8>(ClampSz(g.x / 80, 3));
            return sh.SetActiveCursor((st->tab == mp::kTabPins) ? 1U : 0U), true;
        }
        if (st->tab == mp::kTabMap || st->tab == mp::kTabRoute)
        {
            if ((tap && InRect(g.x, g.y, 292, 72, 319, 170)) || g.kind == K::DoubleTap)
            {
                return SendKey(sh, SK::Char, (g.kind == K::DoubleTap || g.y < 120) ? '+' : '-',
                               nowMs),
                       true;
            }
            if (g.kind == K::DragStep && !IsEdgeOrigin(g))
            {
                return (st->panX -= g.deltaX, st->panY -= g.deltaY,
                        st->viewer.PanPixels(-g.deltaX, -g.deltaY), true);
            }
        }
        return (st->tab == mp::kTabPins && tap && InRect(g.x, g.y, 0, 46, 319, 213))
                   ? (ActivateRow(sh, static_cast<sz>((g.y - 46) / 42), nowMs), true)
                   : false;
    }

    static void ActiveApp(DesktopShell& sh, const Ev& g, u64 nowMs) noexcept
    {
        if (g.kind == K::EdgeSwipeRight || g.kind == K::LongPress || g.kind == K::EdgeSwipeUp)
        {
            return (g.kind == K::EdgeSwipeUp)
                       ? sh.ReturnHome()
                       : SendKey(sh, (g.kind == K::EdgeSwipeRight) ? SK::Back : SK::Menu, '\0',
                                 nowMs);
        }
        if ((sh.m_activeApp == ActiveAppId::Calculator && Calc(sh, g, nowMs)) ||
            (sh.m_activeApp == ActiveAppId::MediaPlayer && Media(sh, g, nowMs)) ||
            (sh.m_activeApp == ActiveAppId::OfflineMaps && Maps(sh, g, nowMs)) ||
            (sh.m_activeApp == ActiveAppId::Profiles && IsTap(g.kind) &&
             views::HandleProfilesAppTouch(sh, g.x, g.y, nowMs)))
            return;
        if (IsTap(g.kind) && InRect(g.x, g.y, 0, 22, 319, 215))
        {
            const u8 tabs = SubTabCount(sh.m_activeApp);
            (g.y > 45) ? ActivateRow(sh, static_cast<sz>((g.y - 46) / 28), nowMs)
            : (tabs > 0)
                ? (sh.SetActiveSubTab(static_cast<u8>(ClampSz((g.x * tabs) / 320, tabs - 1))),
                   sh.SetActiveCursor(0U))
                : SendKey(sh, SK::Tab, '\0', nowMs);
            return;
        }
        (g.kind == K::SwipeLeft || g.kind == K::SwipeRight) ? SendKey(sh, SK::Tab, '\0', nowMs)
                                                            : ScrollVertical(sh, g, nowMs);
    }
};

void DesktopShell::HandleTouchGesture(const Ev& g, u64 nowMs) noexcept
{
    if (g.kind == K::None)
    {
        return;
    }
    m_lastNowMs = nowMs;
    if (!HandleTreeTouchOverlay(g, nowMs))
    {
        const auto vm = m_viewMode;
        (IsTap(g.kind) && (g.y >= 212 || g.startY >= 214))
            ? TouchDispatch::SoftKey(*this, g.x, nowMs)
        : (m_modalKind != MenuModalKind::None) ? TouchDispatch::Modal(*this, g, nowMs)
        : (vm == ShellViewMode::HomeGrid)      ? TouchDispatch::Home(*this, g, nowMs)
        : (vm == ShellViewMode::MainMenu)      ? TouchDispatch::Menu(*this, g, nowMs)
        : (vm == ShellViewMode::ActiveApp)     ? TouchDispatch::ActiveApp(*this, g, nowMs)
                                               : TouchDispatch::TaskSearch(*this, g, nowMs);
    }
    m_dirty = true;
    SyncStatusBar(nowMs);
}

} // namespace gbx::apps::desktop_shell
