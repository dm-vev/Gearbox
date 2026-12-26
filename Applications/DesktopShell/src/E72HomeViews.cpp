#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/DesktopShell/E72Chrome.hpp"

namespace gbx::apps::desktop_shell
{
namespace
{

using api::graphics::Rgb565Canvas;
using e72_ui::E72FontFace;
using e72_ui::E72HomeMode;
using e72_ui::E72IconId;
using e72_ui::E72IconSize;
using e72_ui::E72Renderer;
using e72_ui::E72ThemePalette;

struct StandbyRowSpec
{
    E72IconId icon;
    std::string_view en;
    std::string_view ru;
    ActiveAppId app;
};

constexpr std::array<E72IconId, 6U> kBizShortcuts{
    E72IconId::Messaging, E72IconId::Clock,    E72IconId::Maps,
    E72IconId::Notes,     E72IconId::Internet, E72IconId::Profiles,
};

constexpr std::array<E72IconId, 6U> kPersShortcuts{
    E72IconId::Music, E72IconId::Messaging, E72IconId::Maps,
    E72IconId::Games, E72IconId::Telegram,  E72IconId::Profiles,
};

constexpr std::array<ActiveAppId, 6U> kBizShortcutApps{
    ActiveAppId::MailClient,  ActiveAppId::PocketPim, ActiveAppId::OfflineMaps,
    ActiveAppId::FileManager, ActiveAppId::RssReader, ActiveAppId::None,
};

constexpr std::array<ActiveAppId, 6U> kPersShortcutApps{
    ActiveAppId::MediaPlayer, ActiveAppId::MailClient,           ActiveAppId::OfflineMaps,
    ActiveAppId::Emulators,   ActiveAppId::TelegramCommunicator, ActiveAppId::None,
};

constexpr std::array<StandbyRowSpec, 5U> kBizRows{{
    {E72IconId::Email, "Set up e-mail", "Настроить почту", ActiveAppId::MailClient},
    {E72IconId::Messaging, "Google Mail (2)", "Почта (2 новых)", ActiveAppId::MailClient},
    {E72IconId::Calendar, "No more entries today", "Нет событий сегодня", ActiveAppId::PocketPim},
    {E72IconId::ChatIcon, "LoRa Mesh / Chat", "LoRa Mesh / Чат", ActiveAppId::MeshCommunicator},
    {E72IconId::WifiOff, "WLAN scanning off", "Поиск WLAN выкл.", ActiveAppId::Profiles},
}};

constexpr std::array<StandbyRowSpec, 5U> kPersRows{{
    {E72IconId::Music, "Music library", "Фонотека", ActiveAppId::MediaPlayer},
    {E72IconId::Telegram, "Telegram (2)", "Telegram (2 новых)", ActiveAppId::TelegramCommunicator},
    {E72IconId::Calendar, "No more entries today", "Нет событий сегодня", ActiveAppId::PocketPim},
    {E72IconId::ChatIcon, "LoRa Mesh", "Сеть LoRa Mesh", ActiveAppId::MeshCommunicator},
    {E72IconId::WifiOff, "WLAN scanning off", "Поиск WLAN выкл.", ActiveAppId::Profiles},
}};

[[nodiscard]] E72IconId TaskIconForApp(ActiveAppId app) noexcept
{
    switch (app)
    {
    case ActiveAppId::TelegramCommunicator:
        return E72IconId::Telegram;
    case ActiveAppId::MeshCommunicator:
        return E72IconId::Mesh;
    case ActiveAppId::MailClient:
        return E72IconId::Email;
    case ActiveAppId::OfflineMaps:
        return E72IconId::Maps;
    case ActiveAppId::MediaPlayer:
        return E72IconId::Music;
    case ActiveAppId::PocketPim:
        return E72IconId::Calendar;
    case ActiveAppId::Shell:
    case ActiveAppId::Terminal:
        return E72IconId::Terminal;
    case ActiveAppId::FileManager:
        return E72IconId::Files;
    case ActiveAppId::SecurityVault:
        return E72IconId::Security;
    default:
        return E72IconId::Games;
    }
}

[[nodiscard]] std::string_view TaskLabelForApp(ActiveAppId app, bool ru) noexcept
{
    for (const auto& entry : views::kApps)
    {
        if (entry.app == app)
        {
            return ru ? entry.ru : entry.en;
        }
    }
    return ru ? "Приложение" : "App";
}

[[nodiscard]] e72_ui::AnimRect StandbyFocusRect(std::size_t focus) noexcept
{
    if (focus < 6U)
    {
        return {static_cast<std::int16_t>(76 + static_cast<std::int32_t>(focus) * 39), 24, 39, 35};
    }
    const std::size_t row = focus - 6U;
    return {65, static_cast<std::int16_t>(62 + static_cast<std::int32_t>(row) * 23), 254, 23};
}

[[nodiscard]] ActiveAppId ResolveStandbyApp(E72HomeMode mode, std::size_t focus) noexcept
{
    if (focus < 6U)
    {
        return (mode == E72HomeMode::Business) ? kBizShortcutApps[focus] : kPersShortcutApps[focus];
    }
    const auto& rows = (mode == E72HomeMode::Business) ? kBizRows : kPersRows;
    return rows[std::min(focus - 6U, rows.size() - 1U)].app;
}

} // namespace

void DesktopShell::SetHomeMode(E72HomeMode mode, std::uint64_t nowMs) noexcept
{
    if (mode != m_homeMode && mode != E72HomeMode::Basic && m_homeMode != E72HomeMode::Basic)
    {
        m_animator.StartModeSlide((mode == E72HomeMode::Personal) ? 1 : -1, nowMs);
    }
    m_homeMode = mode;
}

void DesktopShell::HandleHomeInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    const auto prev = StandbyFocusRect(m_standbyFocus);
    if (ev.key == ShellKey::Left || ev.key == ShellKey::Right)
    {
        if (m_homeMode != E72HomeMode::Basic && m_standbyFocus < 6U)
        {
            const std::size_t step = (ev.key == ShellKey::Left) ? 5U : 1U;
            m_standbyFocus = (m_standbyFocus + step) % 6U;
            m_animator.StartFocusGlide(prev, StandbyFocusRect(m_standbyFocus), nowMs);
        }
        return;
    }
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        m_standbyFocus =
            (ev.key == ShellKey::Up)
                ? ((m_standbyFocus >= 7U) ? (m_standbyFocus - 1U)
                                          : ((m_standbyFocus == 6U) ? 0U : 10U))
                : ((m_standbyFocus < 6U) ? 6U
                                         : ((m_standbyFocus < 10U) ? (m_standbyFocus + 1U) : 0U));
        m_animator.StartFocusGlide(prev, StandbyFocusRect(m_standbyFocus), nowMs);
        return;
    }
    if (ev.key == ShellKey::Tab)
    {
        SetHomeMode((m_homeMode == E72HomeMode::Business) ? E72HomeMode::Personal
                                                          : E72HomeMode::Business,
                    nowMs);
        return;
    }
    if (ev.key == ShellKey::Menu ||
        (ev.key == ShellKey::Char && (ev.ascii == 'm' || ev.ascii == 'M')))
    {
        OpenMainMenu(nowMs);
        return;
    }
    if (ev.key == ShellKey::Back ||
        (ev.key == ShellKey::Char && (ev.ascii == 'h' || ev.ascii == 'H')))
    {
        m_taskCursor = 0U;
        m_viewMode = ShellViewMode::TaskSwitcher;
        return;
    }
    if (ev.key == ShellKey::Enter)
    {
        const ActiveAppId target = ResolveStandbyApp(m_homeMode, m_standbyFocus);
        if (m_homeMode == E72HomeMode::Basic)
        {
            OpenMainMenu(nowMs);
        }
        else if (target == ActiveAppId::None)
        {
            SetHomeMode((m_homeMode == E72HomeMode::Business) ? E72HomeMode::Personal
                                                              : E72HomeMode::Business,
                        nowMs);
        }
        else
        {
            OpenApp(target, nowMs);
        }
        return;
    }
    if (ev.key == ShellKey::Char && ev.ascii == ' ')
    {
        m_modalKind = MenuModalKind::MainMenu;
        m_modalCursor = 0U;
        m_animator.StartPopup(true, nowMs);
    }
    else if (ev.key == ShellKey::Char && ev.ascii >= 33 && ev.ascii <= 126)
    {
        m_searchQuery.clear();
        static_cast<void>(m_searchQuery.append_char(ev.ascii));
        m_searchCursor = 0U;
        m_viewMode = ShellViewMode::UniversalSearch;
    }
}

void DesktopShell::RenderStandbyContent(Rgb565Canvas& canvas, E72HomeMode mode,
                                        std::int32_t offsetX) const noexcept
{
    if (mode == E72HomeMode::Basic)
    {
        return;
    }
    const E72ThemePalette& th = e72_ui::ThemeForId(m_e72Theme);
    const std::uint8_t sec = static_cast<std::uint8_t>((m_lastNowMs / 1000ULL) % 60ULL);
    e72_ui::DrawE72AnalogClock(canvas, 3 + offsetX, 26, m_statusBar.m_hour, m_statusBar.m_minute,
                               sec);

    const auto& shortcuts = (mode == E72HomeMode::Business) ? kBizShortcuts : kPersShortcuts;
    const auto focusAnim = m_animator.CurrentFocusRect(StandbyFocusRect(m_standbyFocus));
    for (std::size_t i = 0U; i < 6U; ++i)
    {
        E72Renderer::FillRoundRect(canvas, 77 + static_cast<std::int32_t>(i) * 39 + offsetX, 25, 37,
                                   33, 2, E72Renderer::C565(th.slot), 215U);
    }
    if (m_standbyFocus < 6U)
    {
        e72_ui::DrawE72SelectionCard(canvas, focusAnim.x + offsetX, focusAnim.y, focusAnim.w,
                                     focusAnim.h, th);
    }
    for (std::size_t i = 0U; i < 6U; ++i)
    {
        E72Renderer::DrawIcon(canvas, shortcuts[i], E72IconSize::S29,
                              81 + static_cast<std::int32_t>(i) * 39 + offsetX, 27);
    }
    E72Renderer::FillRectAlpha(canvas, 65 + offsetX, 63, 254, 112,
                               th.isLight ? E72Renderer::C565(0xFFFFU) : E72Renderer::C565(0x0000U),
                               th.isLight ? 48U : 51U);
    const auto& rows = (mode == E72HomeMode::Business) ? kBizRows : kPersRows;
    for (std::size_t i = 0U; i < rows.size(); ++i)
    {
        e72_ui::DrawE72DottedHLine(canvas, 65 + offsetX, 319 + offsetX,
                                   61 + static_cast<std::int32_t>(i) * 23,
                                   E72Renderer::C565(th.dots));
    }
    if (m_standbyFocus >= 6U)
    {
        e72_ui::DrawE72SelectionCard(canvas, focusAnim.x + offsetX, focusAnim.y, focusAnim.w,
                                     focusAnim.h, th);
    }
    for (std::size_t i = 0U; i < rows.size(); ++i)
    {
        const std::int32_t ry = 62 + static_cast<std::int32_t>(i) * 23;
        E72Renderer::DrawIcon(canvas, rows[i].icon, E72IconSize::S16, 68 + offsetX, ry + 3);
        const auto fg =
            (m_standbyFocus == (6U + i)) ? E72Renderer::C565(0x0000U) : E72Renderer::C565(th.ink);
        static_cast<void>(E72Renderer::DrawText(canvas, 91 + offsetX, ry + 17,
                                                Tr(rows[i].en, rows[i].ru), fg,
                                                E72FontFace::Title14, 224));
    }
    E72Renderer::FillRoundRect(canvas, 234 + offsetX, 196, 76, 23, 6, E72Renderer::C565(th.value));
    E72Renderer::StrokeRoundRect(canvas, 234 + offsetX, 196, 76, 23, 6, E72Renderer::C565(th.ink));
    E72Renderer::DrawIcon(canvas, E72IconId::VoicemailPill, E72IconSize::S29, 257 + offsetX, 193);
}

void DesktopShell::RenderHomeGrid(Rgb565Canvas& canvas) const noexcept
{
    const std::int32_t slideX = m_animator.ModeSlideOffsetX();
    if (slideX == 0)
    {
        RenderStandbyContent(canvas, m_homeMode, 0);
        return;
    }
    const E72HomeMode other =
        (m_homeMode == E72HomeMode::Personal) ? E72HomeMode::Business : E72HomeMode::Personal;
    const std::int32_t prevX = (slideX > 0) ? (slideX - 320) : (slideX + 320);
    RenderStandbyContent(canvas, other, prevX);
    RenderStandbyContent(canvas, m_homeMode, slideX);
}

void DesktopShell::RenderTaskSwitcher(Rgb565Canvas& canvas) const noexcept
{
    const E72ThemePalette& th = e72_ui::ThemeForId(m_e72Theme);
    RenderMainMenu(canvas);
    E72Renderer::FillRectAlpha(canvas, 0, 0, 320, 240, E72Renderer::C565(0x0000U), 102U);
    E72Renderer::FillRoundRect(canvas, 22, 62, 276, 113, 3, E72Renderer::C565(0xFFFFU));
    E72Renderer::FillRect(canvas, 23, 63, 274, 111, E72Renderer::C565(th.popup));
    E72Renderer::FillRect(canvas, 23, 63, 274, 24, E72Renderer::C565(th.base));
    static_cast<void>(E72Renderer::DrawText(canvas, 30, 80,
                                            Tr("Open applications", "Открытые приложения"),
                                            E72Renderer::C565(0xFFFFU), E72FontFace::Title14, 256));
    for (std::size_t i = 0U; i < 4U; ++i)
    {
        const std::int32_t cx = 30 + static_cast<std::int32_t>(i) * 66;
        const bool sel = (i == m_taskCursor);
        if (sel)
        {
            e72_ui::DrawE72SelectionCard(canvas, cx, 90, 61, 79, th);
        }
        E72Renderer::DrawIcon(canvas, TaskIconForApp(m_recentApps[i]), E72IconSize::S29, cx + 16,
                              99);
        E72Renderer::DrawTextCentered(canvas, cx + 30, 155,
                                      TaskLabelForApp(m_recentApps[i], IsRussian()),
                                      E72Renderer::C565(0x0000U), E72FontFace::Grid12, 58);
    }
    e72_ui::DrawE72SoftkeyBar(canvas, th, Tr("Select", "Выбрать"), "", Tr("Cancel", "Отмена"),
                              false, true);
}

void DesktopShell::HandleTaskInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    switch (ev.key)
    {
    case ShellKey::Back:
        m_viewMode = ShellViewMode::HomeGrid;
        return;
    case ShellKey::Left:
    case ShellKey::Right:
        m_taskCursor = (m_taskCursor + ((ev.key == ShellKey::Left) ? 3U : 1U)) % 4U;
        return;
    case ShellKey::Enter:
        OpenApp(m_recentApps[m_taskCursor], nowMs);
        return;
    default:
        return;
    }
}

} // namespace gbx::apps::desktop_shell
