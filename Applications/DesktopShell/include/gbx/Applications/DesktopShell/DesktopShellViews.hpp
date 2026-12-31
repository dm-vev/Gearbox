/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellViews.hpp
 * Shared UiTree builders, scratch buffer, and view dispatch declarations.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"
#include "gbx/Api/UserInterface/UiTree.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Foundation/StaticString.hpp"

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

inline constexpr std::array<AppUiEntry, 20U> kApps{{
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
    {"gbx.calc", ActiveAppId::Calculator, 0U, "Calculator", "Калькулятор"},
    {"gbx.clock", ActiveAppId::Clock, 0U, "Clock", "Часы"},
    {"", ActiveAppId::Emulators, 0U, "Emulators", "Эмуляторы"},
}};

// Single shared zero-heap scratch buffer in .bss (only one app renders at a time).
struct ViewScratch
{
    std::array<foundation::StaticString<54U>, 12U> lines{};
    std::array<std::string_view, 12U> lineViews{};
    std::array<foundation::StaticString<40U>, 8U> labels{};
    std::array<std::string_view, 8U> popupItems{};
    api::user_interface::tree::TabStripData tabs{};
    api::user_interface::tree::ActionStripData actions{};
    api::user_interface::tree::MapOverlayData mapOverlay{};
    api::user_interface::tree::CalendarOverlayData calOverlay{};
    api::user_interface::tree::KeypadData keypad{};
    api::user_interface::tree::EqMeterData eq{};
};

[[nodiscard]] ViewScratch& SharedScratch() noexcept;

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
inline void AddAppScrollbar(UiBuilder& b, NodeId body, std::int16_t y, std::int16_t h,
                            std::size_t vis, std::size_t total, std::size_t pos) noexcept
{
    if (const NodeId sb = b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, y, 6, h);
        sb != api::user_interface::tree::kInvalidNode)
    {
        auto& sn = b.Tree().Node(sb);
        sn.i0 = static_cast<std::int32_t>(vis);
        sn.i1 = static_cast<std::int32_t>(std::max(total, vis));
        sn.i2 = static_cast<std::int32_t>(pos);
    }
}
inline void AddTabStrip(UiBuilder& b, NodeId parent, std::initializer_list<std::string_view> labels,
                        std::uint8_t active, bool darkBg = false) noexcept
{
    auto& sc = SharedScratch();
    sc.tabs = {};
    sc.tabs.active = active;
    for (const auto lbl : labels)
    {
        if (sc.tabs.count < sc.tabs.labels.size())
        {
            sc.tabs.labels[sc.tabs.count++] = lbl;
        }
    }
    const NodeId id = b.AddNode(parent, UiNodeKind::TabStrip, 22, UiSizeMode::Fixed);
    if (id != api::user_interface::tree::kInvalidNode)
    {
        auto& n = b.Tree().Node(id);
        n.userData = &sc.tabs;
        if (darkBg)
        {
            n.flags |= api::user_interface::tree::kFlagDarkBg;
        }
    }
}
inline void AddSymbianInput(UiBuilder& b, NodeId parent, std::string_view value,
                            std::string_view hint, bool focused,
                            std::string_view suffix = {}) noexcept
{
    const NodeId id = b.AddNode(parent, UiNodeKind::TextInput, 26, UiSizeMode::Fixed);
    if (id != api::user_interface::tree::kInvalidNode)
    {
        if (focused)
        {
            b.Tree().Node(id).flags |= api::user_interface::tree::kFlagSelected;
        }
        b.SetTexts(id, value, hint, suffix);
    }
}
inline void AddFormRow(UiBuilder& b, NodeId parent, std::string_view label, std::string_view value,
                       std::string_view hint, bool selected, std::int32_t labelW = 48,
                       bool darkBg = true, std::int16_t rowH = 26) noexcept
{
    const NodeId id = b.AddNode(parent, UiNodeKind::InfoRow, rowH, UiSizeMode::Fixed);
    if (id != api::user_interface::tree::kInvalidNode)
    {
        auto& n = b.Tree().Node(id);
        n.flags |= api::user_interface::tree::kFlagExpanded;
        if (selected)
        {
            n.flags |= api::user_interface::tree::kFlagSelected;
        }
        if (darkBg)
        {
            n.flags |= api::user_interface::tree::kFlagDarkBg;
        }
        n.i0 = labelW;
        b.SetTexts(id, label, value, hint);
    }
}
inline void AddPopupOverlay(UiBuilder& b, NodeId root, std::span<const std::string_view> items,
                            std::size_t cursor, std::int16_t x = 4, std::int16_t w = 160) noexcept
{
    if (items.empty())
    {
        return;
    }
    auto& sc = SharedScratch();
    const std::size_t count = std::min(items.size(), sc.popupItems.size());
    for (std::size_t i = 0U; i < count; ++i)
    {
        sc.popupItems[i] = items[i];
    }
    const std::int16_t rowH = (count > 5U) ? 21 : 23;
    const std::int16_t h = static_cast<std::int16_t>(static_cast<std::int16_t>(count) * rowH + 10);
    const NodeId id =
        b.AddAbsolute(root, UiNodeKind::PopupMenu, x, static_cast<std::int16_t>(216 - h), w, h);
    if (id != api::user_interface::tree::kInvalidNode)
    {
        auto& n = b.Tree().Node(id);
        n.i0 = static_cast<std::int32_t>(count);
        n.i1 = static_cast<std::int32_t>(std::min(cursor, count - 1U));
        n.userData = sc.popupItems.data();
    }
}
inline void AddInfoRow(UiBuilder& b, NodeId parent, std::string_view key, std::string_view val,
                       bool selected = false, bool darkText = false) noexcept
{
    const NodeId id = b.AddNode(parent, UiNodeKind::InfoRow, 24, UiSizeMode::Fixed);
    if (id != api::user_interface::tree::kInvalidNode)
    {
        auto& n = b.Tree().Node(id);
        if (selected)
        {
            n.flags |= api::user_interface::tree::kFlagSelected;
        }
        if (darkText)
        {
            n.flags |= api::user_interface::tree::kFlagDarkBg;
        }
        b.SetTexts(id, key, val);
    }
}
inline void AddDetailPaper(UiBuilder& b, NodeId parent, std::string_view title,
                           std::string_view meta, std::string_view body) noexcept
{
    const NodeId paper = b.AddNode(parent, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    auto& pn = b.Tree().Node(paper);
    pn.padX = 8;
    pn.padY = 6;
    pn.gap = 3;
    const NodeId tNode = b.AddNode(paper, UiNodeKind::Label, 20, UiSizeMode::Fixed);
    b.SetTexts(tNode, title);
    b.Tree().Node(tNode).font = api::graphics::e72::E72FontFace::Bold14;
    b.Tree().Node(tNode).flags |= api::user_interface::tree::kFlagDarkBg;
    if (!meta.empty())
    {
        const NodeId mNode = b.AddNode(paper, UiNodeKind::Label, 15, UiSizeMode::Fixed);
        b.SetTexts(mNode, meta);
        b.Tree().Node(mNode).font = api::graphics::e72::E72FontFace::Small13;
        b.Tree().Node(mNode).customColor = 0x4208U;
    }
    b.Tree().Node(b.AddNode(paper, UiNodeKind::DottedDivider, 2, UiSizeMode::Fixed)).wMode =
        UiSizeMode::Fill;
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
void InitFilesView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void HandleFilesInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
void BuildFilesNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void HandleProfilesInput(DesktopShell& shell, const ShellInputEvent& ev,
                         std::uint64_t nowMs) noexcept;
void BuildProfilesNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void HandleWifiSettingsInput(DesktopShell& shell, const ShellInputEvent& ev,
                             std::uint64_t nowMs) noexcept;
void BuildWifiSettingsNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void RefreshOpenFeedFromLive(DesktopShell& shell) noexcept;
[[nodiscard]] std::string_view SaveAiReplyToNotes(DesktopShell& shell,
                                                  std::string_view replyText) noexcept;
void FormatLiveDriveStats(const DesktopShellLiveContext* ctx, std::size_t driveIdx,
                          std::string_view& outUsage, std::int32_t& outUsed,
                          std::int32_t& outTotal) noexcept;
void BuildLiveFilePreviewNodes(const file_manager::FileBrowserLiveVfs& vfs, bool isDir,
                               UiBuilder& b, NodeId paper) noexcept;
void BuildLivePsramBar(const DesktopShellLiveContext* ctx, UiBuilder& b, NodeId panel) noexcept;
void BuildLiveSramBar(const DesktopShellLiveContext* ctx, UiBuilder& b, NodeId panel) noexcept;
void BuildLiveBootFields(const DesktopShellLiveContext* ctx, UiBuilder& b, NodeId body) noexcept;
void BuildTerminalNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void InitFeedView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept;
void HandleFeedInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
void BuildFeedViewNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void InitMailView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void HandleMailInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
void BuildMailNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void InitRssAiView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept;
void HandleRssAiInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
void BuildRssNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void BuildAiNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void InitTelegramView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void HandleTelegramInput(DesktopShell& shell, const ShellInputEvent& ev,
                         std::uint64_t nowMs) noexcept;
void BuildTelegramNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void InitMeshView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void HandleMeshInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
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
void InitMapsView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void HandleMapsInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
void BuildMapsNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void InitMediaView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void HandleMediaInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
void TickMediaView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void BuildMediaNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void InitBooksView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void HandleBooksInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
void BuildBooksNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void InitPimView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void HandlePimInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
void BuildPimNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void InitCalcClockView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept;
void HandleCalcClockInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t now) noexcept;
void TickCalcClockView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void BuildCalcClockNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void InitVaultView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void HandleVaultInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
void TickVaultView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void BuildVaultNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void InitEmulatorView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void HandleEmulatorInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t now) noexcept;
void TickEmulatorView(DesktopShell& shell, std::uint64_t nowMs) noexcept;
void BuildEmulatorViewNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
std::string_view SettingsTabTitle(const DesktopShell& shell) noexcept;
void BuildSettingsTabNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void HandleSettingsTabInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t now) noexcept;
bool HandleProfilesAppTouch(DesktopShell& sh, std::int32_t x, std::int32_t y,
                            std::uint64_t nowMs) noexcept;
bool HandleWifiSettingsTouch(DesktopShell& shell, std::int32_t y, std::uint64_t nowMs) noexcept;
} // namespace gbx::apps::desktop_shell::views
