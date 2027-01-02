/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellTerminalNodes.cpp
 * Terminal rendering and game score synchronization.
 */
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/NativeGames/ArcadeSavePersistence.hpp"
#include "gbx/Applications/Roguelike/DungeonSavePersistence.hpp"
#include "gbx/Applications/Terminal/Vt100TerminalCore.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

constexpr std::array<std::string_view, 8U> kSshTermLines{"ops@bridge:~$ systemctl status relay",
                                                         "* relay.service - Gearbox6 relay",
                                                         "Loaded: loaded (enabled)",
                                                         "Active: active (running) 2h 14min",
                                                         "Main PID: 418 (relay)",
                                                         "15:52:01 bridge relay[418]: started",
                                                         "18:06:01 bridge relay[418]: link up",
                                                         "ops@bridge:~$ _"};
constexpr std::array<std::string_view, 8U> kUartTermLines{
    "ESP-ROM:esp32s3-20210327", "[INF] Gearbox6 r0.4 boot", "[INF] PSRAM 8MB ok",
    "[INF] SD mounted 32GB",    "[INF] SX1262 EU868 ok",    "[INF] RX 868.1 MHz  SF7  BW125",
    "[WRN] RSSI -114 dBm",      "[INF] Packet 418 received"};

} // namespace
void BuildTerminalNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* term = shell.ActiveStateAs<terminal::Vt100TerminalCore>();
    auto& sc = SharedScratch();
    const std::uint8_t tab =
        (term != nullptr) ? static_cast<std::uint8_t>(term->GetActiveTab()) % 3U : 0U;
    AddTabStrip(b, body, {"Local", "SSH", "UART"}, tab);
    const NodeId pane = b.AddNode(body, UiNodeKind::TerminalPane, 0, UiSizeMode::Fill);
    if (pane == api::user_interface::tree::kInvalidNode)
    {
        return;
    }
    auto& pn = b.Tree().Node(pane);
    pn.i1 = 1;
    const bool liveTerm =
        (shell.LiveContext() != nullptr && shell.LiveContext()->terminal != nullptr);
    if (!liveTerm && (tab == 1U || tab == 2U))
    {
        pn.userData = (tab == 1U) ? kSshTermLines.data() : kUartTermLines.data();
        pn.i0 = 8;
        return;
    }
    if (term == nullptr)
    {
        return;
    }
    const std::size_t off = term->GetScrollOffset();
    const std::size_t usable =
        std::min<std::size_t>(term->GetTotalLines(), terminal::Vt100TerminalCore::kRows);
    const std::size_t rows = (usable > off) ? std::min<std::size_t>(usable - off, 8U) : 0U;
    for (std::size_t r = 0U; r < rows; ++r)
    {
        std::array<char, 52U> buf{};
        std::size_t len = 0U;
        for (std::size_t c = 0U; c < terminal::Vt100TerminalCore::kColumns; ++c)
        {
            const auto cell = term->GetCell(off + (rows - 1U - r), c);
            const char32_t g = cell.has_value() ? cell.value().GetGlyph() : U' ';
            buf[c] = (g >= 32U && g <= 126U) ? static_cast<char>(g) : ' ';
            len = (buf[c] != ' ') ? (c + 1U) : len;
        }
        (void)sc.lines[r].assign({buf.data(), len});
        sc.lineViews[r] = sc.lines[r].view();
    }
    pn.userData = sc.lineViews.data();
    pn.i0 = static_cast<std::int32_t>(rows);
}

void SyncEmulatorBests(const DesktopShell& sh, bool isArcade, std::uint32_t sc, std::uint32_t au,
                       std::uint16_t fl, std::uint16_t lv, native_games::ArcadeHighScores& arc,
                       roguelike::DungeonBestRun& dg) noexcept
{
    auto* c = sh.LiveContext();
    if (isArcade && sc > arc.breakoutBest)
    {
        arc.breakoutBest = sc;
        (c && c->arcadePort)
            ? (void)native_games::ArcadeSavePersistence::SaveScores(arc, *c->arcadePort)
            : void();
    }
    else if (!isArcade && (fl > dg.maxDepth || lv > dg.maxLevel || au > dg.maxGold))
    {
        dg = {std::max(dg.maxDepth, fl), std::max(dg.maxLevel, lv), std::max(dg.maxGold, au)};
        (c && c->dungeonPort)
            ? (void)roguelike::DungeonSavePersistence::SaveBestRun(dg, *c->dungeonPort)
            : void();
    }
}

} // namespace gbx::apps::desktop_shell::views
