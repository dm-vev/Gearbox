// Gearbox6 OS — per-shell touch tracking in the existing PSRAM shell slot.
#pragma once
#include "gbx/Api/Input/TouchGestureRecognizer.hpp"
#include "gbx/Api/UserInterface/UiGestureRouter.hpp"
#include "gbx/Applications/DesktopShell/ShellTypes.hpp"

namespace gbx::apps::desktop_shell
{
struct ShellTouchState
{
    api::user_interface::tree::UiGestureRouter router{
        api::input::TouchGestureRecognizer::kDragStepPx - 1};
    ActiveAppId app{};
    ShellViewMode view{};
    MenuModalKind modal{};
    std::uint8_t tab{};
    std::int32_t pixels{};
    bool stepped{};
    bool scrolling{};
};
} // namespace gbx::apps::desktop_shell
