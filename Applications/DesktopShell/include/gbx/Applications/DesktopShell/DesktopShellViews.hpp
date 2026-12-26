#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/UserInterface/UiTree.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

namespace gbx::apps::desktop_shell::views
{

using api::user_interface::tree::NodeId;
using api::user_interface::tree::UiBuilder;
using api::user_interface::tree::UiNodeKind;
using api::user_interface::tree::UiSizeMode;

struct AppUiEntry
{
    std::string_view id;
    ActiveAppId app;
    std::uint8_t subTab;
    std::string_view en;
    std::string_view ru;
};

inline constexpr std::array<AppUiEntry, 18U> kApps{{
    {"gbx.shell", ActiveAppId::Shell, 0U, "Shell", "Консоль"},
    {"gbx.files", ActiveAppId::FileManager, 0U, "Files", "Файлы"},
    {"gbx.profiles", ActiveAppId::Profiles, 0U, "Profiles", "Профили"},
    {"gbx.mail", ActiveAppId::MailClient, 0U, "Mail", "Почта"},
    {"gbx.rss", ActiveAppId::RssReader, 0U, "RSS Reader", "RSS-ридер"},
    {"gbx.ai", ActiveAppId::AiAssistant, 0U, "AI Assist", "Ассистент"},
    {"gbx.games", ActiveAppId::NativeGames, 0U, "Arcade", "Аркады"},
    {"gbx.roguelike", ActiveAppId::Roguelike, 0U, "Roguelike", "Рогалик"},
    {"gbx.terminal", ActiveAppId::Terminal, 0U, "VT100", "VT100"},
    {"gbx.contacts", ActiveAppId::PocketPim, 0U, "Contacts", "Контакты"},
    {"gbx.notes", ActiveAppId::PocketPim, 1U, "Notes", "Заметки"},
    {"gbx.tasks", ActiveAppId::PocketPim, 2U, "Tasks", "Задачи"},
    {"gbx.calendar", ActiveAppId::PocketPim, 3U, "Calendar", "Календарь"},
    {"gbx.reader", ActiveAppId::BookReader, 0U, "Reader", "Читалка"},
    {"gbx.vault", ActiveAppId::SecurityVault, 0U, "Vault 2FA", "Сейф 2FA"},
    {"gbx.maps", ActiveAppId::OfflineMaps, 0U, "Maps", "Карты"},
    {"gbx.music", ActiveAppId::MediaPlayer, 0U, "Music", "Музыка"},
    {"", ActiveAppId::Emulators, 0U, "Emulators", "Эмуляторы"},
}};

[[nodiscard]] inline bool IsCoreApp(ActiveAppId app) noexcept
{
    return app == ActiveAppId::Shell || app == ActiveAppId::FileManager ||
           app == ActiveAppId::Profiles || app == ActiveAppId::MailClient ||
           app == ActiveAppId::RssReader || app == ActiveAppId::AiAssistant;
}

inline void StepCursor(DesktopShell& shell, ShellKey key, std::size_t count) noexcept
{
    if (count == 0U)
    {
        return;
    }
    const std::size_t cur = std::min(shell.ActiveCursor(), count - 1U);
    if (key == ShellKey::Up || key == ShellKey::Left)
    {
        shell.SetActiveCursor((cur == 0U) ? (count - 1U) : (cur - 1U));
    }
    else if (key == ShellKey::Down || key == ShellKey::Right)
    {
        shell.SetActiveCursor((cur + 1U) % count);
    }
}

inline bool EditLineInput(char* buf, std::size_t cap, std::size_t& len,
                          const ShellInputEvent& ev) noexcept
{
    if (ev.key == ShellKey::Backspace)
    {
        if (len > 0U)
        {
            buf[--len] = '\0';
        }
        return true;
    }
    if (ev.key == ShellKey::Char && ev.ascii >= 32 && ev.ascii <= 126 && (len + 1U) < cap)
    {
        buf[len++] = ev.ascii;
        buf[len] = '\0';
        return true;
    }
    return false;
}

inline void AddDetailPaper(UiBuilder& b, NodeId parent, std::string_view title,
                           std::string_view meta, std::string_view body) noexcept
{
    const NodeId paper = b.AddNode(parent, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    auto& pn = b.Tree().Node(paper);
    pn.padX = 8;
    pn.padY = 6;
    pn.gap = 4;
    const NodeId tNode = b.AddNode(paper, UiNodeKind::Label, 22, UiSizeMode::Fixed);
    b.SetTexts(tNode, title);
    b.Tree().Node(tNode).font = api::graphics::e72::E72FontFace::Bold14;
    b.Tree().Node(tNode).flags |= api::user_interface::tree::kFlagDarkBg;
    if (!meta.empty())
    {
        const NodeId mNode = b.AddNode(paper, UiNodeKind::Label, 16, UiSizeMode::Fixed);
        b.SetTexts(mNode, meta);
        b.Tree().Node(mNode).font = api::graphics::e72::E72FontFace::Small13;
        b.Tree().Node(mNode).customColor = 0x4208U;
    }
    const NodeId div = b.AddNode(paper, UiNodeKind::DottedDivider, 2, UiSizeMode::Fixed);
    b.Tree().Node(div).wMode = UiSizeMode::Fill;
    std::int32_t rowCount = 0;
    for (std::size_t p = 0U; p < body.size() && rowCount < 6; p += 46U, ++rowCount)
    {
        const NodeId ln = b.AddNode(paper, UiNodeKind::Label, 16, UiSizeMode::Fixed);
        b.SetTexts(ln, body.substr(p, 46U));
        b.Tree().Node(ln).font = api::graphics::e72::E72FontFace::Title16;
        b.Tree().Node(ln).flags |= api::user_interface::tree::kFlagDarkBg;
    }
}

void InitCoreView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept;
void HandleCoreInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
void TickCoreView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void BuildCoreViewNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void BuildFilesNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void BuildProfilesNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void BuildTerminalNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;

void InitFeedView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept;
void HandleFeedInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
void HandleMeshInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
void BuildFeedViewNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void BuildTelegramNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void BuildMeshNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;

void InitPocketView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept;
void HandlePocketInput(DesktopShell& shell, const ShellInputEvent& ev,
                       std::uint64_t nowMs) noexcept;
void TickPocketView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void BuildPocketViewNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;

void InitUtilityView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept;
void HandleUtilityInput(DesktopShell& shell, const ShellInputEvent& ev,
                        std::uint64_t nowMs) noexcept;
void TickUtilityView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void BuildUtilityViewNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void BuildVaultNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void BuildMapsNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void BuildMediaNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;

void InitEmulatorView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void HandleEmulatorInput(DesktopShell& shell, const ShellInputEvent& ev,
                         std::uint64_t nowMs) noexcept;
void TickEmulatorView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void BuildEmulatorViewNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;

} // namespace gbx::apps::desktop_shell::views
