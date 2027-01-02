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

template <std::size_t Count>
using SettingsRows = std::array<std::pair<std::string_view, std::string_view>, Count>;

template <std::size_t Count>
inline void DrawSettingsRows(UiBuilder& b, NodeId body, const SettingsRows<Count>& rows,
                             std::size_t cursor, std::string_view message = {}) noexcept
{
    using namespace api::user_interface::tree;
    constexpr std::size_t visible = 3U;
    static_assert(Count >= visible);
    constexpr int top = 47;
    const int pitch = message.empty() ? 56 : 48;
    const auto current = std::min(cursor, rows.size() - 1);
    const auto first = current >= visible ? current + 1U - visible : 0U;
    for (std::size_t i = 0; i < visible; ++i)
    {
        const auto row = b.AddAbsolute(body, UiNodeKind::SettingRow, 2,
                                       static_cast<std::int16_t>(top + pitch * i), 307, pitch - 1);
        if (row == kInvalidNode)
            return;
        b.Tree().Node(row).flags |= kFlagAccent;
        if (first + i == current)
            b.Tree().Node(row).flags |= kFlagSelected;
        const auto& entry = rows[first + i];
        b.SetTexts(row, entry.first, entry.second);
    }
    const auto height = static_cast<std::int16_t>(pitch * visible - 1);
    AddAppScrollbar(b, body, top, height, visible, rows.size(), first);
    if (!message.empty())
    {
        const auto footer = b.AddAbsolute(body, UiNodeKind::Label, 4, top + height + 1, 312, 24);
        if (footer == kInvalidNode)
            return;
        b.Tree().Node(footer).align = api::graphics::e72::E72TextAlign::Center;
        b.SetTexts(footer, message);
    }
}
} // namespace gbx::apps::desktop_shell::views
