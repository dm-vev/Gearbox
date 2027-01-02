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
#include "gbx/Applications/DesktopShell/E72State.hpp"
#include "gbx/Applications/DesktopShell/ShellTypes.hpp"
#include <array>
#include <cstdint>
#include <string_view>
namespace gbx::apps::desktop_shell::menu_defs
{
using api::graphics::e72::E72IconId;
using e72_ui::E72FolderId;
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

constexpr std::array<MenuSlot, 6U> kControlFolder{{
    {E72IconId::Profiles, "Profiles", "Профили", ActiveAppId::Profiles, E72FolderId::Root, false, 0,
     0},
    {E72IconId::ControlPanel, "Theme", "Тема", ActiveAppId::None, E72FolderId::ControlPanel, false,
     0, 0},
    {E72IconId::ControlPanel, "Effects", "Эффекты", ActiveAppId::None, E72FolderId::ControlPanel,
     false, 0, 0},
    {E72IconId::ControlPanel, "Language", "Язык", ActiveAppId::None, E72FolderId::ControlPanel,
     false, 0, 0},
    {E72IconId::Security, "Security 2FA", "Защита 2FA", ActiveAppId::SecurityVault,
     E72FolderId::Root, false, 0, 0},
    {E72IconId::Terminal, "Shell", "Консоль", ActiveAppId::Shell, E72FolderId::Root, false, 0, 0},
}};

} // namespace gbx::apps::desktop_shell::menu_defs
