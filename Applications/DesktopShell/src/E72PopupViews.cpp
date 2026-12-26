#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

#include <array>

#include "gbx/Applications/DesktopShell/E72Chrome.hpp"

namespace gbx::apps::desktop_shell
{
namespace
{

using api::graphics::Rgb565Canvas;
using e72_ui::E72HomeMode;
using e72_ui::E72MenuStyle;
using e72_ui::E72ThemeId;
using e72_ui::E72ThemePalette;

} // namespace

void DesktopShell::HandleModalInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    constexpr std::size_t kCount = 6U;
    if (ev.key == ShellKey::Back)
    {
        m_modalKind = MenuModalKind::None;
        return;
    }
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        const std::size_t step = (ev.key == ShellKey::Up) ? (kCount - 1U) : 1U;
        m_modalCursor = (m_modalCursor + step) % kCount;
        return;
    }
    if (ev.key != ShellKey::Enter)
    {
        return;
    }
    const std::size_t pick = m_modalCursor;
    m_modalKind = MenuModalKind::None;
    switch (pick)
    {
    case 0U:
        (m_viewMode == ShellViewMode::MainMenu) ? ActivateMenuSlot(m_homeCursor, nowMs)
                                                : OpenMainMenu(nowMs);
        break;
    case 1U:
        ToggleMenuStyle();
        m_viewMode = ShellViewMode::MainMenu;
        break;
    case 2U:
        SetHomeMode((m_homeMode == E72HomeMode::Business) ? E72HomeMode::Personal
                                                          : E72HomeMode::Business,
                    nowMs);
        m_viewMode = ShellViewMode::HomeGrid;
        break;
    case 3U:
        CycleE72Theme();
        break;
    case 4U:
        SetThemeEffectsEnabled(!ThemeEffectsEnabled());
        break;
    default:
        ToggleLocale();
        break;
    }
}

void DesktopShell::RenderModalOverlay(Rgb565Canvas& canvas) const noexcept
{
    const E72ThemePalette& th = e72_ui::ThemeForId(m_e72Theme);
    const std::array<std::string_view, 6U> items{{
        Tr("Open", "Открыть"),
        (m_menuStyle == E72MenuStyle::Grid) ? Tr("List view", "Список") : Tr("Grid view", "Сетка"),
        (m_homeMode == E72HomeMode::Business) ? Tr("Personal mode", "Личный режим")
                                              : Tr("Business mode", "Рабочий режим"),
        (m_e72Theme == E72ThemeId::ZodiumGraphite)
            ? Tr("Theme: Graphite", "Тема: Графит")
            : ((m_e72Theme == E72ThemeId::TopazBrown) ? Tr("Theme: Topaz", "Тема: Топаз")
                                                      : Tr("Theme: Silver", "Тема: Серебро")),
        ThemeEffectsEnabled() ? Tr("Effects: On", "Эффекты: Вкл")
                              : Tr("Effects: Off", "Эффекты: Выкл"),
        IsRussian() ? std::string_view{"Language: RU"} : std::string_view{"Language: EN"},
    }};
    e72_ui::DrawE72OptionsPopup(canvas, th, items, m_modalCursor, m_animator.PopupOffsetY(),
                                m_animator.PopupAlpha(), Tr("Select", "Выбрать"),
                                Tr("Cancel", "Отмена"));
}

} // namespace gbx::apps::desktop_shell
