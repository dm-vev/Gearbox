// Gearbox6 OS - context actions shared by the renderer and input dispatch.
#pragma once
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
namespace gbx::apps::desktop_shell::views
{
inline ShellInputEvent NavigationEvent(ShellInputEvent ev, ShellViewMode mode,
                                       MenuModalKind modal) noexcept
{
    if (ev.key == ShellKey::Backspace &&
        (modal != MenuModalKind::None || mode == ShellViewMode::MainMenu ||
         mode == ShellViewMode::TaskSwitcher))
        ev.key = ShellKey::Back;
    return ev;
}

inline int SoftKeyTop(const DesktopShell& sh) noexcept
{
    if (sh.ViewMode() != ShellViewMode::ActiveApp)
        return 216;
    const auto app = sh.CurrentApp();
    if (app == ActiveAppId::MailClient)
        return 219;
    if (app == ActiveAppId::PocketPim)
    {
        const auto& tree = DesktopShell::LastUiTree();
        if (tree.NodeCount() > 1 && tree.Node(1).fixedH == 21)
            return 219;
    }
    return 216;
}
bool CalculatorTap(DesktopShell&, const api::input::TouchGestureEvent&, std::uint64_t) noexcept;
bool AppControlTap(DesktopShell&, const api::user_interface::tree::UiHitResult&, int, int,
                   std::uint64_t) noexcept;
std::string_view LeftAction(const DesktopShell&) noexcept;
} // namespace gbx::apps::desktop_shell::views
