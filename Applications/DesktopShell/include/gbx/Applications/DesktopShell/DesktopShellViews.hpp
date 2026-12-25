#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/GlyphAtlas.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Rgb565Canvas.hpp"
#include "gbx/Api/UserInterface/ThemePalette.hpp"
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

inline constexpr std::array<std::uint16_t, 6U> kCatColors{0x2549U, 0x2B9DU, 0x1C72U,
                                                          0x3B54U, 0xA998U, 0xC365U};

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
    (void)api::graphics::GlyphAtlas::DrawText(canvas, box.x + offsetX, box.y + offsetY, textUtf8,
                                              color, 1U);
    canvas.SetClipRect(prev);
}

inline void DrawFocusRow(api::graphics::Rgb565Canvas& canvas, const api::graphics::Rectangle& row,
                         std::string_view titleUtf8, std::string_view rightMetaUtf8, bool selected,
                         const api::user_interface::ThemePalette& theme) noexcept
{
    if (selected)
    {
        canvas.FillGradientV(row, theme.m_focusTop, theme.m_focusBottom);
        canvas.StrokeRoundedRect(row, theme.m_focusBorder);
        canvas.DrawHLine(row.x + 2, row.y + 1, row.width - 4, theme.m_focusGlint);
    }
    else
    {
        canvas.FillRoundedRect(row, theme.m_tabSurface);
    }
    const auto fg = selected ? theme.m_focusText : theme.m_textPrimary;
    const auto metaFg = selected ? theme.m_focusGlint : theme.m_accentLink;
    const std::int32_t ty = row.y + (static_cast<std::int32_t>(row.height) - 7) / 2;
    DrawClippedText(canvas, MakeRect(row.x + 6, ty, row.width - 78, 10), titleUtf8, fg);
    (void)api::graphics::GlyphAtlas::DrawTextAligned(
        canvas, MakeRect(row.x + row.width - 72, ty, 66, 10), rightMetaUtf8, metaFg, 1U,
        api::graphics::GlyphAlign::Right);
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
    DrawClippedText(canvas, MakeRect(box.x + 4, box.y + 6, box.width - 8, 10), w.view(),
                    theme.m_chromeText);
}

inline void DrawSoftKeys(api::graphics::Rgb565Canvas& canvas, std::string_view leftText,
                         std::string_view centerText, std::string_view rightText,
                         const api::user_interface::ThemePalette& theme) noexcept
{
    using api::graphics::GlyphAlign;
    using api::graphics::GlyphAtlas;
    const api::graphics::Rectangle bar =
        MakeRect(0, kCmdBarY, api::user_interface::ThemePalette::kDisplayWidth,
                 api::user_interface::ThemePalette::kCommandBarHeight);
    canvas.FillRect(bar, theme.m_chromeBackground);
    canvas.DrawHLine(0, bar.y, bar.width, theme.m_chromeEdge);
    const std::int32_t ty = bar.y + 7;
    (void)GlyphAtlas::DrawTextAligned(canvas, MakeRect(6, ty, 100, 10), leftText,
                                      theme.m_chromeText, 1U, GlyphAlign::Left);
    (void)GlyphAtlas::DrawTextAligned(canvas, MakeRect(106, ty, 108, 10), centerText,
                                      theme.m_accentLink, 1U, GlyphAlign::Center);
    (void)GlyphAtlas::DrawTextAligned(canvas, MakeRect(214, ty, 100, 10), rightText,
                                      theme.m_chromeText, 1U, GlyphAlign::Right);
}

inline void DrawHomeTile(api::graphics::Rgb565Canvas& canvas, const api::graphics::Rectangle& box,
                         const launcher::AppCatalogEntry& entry, std::string_view title,
                         bool selected, const api::user_interface::ThemePalette& theme) noexcept
{
    using api::graphics::ColorRgb565;
    using api::graphics::GlyphAlign;
    using api::graphics::GlyphAtlas;
    if (selected)
    {
        canvas.FillGradientV(box, theme.m_focusTop, theme.m_focusBottom);
        canvas.StrokeRoundedRect(box, theme.m_focusBorder);
        canvas.DrawHLine(box.x + 2, box.y + 1, box.width - 4, theme.m_focusGlint);
    }
    else
    {
        canvas.FillRoundedRect(box, theme.m_tabSurface);
        canvas.StrokeRoundedRect(box, theme.m_divider);
    }
    const api::graphics::Rectangle icon = MakeRect(box.x + 24, box.y + 10, 28, 20);
    const auto ci = std::min<std::size_t>(static_cast<std::size_t>(entry.category), 5U);
    canvas.FillRoundedRect(icon, ColorRgb565::from_raw(kCatColors[ci]));
    const char glyph[2] = {entry.shortcut, '\0'};
    (void)GlyphAtlas::DrawTextAligned(canvas, MakeRect(icon.x, icon.y + 6, icon.width, 10),
                                      {glyph, 1U}, api::user_interface::ThemePalette::kWhite, 1U,
                                      GlyphAlign::Center);
    if (entry.unreadCount > 0U)
    {
        std::array<char, 8U> ubuf{};
        foundation::BufferWriter uw{ubuf};
        uw.write_u64(entry.unreadCount);
        const api::graphics::Rectangle pill = MakeRect(box.x + box.width - 22, box.y + 3, 19, 11);
        canvas.FillRoundedRect(pill, theme.m_unreadFill);
        (void)GlyphAtlas::DrawTextAligned(canvas, MakeRect(pill.x, pill.y + 2, pill.width, 9),
                                          uw.view(), theme.m_unreadText, 1U, GlyphAlign::Center);
    }
    DrawClippedText(canvas, MakeRect(box.x + 2, box.y + 36, box.width - 4, 12), title,
                    selected ? theme.m_focusText : theme.m_textPrimary);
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
