/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellMeshState.hpp
 *
 * Internal state, constants, and seed helpers for DesktopShell's LoRa Mesh view.
 * Packed inside DesktopShell::m_activeStorage union for zero static .bss overhead.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Applications/MeshCommunicator/MeshChatController.hpp"
#include "gbx/Foundation/StaticString.hpp"

namespace gbx::apps::desktop_shell::views::mesh_detail
{

using namespace api::mesh_radio;
using mesh_communicator::MeshChatController;
using SV = std::string_view;

inline constexpr std::uint8_t kTabChats = 0U;
inline constexpr std::uint8_t kTabNodes = 1U;
inline constexpr std::uint8_t kTabRadio = 2U;
inline constexpr std::size_t kMaxNodes = 4U;
inline constexpr std::size_t kRadioCount = 4U;

inline constexpr std::array<SV, 7U> kMeshOpts{
    "Ping peer",  "Route probe (receipt)", "Switch channel", "Choose peer", "Delivery status",
    "Duty stats", "Radio settings",
};
inline constexpr std::array<SV, 6U> kRegions{"EU868",       "US915",  "AS923",
                                             "Unsupported", "ANZ915", "RU868"};

struct MeshFeedLine
{
    foundation::StaticString<28U> header{};
    foundation::StaticString<8U> time{};
    foundation::StaticString<64U> body{};
};

struct MeshUiOverlayState
{
    std::uint8_t channelTab{0U};
    bool radioFailed{false};
    std::uint32_t dutyPermille{4U};
    bool optionsOpen{false};
    std::size_t optionsCursor{2U};
    std::size_t feedCount{0U};
    std::size_t feedScroll{0U};
    std::array<MeshFeedLine, 6U> feed{};
};

struct MeshViewState
{
    MeshChatController mesh{};
    MeshUiOverlayState ui{};
    MeshChatController* live{nullptr};
    mutable std::array<NodeRecord, MeshNodeDirectory::kCapacity> nodes{};
    [[nodiscard]] MeshChatController& Controller() noexcept { return live ? *live : mesh; }
    [[nodiscard]] const MeshChatController& Controller() const noexcept
    {
        return live ? *live : mesh;
    }
};

inline void SelectPeer(DesktopShell& sh, MeshViewState& st, std::size_t count) noexcept
{
    const auto& node = st.nodes[std::min(sh.ActiveCursor(), count - 1)];
    const auto peer = node.identity.node_number_32().raw();
    auto& mesh = st.Controller();
    if (!mesh.UpsertThread(peer, node.protocol, node.short_name.view()).is_ok())
        return;
    for (std::size_t i = 0; i < mesh.ThreadCount(); ++i)
    {
        const auto* thread = mesh.ThreadAt(i);
        if (thread && thread->peerNode32 == peer && thread->protocol == node.protocol)
        {
            (void)mesh.SelectThread(i);
            st.ui.channelTab = 2;
            sh.SetActiveCursor(i);
            return sh.SetActiveSubTab(kTabChats);
        }
    }
}
inline void PushFeed(MeshUiOverlayState& ui, SV hdr, SV tm, SV msg) noexcept
{
    if (ui.feedCount >= ui.feed.size())
    {
        std::shift_left(ui.feed.begin(), ui.feed.end(), 1);
        ui.feedCount = ui.feed.size() - 1U;
    }
    auto& d = ui.feed[ui.feedCount++];
    (void)d.header.assign(hdr);
    (void)d.time.assign(tm);
    (void)d.body.assign(msg);
    ui.feedScroll = 0U;
}

inline void SeedNode(MeshChatController& mesh, std::uint32_t id, MeshProtocolKind proto, SV name,
                     NodeRole role, std::int16_t rssi, std::int8_t snrQdb, std::uint8_t hops,
                     std::uint8_t bat, bool fav) noexcept
{
    NodeRecord rec{};
    rec.identity = NodeIdentity::from_node_number32(id);
    rec.protocol = proto;
    (void)rec.short_name.assign(name);
    (void)rec.long_name.assign(name);
    rec.role = role;
    rec.last_rssi_dbm = rssi;
    rec.last_snr_quarter_db = snrQdb;
    rec.hops_away = hops;
    rec.battery.emplace(NodeBatteryInfo{bat, 3950U, bat > 100U});
    rec.is_favorite = fav;
    (void)mesh.UpsertNode(rec);
}

} // namespace gbx::apps::desktop_shell::views::mesh_detail
