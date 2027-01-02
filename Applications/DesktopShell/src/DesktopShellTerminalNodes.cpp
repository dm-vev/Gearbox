/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellTerminalNodes.cpp
 * Terminal rendering for the active serial session.
 */
#include "DesktopShellSerialMonitor.hpp"

#include <array>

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
    using namespace api::user_interface::tree;
    const auto* view = shell.ActiveStateAs<TerminalView>();
    if (!view)
        return;
    const auto tab = static_cast<std::uint8_t>(view->Screen().GetActiveTab());
    const bool uart = !view->live || (view->session && view->session->UsingUart());
    AddTabStrip(b, body, {"Local", "SSH", uart ? "UART" : "USB-CDC"}, tab);
    const bool fixture = !shell.LiveContext() && tab != 0U;
    const auto pane = b.AddNode(
        body, fixture ? UiNodeKind::TerminalPane : UiNodeKind::PixelViewport, 0, UiSizeMode::Fill);
    if (pane == kInvalidNode)
        return;
    auto& node = b.Tree().Node(pane);
    if (fixture)
    {
        node.userData = tab == 1U ? kSshTermLines.data() : kUartTermLines.data();
        node.i0 = 8;
        node.i1 = view->large ? 2 : 1;
        if (view->large)
            node.flags |= kFlagAccent;
    }
    else
    {
        node.flags |= kFlagAccent;
        node.userData = &view->callback;
    }
    if (view->menu)
        AddPopupOverlay(b, body, TerminalView::Options, view->choice, 4, 165);
}

} // namespace gbx::apps::desktop_shell::views
