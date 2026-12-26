#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/DeckUiFont.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Rgb565Canvas.hpp"
#include "gbx/Api/UserInterface/ThemePalette.hpp"
#include "gbx/Applications/DesktopShell/DeckUiArt.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{

inline constexpr api::graphics::Rectangle kWorkspaceRect{
    0,
    static_cast<std::int32_t>(api::user_interface::ThemePalette::kStatusBarHeight +
                              api::user_interface::ThemePalette::kTitleHeaderHeight),
    api::user_interface::ThemePalette::kDisplayWidth,
    api::user_interface::ThemePalette::kWorkspaceHeight};

inline constexpr std::uint16_t kCmdBarY = api::user_interface::ThemePalette::kStatusBarHeight +
                                          api::user_interface::ThemePalette::kTitleHeaderHeight +
                                          api::user_interface::ThemePalette::kWorkspaceHeight;

struct AppEntryMeta
{
    std::string_view id{};
    ActiveAppId app{ActiveAppId::None};
    std::uint8_t subTab{0U};
    std::string_view en{};
    std::string_view ru{};
};

inline constexpr std::array<AppEntryMeta, 20U> kApps{{
    {"gbx.shell", ActiveAppId::Shell, 0U, "Shell", "Терминал"},
    {"gbx.files", ActiveAppId::FileManager, 0U, "Files", "Файлы"},
    {"gbx.profiles", ActiveAppId::Profiles, 0U, "Profiles", "Профили"},
    {"gbx.mail", ActiveAppId::MailClient, 0U, "Mail", "Почта"},
    {"gbx.rss", ActiveAppId::RssReader, 0U, "RSS Reader", "RSS"},
    {"gbx.ai", ActiveAppId::AiAssistant, 0U, "AI Chat", "ИИ-чат"},
    {"gbx.games", ActiveAppId::NativeGames, 0U, "Arcade Games", "Игры"},
    {"", ActiveAppId::Roguelike, 0U, "Roguelike", "Рогалик"},
    {"gbx.ssh", ActiveAppId::Terminal, 0U, "VT100 / SSH", "SSH"},
    {"gbx.contacts", ActiveAppId::PocketPim, 0U, "Pocket PIM", "Органайзер"},
    {"gbx.notes", ActiveAppId::PocketPim, 1U, "Pocket PIM", "Органайзер"},
    {"gbx.calendar", ActiveAppId::PocketPim, 2U, "Pocket PIM", "Органайзер"},
    {"gbx.books", ActiveAppId::BookReader, 0U, "Books", "Книги"},
    {"gbx.vault", ActiveAppId::SecurityVault, 0U, "Vault / 2FA", "Сейф / 2FA"},
    {"gbx.totp", ActiveAppId::SecurityVault, 0U, "Vault / 2FA", "Сейф / 2FA"},
    {"gbx.maps", ActiveAppId::OfflineMaps, 0U, "Offline Maps", "Карты"},
    {"gbx.music", ActiveAppId::MediaPlayer, 0U, "Music Deck", "Музыка"},
    {"", ActiveAppId::Emulators, 0U, "Emulators", "Эмуляторы"},
    {"gbx.mesh", ActiveAppId::MeshCommunicator, 0U, "LoRa Mesh", "LoRa Mesh"},
    {"gbx.telegram", ActiveAppId::TelegramCommunicator, 0U, "Telegram", "Телеграм"},
}};

inline constexpr api::graphics::Rectangle MakeRect(std::int32_t x, std::int32_t y, std::int32_t w,
                                                   std::int32_t h) noexcept
{
    return {static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
            static_cast<std::uint16_t>(w), static_cast<std::uint16_t>(h)};
}

inline void DrawClippedText(api::graphics::Rgb565Canvas& canvas,
                            const api::graphics::Rectangle& box, std::string_view textUtf8,
                            api::graphics::ColorRgb565 color, std::int32_t offsetX = 0,
                            std::int32_t offsetY = 0) noexcept
{
    const auto prev = canvas.ClipRect();
    canvas.SetClipRect(prev.intersection(box));
    static_cast<void>(api::graphics::DeckUiFont::DrawText(
        canvas, box.x + offsetX, box.y + offsetY - 3, textUtf8, color,
        api::graphics::DeckFontFace::Regular12, box.width));
    canvas.SetClipRect(prev);
}

inline void DrawFocusRow(api::graphics::Rgb565Canvas& canvas, const api::graphics::Rectangle& row,
                         std::string_view titleUtf8, std::string_view rightMetaUtf8, bool selected,
                         const api::user_interface::ThemePalette& theme) noexcept
{
    const bool night = (theme.m_mode == api::user_interface::UiThemeMode::ObsidianNight);
    if (selected)
    {
        art::DrawFocusBevel(canvas, row.x, row.y, row.width, row.height, night);
    }
    else
    {
        canvas.DrawHLine(row.x, row.y + row.height - 1, row.width, theme.m_divider);
    }
    const auto fg = selected ? art::Hex(0xFFFFFFU) : theme.m_textPrimary;
    const auto metaFg = selected ? art::Hex(0xFFFFFFU) : theme.m_accentLink;
    const std::int32_t ty = row.y + (static_cast<std::int32_t>(row.height) - 16) / 2;
    const std::int32_t rw =
        api::graphics::DeckUiFont::MeasureWidth(rightMetaUtf8, api::graphics::DeckFontFace::Mono11);
    static_cast<void>(api::graphics::DeckUiFont::DrawText(
        canvas, row.x + 8, ty, titleUtf8, fg, api::graphics::DeckFontFace::Bold12,
        static_cast<std::int32_t>(row.width) - rw - 20));
    api::graphics::DeckUiFont::DrawTextRight(canvas, row.x + row.width - 7, ty + 1, rightMetaUtf8,
                                             metaFg, api::graphics::DeckFontFace::Mono11, 120);
}

inline void DrawInputLine(api::graphics::Rgb565Canvas& canvas, const api::graphics::Rectangle& box,
                          std::string_view prompt, std::string_view text,
                          const api::user_interface::ThemePalette& theme) noexcept
{
    canvas.FillRect(box, theme.m_chromeBackground);
    canvas.StrokeRect(box, theme.m_accentLink);
    std::array<char, 96U> line{};
    foundation::BufferWriter w{line};
    w.write(prompt).write(text).write("_");
    static_cast<void>(api::graphics::DeckUiFont::DrawText(
        canvas, box.x + 6, box.y + 2, w.view(), art::Hex(0xFFFFFFU),
        api::graphics::DeckFontFace::Mono11, box.width - 12));
}

inline void DrawSoftKeys(api::graphics::Rgb565Canvas& canvas, std::string_view leftText,
                         std::string_view centerText, std::string_view rightText,
                         const api::user_interface::ThemePalette& /*theme*/) noexcept
{
    art::DrawDeckCommandBar(canvas, leftText, centerText, rightText);
}

inline void DrawProgressBar(api::graphics::Rgb565Canvas& canvas,
                            const api::graphics::Rectangle& box, std::uint64_t value,
                            std::uint64_t maxVal,
                            const api::user_interface::ThemePalette& theme) noexcept
{
    canvas.FillRect(box, theme.m_tabSurface);
    const std::uint64_t w = (maxVal > 0U) ? ((value * box.width) / maxVal) : 0U;
    canvas.FillRect({box.x, box.y,
                     static_cast<std::uint16_t>(std::min<std::uint64_t>(w, box.width)), box.height},
                    theme.m_focusTop);
}

inline void DrawDetailCard(api::graphics::Rgb565Canvas& canvas, std::string_view title,
                           std::string_view meta, std::string_view body, std::string_view softMid,
                           const api::user_interface::ThemePalette& theme) noexcept
{
    DrawClippedText(canvas, {8, 50, 304U, 12U}, title, theme.m_accentLink);
    if (!meta.empty())
    {
        DrawClippedText(canvas, {8, 66, 304U, 12U}, meta, theme.m_textMuted);
    }
    DrawClippedText(canvas, {8, 86, 304U, 64U}, body, theme.m_textPrimary);
    DrawSoftKeys(canvas, "Back:List", softMid, "Cached", theme);
}

inline void AppendAsciiChar(char* buf, std::size_t cap, std::size_t& len, char ch) noexcept
{
    if (ch >= 32 && ch <= 126 && len + 1U < cap)
    {
        buf[len++] = ch;
        buf[len] = '\0';
    }
}

inline void PopAsciiChar(char* buf, std::size_t& len) noexcept
{
    if (len > 0U)
    {
        buf[--len] = '\0';
    }
}

[[nodiscard]] inline bool EditLineInput(char* buf, std::size_t cap, std::size_t& len,
                                        const ShellInputEvent& ev) noexcept
{
    if (ev.key == ShellKey::Char)
    {
        AppendAsciiChar(buf, cap, len, ev.ascii);
        return true;
    }
    if (ev.key == ShellKey::Backspace)
    {
        PopAsciiChar(buf, len);
        return true;
    }
    return false;
}

inline void StepCursor(DesktopShell& shell, ShellKey key, std::size_t count) noexcept
{
    const std::size_t cur = shell.ActiveCursor();
    if (key == ShellKey::Up && cur > 0U)
    {
        shell.SetActiveCursor(cur - 1U);
    }
    else if (key == ShellKey::Down && cur + 1U < count)
    {
        shell.SetActiveCursor(cur + 1U);
    }
}

[[nodiscard]] inline bool IsCoreApp(ActiveAppId appId) noexcept
{
    const auto v = static_cast<std::uint8_t>(appId);
    return v >= static_cast<std::uint8_t>(ActiveAppId::Shell) &&
           v <= static_cast<std::uint8_t>(ActiveAppId::AiAssistant);
}

void InitCoreView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept;
void HandleCoreInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
void TickCoreView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void RenderCoreView(const DesktopShell& shell, api::graphics::Rgb565Canvas& canvas) noexcept;

void InitPocketView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept;
void HandlePocketInput(DesktopShell& shell, const ShellInputEvent& ev,
                       std::uint64_t nowMs) noexcept;
void TickPocketView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void RenderPocketView(const DesktopShell& shell, api::graphics::Rgb565Canvas& canvas) noexcept;

void InitFeedView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept;
void HandleFeedInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
void RenderFeedView(const DesktopShell& shell, api::graphics::Rgb565Canvas& canvas) noexcept;

void InitUtilityView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept;
void HandleUtilityInput(DesktopShell& shell, const ShellInputEvent& ev,
                        std::uint64_t nowMs) noexcept;
void TickUtilityView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void RenderUtilityView(const DesktopShell& shell, api::graphics::Rgb565Canvas& canvas) noexcept;

void InitEmulatorView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void HandleEmulatorInput(DesktopShell& shell, const ShellInputEvent& ev,
                         std::uint64_t nowMs) noexcept;
void TickEmulatorView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void RenderEmulatorView(const DesktopShell& shell, api::graphics::Rgb565Canvas& canvas) noexcept;

} // namespace gbx::apps::desktop_shell::views
