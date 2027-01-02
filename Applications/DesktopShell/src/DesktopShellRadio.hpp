/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellRadio.hpp
 *
 * Live mesh thread previews and validated radio controls.
 */
#pragma once

#include "DesktopShellCommsLive.hpp"
#include "DesktopShellMeshState.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/MeshCommunicator/MeshLiveBinding.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views::mesh_detail
{
using namespace api::user_interface::tree;
inline void ShowDelivery(DesktopShell& shell, MeshViewState& st) noexcept
{
    shell.SetActiveSubTab(kTabChats);
    if (!st.live)
        return PushFeed(st.ui, "Delivery", "", "No live radio");
    auto& status = shell.LiveContext()->meshStatus;
    (void)status.assign("Queued: ");
    (void)status.append_unsigned(shell.LiveContext()->mesh->OutboxQueuedCount());
}
inline void BuildLiveMesh(const DesktopShell& sh, const MeshChatController& mesh, UiBuilder& b,
                          NodeId body) noexcept
{
    const auto& ctx = *sh.LiveContext();
    AddInfoRow(b, body,
               mesh.ActiveProtocol() == MeshProtocolKind::MeshCore ? "MeshCore" : "Meshtastic",
               ctx.meshStatus.empty() ? (!ctx.meshReceiving   ? "Radio offline"
                                         : mesh.ThreadCount() ? "Up/down selects peer"
                                                              : "No chat selected")
                                      : ctx.meshStatus.view(),
               false, true);
    const auto selected = mesh.SelectedThreadIndex();
    const auto first = selected > 1U ? selected - 1U : 0U;
    for (auto i = first; i < mesh.ThreadCount() && i < first + 3U; ++i)
    {
        const auto& th = *mesh.ThreadAt(i);
        const auto c = b.AddNode(body, UiNodeKind::ChatMessage, 35, UiSizeMode::Fixed);
        b.Tree().Node(c).i2 = static_cast<int>(i);
        b.Tree().Node(c).flags |= i == selected ? kFlagSelected : kFlagNone;
        b.SetTexts(c, th.title.view(),
                   th.parked        ? "Parked"
                   : th.unreadCount ? "New"
                                    : "",
                   th.lastPreview.view());
    }
    const auto* thread = mesh.ActiveThread();
    AddSymbianInput(b, body, thread ? thread->draftUtf8.view() : "", "LoRa message...", true);
}

inline void SelectRadioThread(DesktopShell& sh, MeshChatController& mesh, bool previous) noexcept
{
    const auto n = mesh.ThreadCount();
    for (std::size_t i = 1; i <= n; ++i)
    {
        const auto index = (mesh.SelectedThreadIndex() + (previous ? n - i : i)) % n;
        if (mesh.ThreadAt(index)->parked)
            continue;
        (void)mesh.SelectThread(index);
        mesh.MarkActiveRead();
        sh.LiveContext()->mesh->Changed();
        return;
    }
}

inline void NodeInput(DesktopShell& sh, MeshViewState& st, ShellKey key) noexcept
{
    auto& mesh = st.Controller();
    const auto n = mesh.SnapshotFilteredNodes(st.nodes);
    if (!n)
        return;
    if (key != ShellKey::Enter)
    {
        StepCursor(sh, key, n);
        live_comms::StepMeshNodeCursor(sh, key);
        return;
    }
    const auto& node = st.nodes[std::min(sh.ActiveCursor(), n - 1)];
    auto* ctx = sh.LiveContext();
    if (st.live && node.protocol != mesh.ActiveProtocol())
    {
        (void)ctx->meshStatus.assign("Switch radio protocol");
        return;
    }
    const auto peer = node.identity.node_number_32().raw();
    std::array<char, 32> name{};
    const auto title = node.short_name.empty()
                           ? foundation::BufferWriter{name}.write("Node ").write_u64(peer).view()
                           : node.short_name.view();
    if (!mesh.UpsertThread(peer, node.protocol, title).is_ok())
    {
        if (st.live)
            (void)ctx->meshStatus.assign("Cannot open direct chat");
        return;
    }
    for (std::size_t i = 0; i < mesh.ThreadCount(); ++i)
    {
        const auto* row = mesh.ThreadAt(i);
        if (row->peerNode32 != peer || row->protocol != node.protocol)
            continue;
        if (!mesh.SelectThread(i).is_ok())
            return;
        st.ui.channelTab = 2;
        sh.SetActiveCursor(i);
        if (st.live)
        {
            mesh.MarkActiveRead();
            ctx->mesh->Changed();
            ctx->meshStatus.clear();
        }
        sh.SetActiveSubTab(kTabChats);
        return;
    }
}

inline bool StepRadio(DesktopShell& shell, std::size_t index) noexcept
{
    auto* ctx = shell.LiveContext();
    if (!ctx || !ctx->mesh || !ctx->configureRadio)
    {
        return false;
    }
    auto next = ctx->radio;
    using P = ModemPresetKind;
    const bool mc = ctx->mesh->Controller().ActiveProtocol() == MeshProtocolKind::MeshCore;
    if (index == 1U)
    {
        next.region = next.region == 2U ? 4U : static_cast<std::uint8_t>((next.region + 1U) % 6U);
        if (mc)
        {
            next.preset = P::MeshCoreStandard;
        }
    }
    else if (index == 2U)
    {
        if (mc)
        {
            next.preset = next.preset == P::MeshCoreStandard
                              ? (next.region == 0U ? P::MeshCoreEuNarrow : P::MeshCoreUsNarrow)
                              : P::MeshCoreStandard;
        }
        else
        {
            next.preset = next.preset == P::LongFast     ? P::MediumFast
                          : next.preset == P::MediumFast ? P::ShortFast
                          : next.preset == P::ShortFast  ? P::LongSlow
                                                         : P::LongFast;
        }
    }
    else
    {
        next.powerDbm = next.powerDbm <= 14 ? 22 : next.powerDbm > 17 ? 17 : 14;
    }
    if (!ctx->configureRadio(ctx->hostCtx, next))
    {
        return false;
    }
    shell.SaveRadioRegion(next.region);
    return ctx->persistSettings && ctx->settingsSaved;
}

inline void BuildRadioTab(const DesktopShell& shell, const MeshViewState& st, UiBuilder& b,
                          NodeId body) noexcept
{
    const auto* ctx = shell.LiveContext();
    const auto cfg = ctx ? ctx->radio : LiveRadioSettings{};
    const auto mod = modulation_for_preset(cfg.preset);
    std::array<char, 32U> preset{}, power{}, duty{};
    const std::array<std::pair<SV, SV>, 4U> rows{
        {{"Protocol", st.Controller().ActiveProtocol() == MeshProtocolKind::MeshCore
                          ? "MeshCore"
                          : "Meshtastic"},
         {"Region", kRegions[cfg.region % kRegions.size()]},
         {"Preset", foundation::BufferWriter{preset}
                        .write("SF")
                        .write_u64(mod.spreading_factor)
                        .write(" / ")
                        .write_u64(mod.bandwidth_hz)
                        .write(" Hz")
                        .view()},
         {"TX Power",
          foundation::BufferWriter{power}.write_i64(cfg.powerDbm).write(" dBm").view()}}};
    for (std::size_t i = 0U; i < rows.size(); ++i)
    {
        const NodeId r = b.AddAbsolute(body, UiNodeKind::SettingRow, 0,
                                       static_cast<std::int16_t>(46 + i * 33U), 310, 33);
        b.Tree().Node(r).flags |= i == shell.ActiveCursor() ? kFlagSelected : kFlagNone;
        b.SetTexts(r, rows[i].first, rows[i].second);
    }
    const auto bar = b.AddAbsolute(body, UiNodeKind::ProgressBar, 0, 178, 320, 36);
    auto& node = b.Tree().Node(bar);
    node.flags |= kFlagExpanded;
    node.i0 = ctx ? static_cast<std::int32_t>(ctx->airtimeMs) : 0;
    node.i1 = ctx ? static_cast<std::int32_t>(ctx->budgetMs + ctx->airtimeMs) : 1;
    b.SetTexts(bar, st.ui.radioFailed ? "Radio change failed" : "Hourly TX",
               ctx ? foundation::BufferWriter{duty}
                         .write_u64(ctx->airtimeMs)
                         .write(" / ")
                         .write_u64(ctx->budgetMs + ctx->airtimeMs)
                         .write(" ms")
                         .view()
                   : "Offline");
}
} // namespace gbx::apps::desktop_shell::views::mesh_detail
