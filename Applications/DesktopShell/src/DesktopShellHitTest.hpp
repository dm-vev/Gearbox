// Gearbox6 OS - gesture bounds and menu hit testing for the desktop shell.
#pragma once

#include "DesktopShellMenuDefs.hpp"
#include "gbx/Api/Input/TouchGestureRecognizer.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace gbx::apps::desktop_shell::touch_detail
{
[[nodiscard]] constexpr bool IsTap(api::input::TouchGestureKind kind) noexcept
{
    using api::input::TouchGestureKind;
    return kind == TouchGestureKind::Tap || kind == TouchGestureKind::DoubleTap;
}

[[nodiscard]] constexpr bool InRect(std::int32_t x, std::int32_t y, std::int32_t x0,
                                    std::int32_t y0, std::int32_t x1, std::int32_t y1) noexcept
{
    return x >= x0 && x <= x1 && y >= y0 && y <= y1;
}

[[nodiscard]] constexpr std::size_t ClampSz(std::int32_t value, std::int32_t hi) noexcept
{
    return static_cast<std::size_t>(std::clamp<std::int32_t>(value, 0, hi));
}

[[nodiscard]] constexpr bool IsEdgeOrigin(const api::input::TouchGestureEvent& g) noexcept
{
    return g.startX <= api::input::TouchGestureRecognizer::kEdgeRightStartMaxX ||
           g.startY >= api::input::TouchGestureRecognizer::kEdgeUpStartMinY;
}

[[nodiscard]] constexpr std::size_t FolderSlotCount(e72_ui::E72FolderId folder) noexcept
{
    using e72_ui::E72FolderId;
    switch (folder)
    {
    case E72FolderId::ControlPanel:
        return menu_defs::kControlFolder.size();
    case E72FolderId::Office:
        return menu_defs::kOfficeFolder.size();
    case E72FolderId::Media:
        return menu_defs::kMediaFolder.size();
    case E72FolderId::Games:
        return menu_defs::kGamesFolder.size();
    default:
        return menu_defs::kRootMenu.size();
    }
}
} // namespace gbx::apps::desktop_shell::touch_detail
