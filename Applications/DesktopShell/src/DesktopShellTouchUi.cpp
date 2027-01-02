// Gearbox6 OS - touch dispatch for shell, setup and applications.
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

#include "gbx/Api/UserInterface/UiGestureRouter.hpp"
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"

namespace gbx::apps::desktop_shell
{
namespace
{

using namespace api::user_interface::tree;

UiGestureRouter g_gestureRouter{};
std::int32_t g_scrollAccumPx{0};
ActiveAppId g_scrollApp{ActiveAppId::None};
bool g_dragEmittedScroll{false};

void SendKey(DesktopShell& sh, ShellKey key, std::uint64_t nowMs) noexcept
{
    sh.HandleInput(ShellInputEvent{key, '\0', true}, nowMs);
}

[[nodiscard]] bool IsSelectableRow(UiNodeKind k, bool setup = false) noexcept
{
    return (setup && k == UiNodeKind::InfoRow) || k == UiNodeKind::ListRow ||
           k == UiNodeKind::SettingRow || k == UiNodeKind::MailItemRow;
}

[[nodiscard]] bool TreeHasOpenPopup(const UiTree& tree) noexcept
{
    for (std::size_t i = 0U; i < tree.NodeCount(); ++i)
    {
        if (tree.Node(static_cast<NodeId>(i)).kind == UiNodeKind::PopupMenu)
        {
            return true;
        }
    }
    return false;
}

void StepActivateRowHit(DesktopShell& sh, const UiTree& tree, NodeId target,
                        std::uint64_t nowMs) noexcept
{
    std::int32_t targetIdx = -1, selectedIdx = -1, rowIdx = 0;
    for (std::size_t i = 0U; i < tree.NodeCount(); ++i)
    {
        const auto nid = static_cast<NodeId>(i);
        const UiNode& n = tree.Node(nid);
        if (IsSelectableRow(n.kind, sh.IsOobeActive()))
        {
            targetIdx = (nid == target) ? rowIdx : targetIdx;
            selectedIdx = ((n.flags & kFlagSelected) != 0U) ? rowIdx : selectedIdx;
            ++rowIdx;
        }
    }
    if (targetIdx < 0)
    {
        return;
    }
    if (selectedIdx >= 0)
    {
        const std::int32_t d = targetIdx - selectedIdx;
        for (std::int32_t s = 0; s < ((d < 0) ? -d : d); ++s)
        {
            SendKey(sh, (d > 0) ? ShellKey::Down : ShellKey::Up, nowMs);
        }
    }
    if (sh.IsOobeActive() && (tree.Node(target).flags & kFlagExpanded))
    {
        return;
    }
    SendKey(sh, ShellKey::Enter, nowMs);
}

void SwitchTabStripTarget(DesktopShell& sh, const UiNode& tn, std::int8_t subIdx,
                          std::uint64_t nowMs) noexcept
{
    if (subIdx < 0 || tn.userData == nullptr)
    {
        SendKey(sh, ShellKey::Tab, nowMs);
        return;
    }
    const auto* data = static_cast<const TabStripData*>(tn.userData);
    if (data->count == 0U)
    {
        return;
    }
    const auto sub = static_cast<std::uint8_t>(static_cast<std::uint8_t>(subIdx) % data->count);
    const auto cur = static_cast<std::uint8_t>(data->active % data->count);
    const auto steps = static_cast<std::uint8_t>((sub + data->count - cur) % data->count);
    const ShellKey key =
        (sh.CurrentApp() == ActiveAppId::MeshCommunicator) ? ShellKey::Right : ShellKey::Tab;
    for (std::uint8_t s = 0U; s < steps; ++s)
    {
        SendKey(sh, key, nowMs);
    }
}

void DispatchTapHit(DesktopShell& sh, const UiHitResult& hit, std::uint64_t nowMs) noexcept
{
    if (!hit.Valid())
    {
        return;
    }
    if (hit.m_kind == UiNodeKind::SoftKeyBar)
    {
        const bool confirm = (sh.ActiveModal() != MenuModalKind::None) ||
                             (sh.ViewMode() == ShellViewMode::TaskSwitcher) ||
                             (sh.ViewMode() == ShellViewMode::OobeWizard) ||
                             TreeHasOpenPopup(DesktopShell::LastUiTree());
        (hit.m_subIndex == 0)
            ? SendKey(sh, confirm ? ShellKey::Enter : ShellKey::Menu, nowMs)
            : ((hit.m_subIndex == 2) ? SendKey(sh, ShellKey::Back, nowMs) : static_cast<void>(0));
        return;
    }
    (hit.m_kind == UiNodeKind::TabStrip && hit.m_subIndex >= 0)
        ? SwitchTabStripTarget(sh, DesktopShell::LastUiTree().Node(hit.m_nodeId), hit.m_subIndex,
                               nowMs)
        : (IsSelectableRow(hit.m_kind, sh.IsOobeActive())
               ? StepActivateRowHit(sh, DesktopShell::LastUiTree(), hit.m_nodeId, nowMs)
               : SendKey(sh, ShellKey::Enter, nowMs));
}

bool HandleActiveAppTreeTap(DesktopShell& sh, const api::input::TouchGestureEvent& g,
                            std::uint64_t nowMs) noexcept
{
    const UiTree& tree = DesktopShell::LastUiTree();
    const bool hasPopup = TreeHasOpenPopup(tree);
    if (hasPopup && g.y >= 216)
    {
        if (g.x < 106 || g.x > 214)
        {
            SendKey(sh, (g.x > 214) ? ShellKey::Back : ShellKey::Enter, nowMs);
            return true;
        }
        return false;
    }
    if (g.y < 24 || g.y >= 216)
    {
        return false;
    }
    const auto hit = UiGestureRouter::HitTestTree(tree, g.x, g.y);
    if (hasPopup)
    {
        if (hit.m_kind == UiNodeKind::PopupMenu && hit.m_subIndex >= 0)
        {
            const auto& pn = tree.Node(hit.m_nodeId);
            const auto sub = static_cast<std::int32_t>(static_cast<std::uint8_t>(hit.m_subIndex));
            const std::int32_t d = sub - pn.i1;
            const ShellKey dir = (d > 0) ? ShellKey::Down : ShellKey::Up;
            for (std::int32_t s = 0; s < ((d < 0) ? -d : d); ++s)
            {
                SendKey(sh, dir, nowMs);
            }
            SendKey(sh, ShellKey::Enter, nowMs);
        }
        else
        {
            SendKey(sh, ShellKey::Back, nowMs);
        }
        return true;
    }
    const ActiveAppId app = sh.CurrentApp();
    if (app == ActiveAppId::Calculator || app == ActiveAppId::MediaPlayer ||
        app == ActiveAppId::OfflineMaps)
    {
        return false;
    }
    if (hit.m_kind == UiNodeKind::TabStrip && hit.m_subIndex >= 0)
    {
        SwitchTabStripTarget(sh, tree.Node(hit.m_nodeId), hit.m_subIndex, nowMs);
        return true;
    }
    if (IsSelectableRow(hit.m_kind))
    {
        StepActivateRowHit(sh, tree, hit.m_nodeId, nowMs);
        return true;
    }
    // Consume non-row content taps (ChatMessage, TextInput, TerminalPane, etc.) cleanly.
    return hit.Valid() || tree.NodeCount() > 0U;
}

} // namespace

void DesktopShell::HandleLockScreenTap(const api::user_interface::tree::UiHitResult& hit,
                                       std::uint64_t nowMs) noexcept
{
    if (!hit.Valid() || m_security.m_lock.m_pocketGuardArmed)
    {
        return;
    }
    if (hit.m_kind == UiNodeKind::SoftKeyBar)
    {
        (hit.m_subIndex == 0)
            ? static_cast<void>(SubmitLockPin(m_security.m_lock.m_enteredPin.view(), nowMs))
            : ((hit.m_subIndex == 2) ? SendKey(*this, ShellKey::Back, nowMs)
                                     : static_cast<void>(0));
        return;
    }
    if (hit.m_kind == UiNodeKind::ListRow)
    {
        const std::int32_t cellIdx = LastUiTree().Node(hit.m_nodeId).i2;
        if (cellIdx >= 0 && cellIdx < 12)
        {
            m_security.m_lock.m_keypadFocus = static_cast<std::uint8_t>(cellIdx);
            SendKey(*this, ShellKey::Enter, nowMs);
        }
    }
}

bool DesktopShell::HandleTreeTouchOverlay(const api::input::TouchGestureEvent& g,
                                          std::uint64_t nowMs) noexcept
{
    using K = api::input::TouchGestureKind;
    const bool isTap = (g.kind == K::Tap || g.kind == K::DoubleTap);
    if (m_modalKind == MenuModalKind::PowerMenu)
    {
        const auto hit = UiGestureRouter::HitTestTree(LastUiTree(), g.x, g.y);
        if (isTap && hit.m_kind == UiNodeKind::SoftKeyBar)
        {
            DispatchTapHit(*this, hit, nowMs);
            return true;
        }
        const bool sel = isTap && hit.m_kind == UiNodeKind::PopupMenu && hit.m_subIndex >= 0;
        sel ? static_cast<void>(m_security.m_powerCursor =
                                    static_cast<std::uint8_t>(hit.m_subIndex),
                                SendKey(*this, ShellKey::Enter, nowMs))
            : ((g.kind == K::EdgeSwipeRight || isTap) ? SendKey(*this, ShellKey::Back, nowMs)
                                                      : static_cast<void>(0));
        return true;
    }
    if (m_viewMode == ShellViewMode::LockScreen)
    {
        auto& lk = m_security.m_lock;
        (lk.m_pocketGuardArmed && (g.kind == K::EdgeSwipeRight || g.kind == K::SwipeRight))
            ? static_cast<void>(lk.m_pocketGuardArmed = lk.m_pocketFirstKeySeen = false,
                                m_dirty = true)
            : (isTap ? HandleLockScreenTap(UiGestureRouter::HitTestTree(LastUiTree(), g.x, g.y),
                                           nowMs)
                     : static_cast<void>(0));
        return true;
    }
    if (m_viewMode == ShellViewMode::OobeWizard)
    {
        (g.kind == K::EdgeSwipeRight)
            ? SendKey(*this, ShellKey::Back, nowMs)
            : (isTap ? DispatchTapHit(*this, UiGestureRouter::HitTestTree(LastUiTree(), g.x, g.y),
                                      nowMs)
                     : static_cast<void>(0));
        return true;
    }
    return (m_viewMode == ShellViewMode::ActiveApp && isTap)
               ? HandleActiveAppTreeTap(*this, g, nowMs)
               : false;
}

api::user_interface::tree::UiGestureEvent
DesktopShell::HandleTouch(const api::input::TouchEvent& touch) noexcept
{
    const auto p =
        (touch.contact_count > 0U) ? touch.contacts[0U].phase : api::input::TouchPhase::Cancelled;
    if (p == api::input::TouchPhase::Began || p == api::input::TouchPhase::Cancelled)
    {
        g_scrollAccumPx = 0;
        g_dragEmittedScroll = false;
    }
    const auto gest = g_gestureRouter.FeedTouch(touch, LastUiTree());
    ApplyTouchGesture(gest, touch.timestamp.nanoseconds() / 1'000'000ULL);
    return gest;
}

void DesktopShell::StepTouchGestures(std::uint64_t nowMs) noexcept
{
    ApplyTouchGesture(g_gestureRouter.Tick(nowMs, LastUiTree()), nowMs);
}

void DesktopShell::ApplyTouchGesture(const api::user_interface::tree::UiGestureEvent& gest,
                                     std::uint64_t nowMs) noexcept
{
    const auto k = gest.m_kind;
    if (k == UiGestureKind::None)
    {
        return;
    }
    if (m_viewMode == ShellViewMode::LockScreen && m_modalKind == MenuModalKind::None &&
        m_security.m_lock.m_pocketGuardArmed)
    {
        if (k == UiGestureKind::EdgeSwipeBack || k == UiGestureKind::SwipeRight)
        {
            m_security.m_lock.m_pocketGuardArmed = m_security.m_lock.m_pocketFirstKeySeen = false;
            m_dirty = true;
        }
        return;
    }
    if (k == UiGestureKind::EdgeSwipeBack || k == UiGestureKind::LongPress)
    {
        return SendKey(*this, (k == UiGestureKind::EdgeSwipeBack) ? ShellKey::Back : ShellKey::Menu,
                       nowMs);
    }
    if (k == UiGestureKind::ScrollStep || k == UiGestureKind::InertialScroll)
    {
        g_scrollAccumPx = (m_activeApp != g_scrollApp) ? 0 : g_scrollAccumPx;
        g_scrollApp = m_activeApp;
        g_dragEmittedScroll = g_dragEmittedScroll || (k == UiGestureKind::ScrollStep);
        for (g_scrollAccumPx += gest.m_deltaY; g_scrollAccumPx <= -22; g_scrollAccumPx += 22)
        {
            SendKey(*this, ShellKey::Down, nowMs);
        }
        for (; g_scrollAccumPx >= 22; g_scrollAccumPx -= 22)
        {
            SendKey(*this, ShellKey::Up, nowMs);
        }
        return;
    }
    if (k >= UiGestureKind::SwipeLeft && k <= UiGestureKind::SwipeDown)
    {
        const bool skip =
            g_dragEmittedScroll && (k == UiGestureKind::SwipeUp || k == UiGestureKind::SwipeDown);
        g_dragEmittedScroll = false;
        g_scrollAccumPx = 0;
        static constexpr std::array<ShellKey, 4U> kD{ShellKey::Right, ShellKey::Left,
                                                     ShellKey::Down, ShellKey::Up};
        const auto idx =
            static_cast<std::size_t>(k) - static_cast<std::size_t>(UiGestureKind::SwipeLeft);
        return skip ? void() : SendKey(*this, kD[idx], nowMs);
    }
    if (k == UiGestureKind::Tap || k == UiGestureKind::DoubleTap)
    {
        if (m_viewMode == ShellViewMode::TaskSwitcher || m_modalKind == MenuModalKind::PowerMenu ||
            (m_viewMode == ShellViewMode::ActiveApp && TreeHasOpenPopup(LastUiTree())))
        {
            const auto pos = gest.m_position;
            return HandleTouchGesture({api::input::TouchGestureKind::Tap, pos.x, pos.y}, nowMs);
        }
        if (m_viewMode == ShellViewMode::LockScreen)
        {
            return HandleLockScreenTap(gest.m_hit, nowMs);
        }
        if (gest.m_hit.m_kind == UiNodeKind::PopupMenu && gest.m_hit.m_subIndex >= 0)
        {
            m_modalCursor = static_cast<std::size_t>(gest.m_hit.m_subIndex);
            return SendKey(*this, ShellKey::Enter, nowMs);
        }
        DispatchTapHit(*this, gest.m_hit, nowMs);
    }
}

} // namespace gbx::apps::desktop_shell
