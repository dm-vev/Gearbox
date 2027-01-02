/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellMenuDefs.hpp
 * Read-only Nokia E72 main menu and folder slot layout definitions.
 */
#pragma once
#include "gbx/Api/Graphics/E72IconsData.hpp"
#include "gbx/Api/UserInterface/UiTree.hpp"
#include "gbx/Applications/DesktopShell/E72State.hpp"
#include "gbx/Applications/DesktopShell/ShellTypes.hpp"
#include <array>
#include <cstdint>
#include <string_view>
namespace gbx::apps::desktop_shell::menu_defs
{
using api::graphics::e72::E72IconId;
using e72_ui::E72FolderId;
// Shell chrome occupies 23 rows, independent of the 24px application default.
inline void ConfigureHeader(api::user_interface::tree::UiTree& tree) noexcept
{
    using namespace api::user_interface::tree;
    for (NodeId id = tree.Node(tree.Root()).firstChild; id != kInvalidNode;
         id = tree.Node(id).nextSibling)
    {
        auto& node = tree.Node(id);
        if (node.kind == UiNodeKind::StatusHeader)
        {
            node.fixedH = 23;
            if ((node.i2 & kStatusSevenBars) == 0)
            {
                node.text2 = {};
                node.i2 &= 0x200;
            }
            break;
        }
    }
}
constexpr std::array<std::string_view, 3> kThemeNames{"Zodium Graphite", "Topaz Brown",
                                                      "Silver White"};
struct StandbyRowSpec
{
    E72IconId icon;
    std::string_view en;
    std::string_view ru;
    ActiveAppId app;
};

struct TaskEntry
{
    E72IconId icon;
    std::string_view label;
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
    ActiveAppId::MailClient, ActiveAppId::Clock,     ActiveAppId::OfflineMaps,
    ActiveAppId::PocketPim,  ActiveAppId::RssReader, ActiveAppId::None,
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

struct MenuSlot
{
    E72IconId icon;
    std::string_view en;
    std::string_view ru;
    ActiveAppId app;
    E72FolderId folder;
    bool running;
    std::int16_t dx;
    std::int16_t dy;
};
constexpr std::array<MenuSlot, 12U> kRootMenu{{
    {E72IconId::Calendar, "Calendar", "Календарь", ActiveAppId::PocketPim, E72FolderId::Root, false,
     0, -1},
    {E72IconId::Contacts, "Contacts", "Контакты", ActiveAppId::PocketPim, E72FolderId::Root, false,
     0, -1},
    {E72IconId::Mesh, "Mesh", "Сеть", ActiveAppId::MeshCommunicator, E72FolderId::Root, false, -1,
     -1},
    {E72IconId::Telegram, "Telegram", "Телеграм", ActiveAppId::TelegramCommunicator,
     E72FolderId::Root, true, -3, 1},
    {E72IconId::Messaging, "Messaging", "Сообщения", ActiveAppId::MailClient, E72FolderId::Root,
     false, 0, 0},
    {E72IconId::Media, "Media", "Медиа", ActiveAppId::None, E72FolderId::Media, false, 1, 0},
    {E72IconId::Aichat, "AI Assist", "Ассистент", ActiveAppId::AiAssistant, E72FolderId::Root,
     false, -2, 0},
    {E72IconId::Office, "Office", "Офис", ActiveAppId::None, E72FolderId::Office, false, -4, 2},
    {E72IconId::Email, "Email", "Почта", ActiveAppId::MailClient, E72FolderId::Root, false, 0, 2},
    {E72IconId::ControlPanel, "Ctrl. panel", "Пан. упр.", ActiveAppId::None,
     E72FolderId::ControlPanel, false, -1, 2},
    {E72IconId::Terminal, "Terminal", "Терминал", ActiveAppId::Terminal, E72FolderId::Root, false,
     -2, 2},
    {E72IconId::Games, "Applications", "Приложения", ActiveAppId::None, E72FolderId::Games, true,
     -2, 3},
}};

constexpr std::array<MenuSlot, 6U> kOfficeFolder{{
    {E72IconId::Files, "Files", "Файлы", ActiveAppId::FileManager, E72FolderId::Root, false, 0, 0},
    {E72IconId::Notes, "Notes", "Заметки", ActiveAppId::PocketPim, E72FolderId::Root, false, 0, 0},
    {E72IconId::Reader, "Reader", "Читалка", ActiveAppId::BookReader, E72FolderId::Root, false, 0,
     0},
    {E72IconId::Rss, "RSS Reader", "RSS-ридер", ActiveAppId::RssReader, E72FolderId::Root, false, 0,
     0},
    {E72IconId::Calc, "Calculator", "Калькул.", ActiveAppId::Calculator, E72FolderId::Root, false,
     0, 0},
    {E72IconId::Folder, "Converter", "Конвертер", ActiveAppId::Calculator, E72FolderId::Root, false,
     0, 0},
}};

constexpr std::array<MenuSlot, 4U> kMediaFolder{{
    {E72IconId::Music, "Music", "Музыка", ActiveAppId::MediaPlayer, E72FolderId::Root, false, 0, 0},
    {E72IconId::Maps, "Maps", "Карты", ActiveAppId::OfflineMaps, E72FolderId::Root, false, 0, 0},
    {E72IconId::Clock, "Clock", "Часы", ActiveAppId::Clock, E72FolderId::Root, false, 0, 0},
    {E72IconId::SearchGlass, "Search", "Поиск", ActiveAppId::None, E72FolderId::Root, false, 0, 0},
}};

constexpr std::array<MenuSlot, 3U> kGamesFolder{{
    {E72IconId::Games, "Emulators", "Эмуляторы", ActiveAppId::Emulators, E72FolderId::Root, false,
     0, 0},
    {E72IconId::Games, "Arcade", "Аркады", ActiveAppId::NativeGames, E72FolderId::Root, false, 0,
     0},
    {E72IconId::Games, "Roguelike", "Рогалик", ActiveAppId::Roguelike, E72FolderId::Root, false, 0,
     0},
}};

constexpr std::array<MenuSlot, 9U> kControlFolder{{
    {E72IconId::Profiles, "Profiles", "Профили", ActiveAppId::Profiles, E72FolderId::Root, false, 0,
     0},
    {E72IconId::ControlPanel, "Themes", "Темы", ActiveAppId::None, E72FolderId::ControlPanel, false,
     0, 0},
    {E72IconId::ControlPanel, "Theme effects", "Эффекты темы", ActiveAppId::None,
     E72FolderId::ControlPanel, false, 0, 0},
    {E72IconId::ControlPanel, "Language", "Язык", ActiveAppId::None, E72FolderId::ControlPanel,
     false, 0, 0},
    {E72IconId::Security, "Security 2FA", "Защита 2FA", ActiveAppId::SecurityVault,
     E72FolderId::Root, false, 0, 0},
    {E72IconId::Terminal, "Shell", "Консоль", ActiveAppId::Shell, E72FolderId::Root, false, 0, 0},
    {E72IconId::WifiOff, "Wi-Fi", "Wi-Fi", ActiveAppId::None, E72FolderId::ControlPanel, false, 0,
     0},
    {E72IconId::ControlPanel, "Settings", "Настройки", ActiveAppId::Profiles, E72FolderId::Root,
     false, 1, 0},
    {E72IconId::Terminal, "VT100", "VT100", ActiveAppId::Terminal, E72FolderId::Root, false, 0, 0},
}};

[[nodiscard]] inline std::span<const MenuSlot> SlotsForFolder(E72FolderId folder) noexcept
{
    switch (folder)
    {
    case E72FolderId::Office:
        return kOfficeFolder;
    case E72FolderId::Media:
        return kMediaFolder;
    case E72FolderId::Games:
        return kGamesFolder;
    case E72FolderId::ControlPanel:
        return kControlFolder;
    default:
        return kRootMenu;
    }
}

} // namespace gbx::apps::desktop_shell::menu_defs
