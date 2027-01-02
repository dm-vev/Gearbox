// Gearbox6 OS - desktop touch gestures and menu hit testing.
#include "DesktopShellActions.hpp"
#include "DesktopShellAppSeeds.hpp"
#include "gbx/Api/UserInterface/UiGestureRouter.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>

#include "DesktopShellMapsState.hpp"
#include "DesktopShellMediaState.hpp"
#include "DesktopShellMenuDefs.hpp"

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

[[nodiscard]] constexpr bool IsTap(K k) noexcept
{
    return k == K::Tap || k == K::DoubleTap;
}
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
constexpr sz FolderSlotCount(E72FolderId f) noexcept
{
    return f == E72FolderId::ControlPanel ? menu_defs::kControlFolder.size()
           : f == E72FolderId::Office     ? 6U
           : f == E72FolderId::Media      ? 4U
           : f == E72FolderId::Games      ? 3U
                                          : 12U;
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
                        std::abs(g.deltaY) >= std::abs(g.deltaX) && g.deltaY != 0);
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
        const bool modal = sh.m_modalKind != MenuModalKind::None;
        const bool tasks = sh.m_viewMode == ShellViewMode::TaskSwitcher;
        if (x < 106 || x >= 213)
            return SendKey(sh, x >= 213 ? SK::Back : (modal || tasks ? SK::Enter : SK::Menu), 0,
                           nowMs);
        if (modal)
            return;
        if (tasks)
            return sh.ReturnHome();
        sh.m_taskCursor = 0;
        sh.m_viewMode = ShellViewMode::TaskSwitcher;
    }

    static void Modal(DesktopShell& sh, const Ev& g, u64 nowMs) noexcept
    {
        if (g.kind == K::EdgeSwipeRight)
            return SendKey(sh, SK::Back, 0, nowMs);
        if (!IsTap(g.kind))
            return ScrollVertical(sh, g, nowMs);
        const auto& tree = DesktopShell::LastUiTree();
        const auto hit = api::user_interface::tree::UiGestureRouter::HitTestTree(tree, g.x, g.y);
        if (hit.m_kind == api::user_interface::tree::UiNodeKind::PopupMenu &&
            tree.Node(hit.m_nodeId).h == 155)
        {
            if (hit.m_subIndex >= 0)
            {
                sh.m_modalCursor = static_cast<sz>(hit.m_subIndex);
                SendKey(sh, SK::Enter, 0, nowMs);
            }
            return;
        }
        // A keyboard event can open the menu before the next frame.
        if (!sh.m_hasFullFrameRendered && InRect(g.x, g.y, 80, 61, 257, 198))
        {
            sh.m_modalCursor = static_cast<sz>((g.y - 61) / 23);
            return SendKey(sh, SK::Enter, 0, nowMs);
        }
        SendKey(sh, SK::Back, 0, nowMs);
    }

    static void Home(DesktopShell& sh, const Ev& g, u64 nowMs) noexcept
    {
        if (IsTap(g.kind))
        {
            if (sh.m_homeMode == E72HomeMode::Basic)
            {
                return sh.OpenMainMenu(nowMs);
            }
            const i32 offset = sh.m_animator.ModeSlideOffsetX();
            i32 x = g.x - offset;
            auto mode = sh.m_homeMode;
            if (x < 0 || x >= 320)
            {
                x = (x + 320) % 320;
                mode =
                    mode == E72HomeMode::Business ? E72HomeMode::Personal : E72HomeMode::Business;
            }
            if ((!sh.m_liveCtx || sh.m_liveClock.synced) && InRect(x, g.y, 3, 26, 60, 82))
                return sh.OpenApp(ActiveAppId::Clock, nowMs);
            if ((!sh.m_liveCtx || sh.m_statusBar.m_unreadCount) &&
                InRect(x, g.y, 234, 196, 309, 218))
            {
                const auto& counts = sh.m_indicators;
                return sh.OpenApp(!sh.m_liveCtx || counts.mail ? ActiveAppId::MailClient
                                  : counts.telegram            ? ActiveAppId::TelegramCommunicator
                                                               : ActiveAppId::MeshCommunicator,
                                  nowMs);
            }
            if (InRect(x, g.y, 76, 24, 309, 58) || InRect(x, g.y, 65, 62, 318, 176))
            {
                sh.m_standbyFocus =
                    g.y <= 58 ? ClampSz((x - 76) / 39, 5) : 6U + ClampSz((g.y - 62) / 23, 4);
                sh.ActivateStandby(mode, nowMs);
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
            const bool settings = sh.m_activeFolder == E72FolderId::ControlPanel;
            const bool grid = !settings && sh.m_menuStyle == E72MenuStyle::Grid;
            if (settings && (g.y == 87 || g.y == 148))
                return;
            if (grid && sh.m_animator.MenuProgressQ8() != 256 && sh.m_hasFullFrameRendered)
            {
                const auto& tree = DesktopShell::LastUiTree();
                sz slot = 0;
                for (sz i = 0; i < tree.NodeCount(); ++i)
                {
                    const auto& node = tree.Node(static_cast<DesktopShell::NodeId>(i));
                    if (node.kind != api::user_interface::tree::UiNodeKind::MenuGridItem)
                        continue;
                    if (node.alpha &&
                        InRect(g.x, g.y, node.x, node.y, node.x + node.w - 1, node.y + node.h - 1))
                        sh.m_homeCursor = slot;
                    ++slot;
                }
                const auto hit =
                    api::user_interface::tree::UiGestureRouter::HitTestTree(tree, g.x, g.y);
                if (slot == count &&
                    hit.m_kind == api::user_interface::tree::UiNodeKind::MenuGridItem &&
                    tree.Node(hit.m_nodeId).alpha)
                    return sh.ActivateMenuSlot(sh.m_homeCursor, nowMs);
                if (slot == count)
                    return;
            }
            const sz last = settings ? 2 : 4;
            const sz first = std::max(sh.m_homeCursor, last) - last;
            const sz idx = grid && InRect(g.x, g.y, 0, 24, 319, 209)
                               ? ((g.y - 24) / 62 * 4 + g.x / 80)
                               : (!grid && InRect(g.x, g.y, 2, 27, 308, settings ? 208 : 206)
                                      ? first + (g.y - 27) / (settings ? 61 : 36)
                                      : count);
            if (idx < count)
            {
                sh.m_homeCursor = idx;
                sh.ActivateMenuSlot(idx, nowMs);
            }
            return;
        }
        (g.kind == K::EdgeSwipeUp)                            ? sh.ReturnHome()
        : (g.kind == K::SwipeLeft || g.kind == K::SwipeRight) ? SendKey(sh, SK::Tab, 0, nowMs)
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
            if (g.kind == K::SwipeLeft || g.kind == K::SwipeRight)
                return SendKey(sh, g.kind == K::SwipeLeft ? SK::Right : SK::Left, 0, nowMs);
            if (!IsTap(g.kind))
                return;
            if (!InRect(g.x, g.y, 22, 58, 297, 177))
                return SendKey(sh, SK::Back, 0, nowMs);
            if (!InRect(g.x, g.y, 28, 87, 291, 168) || (g.x - 28) % 66 >= 64)
                return;
            const auto idx = static_cast<sz>((g.x - 28) / 66);
            if (sh.m_recentApps[idx] != ActiveAppId::None)
            {
                sh.m_taskCursor = idx;
                SendKey(sh, SK::Enter, 0, nowMs);
            }
            return;
        }
        if (!IsTap(g.kind))
            return ScrollVertical(sh, g, nowMs);
        if (!InRect(g.x, g.y, 4, 28, 315, 181) || (g.y - 28) % 26 >= 24)
            return;
        const auto row = (sh.m_searchCursor > 5U ? sh.m_searchCursor - 5U : 0U) +
                         static_cast<sz>((g.y - 28) / 26);
        std::array<launcher::SearchResult, launcher::LauncherModel::kCatalogSize> hits{};
        if (row < sh.m_launcher.Search(sh.m_searchQuery.view(), hits))
        {
            sh.m_searchCursor = row;
            SendKey(sh, SK::Enter, 0, nowMs);
        }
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
        if (st->popupOpen)
            return true;
        if (tap && st->tab == mp::kTabPins && InRect(g.x, g.y, 0, 24, 319, 45))
        {
            st->tab = static_cast<u8>(g.x / 80);
            return true;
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
        if (st->tab == mp::kTabPins && tap && InRect(g.x, g.y, 0, 46, 311, 213))
        {
            const auto count = (st->liveMode ? 0U : mp::kSeedPins.size()) + st->customPinCount;
            const auto first = sh.ActiveCursor() >= mp::kVisiblePinRows
                                   ? sh.ActiveCursor() + 1 - mp::kVisiblePinRows
                                   : 0;
            const auto row = first + static_cast<sz>((g.y - 46) / 42);
            if (row < count)
                ActivateRow(sh, row, nowMs);
        }
        return tap;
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
        if ((sh.m_activeApp == ActiveAppId::Calculator && views::CalculatorTap(sh, g, nowMs)) ||
            (sh.m_activeApp == ActiveAppId::MediaPlayer &&
             views::media_detail::MediaTouch(sh, g, nowMs)) ||
            (sh.m_activeApp == ActiveAppId::OfflineMaps && Maps(sh, g, nowMs)))
        {
            return;
        }
        (g.kind == K::SwipeLeft || g.kind == K::SwipeRight) ? SendKey(sh, SK::Tab, '\0', nowMs)
                                                            : ScrollVertical(sh, g, nowMs);
    }
};

void DesktopShell::HandleTouchGesture(const Ev& g, u64 nowMs) noexcept
{
    if (g.kind == K::None || (IsTap(g.kind) && !InRect(g.x, g.y, 0, 0, 319, 239)))
    {
        return;
    }
    TickSecurity(nowMs, true);
    m_lastNowMs = nowMs;
    if (!HandleTreeTouchOverlay(g, nowMs))
    {
        const auto vm = m_viewMode;
        const auto x = (g.x - m_animator.ModeSlideOffsetX() + 320) % 320;
        const bool pill = vm == ShellViewMode::HomeGrid && m_modalKind == MenuModalKind::None &&
                          m_homeMode != E72HomeMode::Basic &&
                          (!m_liveCtx || m_statusBar.m_unreadCount) &&
                          InRect(x, g.y, 234, 196, 309, 218);
        (IsTap(g.kind) && g.y >= views::SoftKeyTop(*this) && !pill)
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
