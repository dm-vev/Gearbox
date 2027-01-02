// E72 tabbed settings share a three-row viewport below the 22 px tab strip.
#pragma once
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include <algorithm>
#include <array>
#include <utility>

namespace gbx::apps::desktop_shell::views
{
struct ProfileRowSpec
{
    profiles::ProfileId id;
    std::string_view en, ru;
};
inline constexpr std::array<ProfileRowSpec, 5U> kProfileRows{{
    {profiles::ProfileId::Normal, "General", "Обычный"},
    {profiles::ProfileId::Silent, "Silent", "Без звука"},
    {profiles::ProfileId::Eco, "Meeting", "Совещание"},
    {profiles::ProfileId::Outdoor, "Outdoor", "На улице"},
    {profiles::ProfileId::Airplane, "Offline", "Автономный"},
}};

[[nodiscard]] constexpr std::size_t RowIndexForProfile(profiles::ProfileId id) noexcept
{
    for (std::size_t i = 0U; i < kProfileRows.size(); ++i)
    {
        if (kProfileRows[i].id == id)
        {
            return i;
        }
    }
    return 0U;
}

using SettingsRows = std::array<std::pair<std::string_view, std::string_view>, 4>;
inline void DrawSettingsRows(UiBuilder& b, NodeId body, const SettingsRows& rows,
                             std::size_t cursor) noexcept
{
    using namespace api::user_interface::tree;
    constexpr std::size_t visible = 3U;
    const auto current = std::min(cursor, rows.size() - 1);
    const auto first = current >= visible ? current + 1U - visible : 0U;
    for (std::size_t i = 0; i < visible; ++i)
    {
        const auto row = b.AddAbsolute(body, UiNodeKind::SettingRow, 2,
                                       static_cast<std::int16_t>(47 + 56 * i), 307, 55);
        if (row == kInvalidNode)
            return;
        if (first + i == current)
            b.Tree().Node(row).flags |= kFlagSelected;
        const auto& entry = rows[first + i];
        b.SetTexts(row, entry.first, entry.second);
    }
    AddAppScrollbar(b, body, 47, 167, visible, rows.size(), first);
}
} // namespace gbx::apps::desktop_shell::views
