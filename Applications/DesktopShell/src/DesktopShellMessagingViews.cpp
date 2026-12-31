/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellMessagingViews.cpp
 * LoRa Mesh chat/nodes/radio views with union-packed state and TX error check.
 */
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>
#include <utility>

#include "DesktopShellCommsLive.hpp"
#include "DesktopShellMeshState.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using live_comms::MeshLiveBox;
using namespace mesh_detail;

void BuildChatsTab(const MeshViewState& st, UiBuilder& b, NodeId body) noexcept
{
    const auto& mesh = st.mesh;
    const auto& ui = st.ui;
    AddTabStrip(b, body, {"Public #0", "Ops #1", "Direct"}, ui.channelTab, false);
    const NodeId feed = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    b.Tree().Node(feed).wMode = UiSizeMode::Fixed;
    b.Tree().Node(feed).fixedW = 310;
    const std::size_t vis = 3U, maxSc = (ui.feedCount > vis) ? (ui.feedCount - vis) : 0U;
    const std::size_t endIdx = ui.feedCount - std::min(ui.feedScroll, maxSc);
    const std::size_t startIdx = (endIdx > vis) ? (endIdx - vis) : 0U;
    if (ui.feedCount == 0U)
    {
        const NodeId emp = b.AddNode(feed, UiNodeKind::Label, 40, UiSizeMode::Fixed);
        b.Tree().Node(emp).align = E72TextAlign::Center;
        b.SetTexts(emp, "No LoRa messages yet");
    }
    for (std::size_t i = startIdx; i < endIdx; ++i)
    {
        const NodeId c = b.AddNode(feed, UiNodeKind::ChatMessage, 46, UiSizeMode::Fixed);
        b.Tree().Node(c).flags |= static_cast<std::uint8_t>(
            kFlagActive | ((i + 1U == endIdx) ? kFlagSelected : kFlagNone));
        b.SetTexts(c, ui.feed[i].header.view(), ui.feed[i].time.view(), ui.feed[i].body.view());
    }
    AddAppScrollbar(b, body, 49, 134, vis, ui.feedCount, startIdx);
    const auto* th = mesh.ActiveThread();
    AddSymbianInput(b, body, th ? th->draftUtf8.view() : "", "LoRa message...", true,
                    (mesh.ActiveProtocol() == MeshProtocolKind::MeshCore) ? "200 B" : "232 B");
}

void BuildNodesTab(const DesktopShell& shell, const MeshChatController& mesh, UiBuilder& b,
                   NodeId body) noexcept
{
    const auto* ctx = shell.LiveContext();
    const bool isLive = (ctx != nullptr && ctx->mesh != nullptr);
    std::array<NodeRecord, kMaxNodes> nodes{};
    const std::size_t count = mesh.SnapshotFilteredNodes(nodes);
    if (isLive && count == 0U)
    {
        const NodeId r = b.AddNode(body, UiNodeKind::Label, 40, UiSizeMode::Fixed);
        b.Tree().Node(r).align = E72TextAlign::Center;
        b.SetTexts(r, shell.Tr("No LoRa nodes heard", "Нет LoRa узлов"));
        return;
    }
    const std::size_t cur = count ? std::min(shell.ActiveCursor(), count - 1U) : 0U;
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    b.Tree().Node(list).wMode = UiSizeMode::Fixed;
    b.Tree().Node(list).fixedW = 310;
    for (std::size_t i = 0U; i < count; ++i)
    {
        const NodeRecord& n = nodes[i];
        const NodeId r = b.AddNode(list, UiNodeKind::ListRow, 48, UiSizeMode::Fixed);
        if (r == kInvalidNode)
        {
            continue;
        }
        auto& rn = b.Tree().Node(r);
        rn.icon =
            (n.role == NodeRole::Router)
                ? E72IconId::Mesh
                : ((n.role == NodeRole::Repeater) ? E72IconId::Internet : E72IconId::ChatIcon);
        rn.iconSize = E72IconSize::S24, rn.font = E72FontFace::Bold14, rn.i0 = rn.i1 = 1;
        rn.flags |= (i == cur) ? kFlagSelected : kFlagNone;
        const SV call = n.short_name.view();
        const SV roleStr = (n.role == NodeRole::Router)
                               ? "Router"
                               : ((n.role == NodeRole::Repeater) ? "Relay" : "Client");
        std::array<char, 24U> dBuf{};
        const SV dist = isLive ? foundation::BufferWriter{dBuf}
                                     .write_i64(n.last_rssi_dbm)
                                     .write(" dBm · ")
                                     .write(n.hops_away == 0U ? SV{"Dir"} : SV{"Hop"})
                                     .view()
                               : (call == "K3PL"   ? "1.4 km · 2m"
                                  : call == "N7CW" ? "620 m · 4m"
                                  : call == "W6DX" ? "3.2 km · 7m"
                                                   : "5.8 km · 13m");
        std::array<char, 28U> tBuf{};
        std::array<char, 36U> sBuf{};
        foundation::BufferWriter sw{sBuf};
        // NOLINTNEXTLINE(bugprone-signed-char-misuse,cert-str34-c)
        const std::int32_t q = n.last_snr_quarter_db, aq = (q >= 0) ? q : -q;
        sw.write(q >= 0 ? "+" : "-").write_i64(aq / 4).write((aq % 4) == 2 ? ".5 dB" : ".0 dB");
        if (n.battery.has_value())
        {
            sw.write(" · ").write_u64(n.battery->charge_percent).write("%");
        }
        b.SetTexts(r, foundation::BufferWriter{tBuf}.write(call).write("  ").write(roleStr).view(),
                   dist, sw.view());
    }
    AddAppScrollbar(b, body, 26, 188, 4U, count, 0U);
}

void BuildRadioTab(const DesktopShell& shell, const MeshViewState& st, UiBuilder& b,
                   NodeId body) noexcept
{
    const auto& mesh = st.mesh;
    const auto& ui = st.ui;
    const std::array<std::pair<SV, SV>, kRadioCount> rows{{
        {"Protocol",
         mesh.ActiveProtocol() == MeshProtocolKind::MeshCore ? "MeshCore" : "Meshtastic"},
        {"Region", kRegions[ui.regionIdx % kRegions.size()]},
        {"Preset", kPresets[ui.presetIdx % kPresets.size()]},
        {"TX Power", kTxPowers[ui.txPowerIdx % kTxPowers.size()]},
    }};
    const std::size_t cur = std::min(shell.ActiveCursor(), rows.size() - 1U);
    for (std::size_t i = 0U; i < rows.size(); ++i)
    {
        const NodeId r = b.AddAbsolute(body, UiNodeKind::SettingRow, 0,
                                       static_cast<std::int16_t>(24 + i * 38U), 310, 41);
        b.Tree().Node(r).flags |= (i == cur) ? kFlagSelected : kFlagNone;
        b.SetTexts(r, rows[i].first, rows[i].second);
    }
    AddAppScrollbar(b, body, 26, 152, 4U, 6U, 0U);
    const NodeId pb = b.AddAbsolute(body, UiNodeKind::ProgressBar, 0, 180, 320, 36);
    auto& pn = b.Tree().Node(pb);
    pn.flags |= kFlagExpanded;
    pn.i0 = static_cast<std::int32_t>(std::min<std::uint32_t>(ui.dutyPermille, 10U));
    pn.i1 = 10;
    std::array<char, 20U> dBuf{};
    b.SetTexts(pb, "Duty cycle",
               foundation::BufferWriter{dBuf}
                   .write_u64(ui.dutyPermille / 10U)
                   .write(".")
                   .write_u64(ui.dutyPermille % 10U)
                   .write("% / 1.0%")
                   .view());
}

void ExecMeshOption(DesktopShell& shell, MeshLiveBox& box, std::uint64_t nowMs) noexcept
{
    auto& st = box.state;
    auto& mesh = st.mesh;
    auto& ui = st.ui;
    const bool isLive = (shell.LiveContext() != nullptr && shell.LiveContext()->mesh != nullptr);
    const std::size_t p = ui.optionsCursor;
    ui.optionsOpen = false;
    if (p == 0U || p == 1U || p == 4U)
    {
        if (isLive && p != 4U)
            return live_comms::DispatchMeshTx(shell, box, p == 0U ? "PING" : "TRACE", nowMs),
                   shell.SetActiveSubTab(kTabChats);
        if (p == 1U)
            (void)mesh.RecordTracerouteSummary(
                {true, true, mesh.ActiveProtocol(), 0xA1B2C3D4U, 142U, 26, 1U, 1U});
        PushFeed(ui, p == 0U ? "LOCAL · Ping" : (p == 1U ? "TRACE · K3PL" : "CHANNEL · QR"),
                 "10:12",
                 p == 0U ? "Ping sent on EU868 (3 nodes ACK)"
                         : (p == 1U ? "1 hop · RTT 142 ms · +6.5 dB" : "Public #0 PSK: AQ== EU868"));
        shell.SetActiveSubTab(kTabChats);
    }
    else if (p == 2U)
    {
        ui.channelTab = static_cast<std::uint8_t>((ui.channelTab + 1U) % 3U);
        (void)mesh.SelectThread(ui.channelTab % std::max<std::size_t>(mesh.ThreadCount(), 1U));
        shell.SetActiveSubTab(kTabChats);
    }
    else
        shell.SetActiveSubTab(p == 3U ? kTabNodes : kTabRadio), shell.SetActiveCursor(0U);
}

void HandleChatsInput(DesktopShell& shell, MeshLiveBox& box, const ShellInputEvent& ev,
                      std::uint64_t nowMs) noexcept
{
    auto& mesh = box.state.mesh;
    auto& ui = box.state.ui;
    const std::size_t sel = mesh.SelectedThreadIndex();
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        if (ev.key == ShellKey::Up)
            ui.feedScroll =
                std::min(ui.feedScroll + 1U, (ui.feedCount > 3U) ? (ui.feedCount - 3U) : 0U);
        else if (ui.feedScroll > 0U)
            --ui.feedScroll;
        else if (sel + 1U < mesh.ThreadCount())
        {
            (void)mesh.SelectThread(sel + 1U);
            ui.channelTab = static_cast<std::uint8_t>(sel + 1U);
            if (auto* ctx = shell.LiveContext(); ctx != nullptr && ctx->mesh != nullptr)
                ctx->mesh->ScrollThread(1);
        }
    }
    else if (ev.key == ShellKey::Enter)
    {
        if (const auto* th = mesh.ActiveThread(); th && !th->draftUtf8.view().empty())
        {
            const foundation::StaticString<64U> sent{th->draftUtf8.view()};
            live_comms::DispatchMeshTx(shell, box, sent.view(), nowMs);
        }
    }
    else if (const auto* th = mesh.ActiveThread(); th)
    {
        std::array<char, mesh_communicator::MeshThreadRecord::kMaxDraftBytes + 1U> buf{};
        std::size_t len = th->draftUtf8.size();
        std::copy_n(th->draftUtf8.view().data(), len, buf.data());
        if (EditLineInput(buf.data(), buf.size(), len, ev))
        {
            (void)mesh.SetThreadDraft(sel, {buf.data(), len});
        }
    }
}

} // namespace

void InitMeshView(DesktopShell& shell, std::uint64_t /*nowMs*/) noexcept
{
    auto* box = shell.EmplaceActiveState<MeshLiveBox>();
    if (live_comms::SyncMeshFromLive(shell, *box))
    {
        return;
    }
    auto* st = &box->state;
    PushFeed(st->ui, "OPS · Beacon", "10:02", "Ridge solar relay online at 84%.");
    PushFeed(st->ui, "K3PL · 1 hop · +6.5 dB", "10:06", "Can you hear me from the ridge?");
    PushFeed(st->ui, "N7CW · Direct · +9.0 dB", "10:08", "Loud and clear at base camp.");
    PushFeed(st->ui, "K3PL · 1 hop · +6.5 dB", "10:10", "Relay is up. Switching to Ops.");
    auto& mesh = st->mesh;
    (void)mesh.UpsertThread(0xA1B2C3D4U, MeshProtocolKind::MeshCore, "Public #0");
    (void)mesh.UpsertThread(0xD4C3B2A1U, MeshProtocolKind::Meshtastic, "Ops #1");
    SeedNode(mesh, 0xA1B2C3D4U, MeshProtocolKind::MeshCore, "K3PL", NodeRole::Router, -74, 26, 1U,
             86U, true);
    SeedNode(mesh, 0xB2C3D4E5U, MeshProtocolKind::MeshCore, "N7CW", NodeRole::Client, -64, 36, 0U,
             74U, true);
    SeedNode(mesh, 0xC3D4E5F6U, MeshProtocolKind::MeshCore, "W6DX", NodeRole::Repeater, -88, 8, 1U,
             98U, false);
    SeedNode(mesh, 0xD4C3B2A1U, MeshProtocolKind::Meshtastic, "K7MT", NodeRole::Client, -102, -18,
             2U, 42U, false);
}

void BuildMeshNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* box = shell.ActiveStateAs<MeshLiveBox>();
    if (!box)
    {
        return;
    }
    const auto* st = &box->state;
    const std::uint8_t tab = shell.ActiveSubTab();
    tab == kTabNodes
        ? BuildNodesTab(shell, st->mesh, b, body)
        : (tab == kTabRadio ? BuildRadioTab(shell, *st, b, body) : BuildChatsTab(*st, b, body));
    if (st->ui.optionsOpen)
    {
        AddPopupOverlay(b, body, kMeshOpts, st->ui.optionsCursor, 4, 177);
    }
}

void HandleMeshInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* box = shell.ActiveStateAs<MeshLiveBox>();
    if (!box)
    {
        return;
    }
    auto* st = &box->state;
    auto& mesh = st->mesh;
    auto& ui = st->ui;
    const auto k = ev.key;
    if (ui.optionsOpen)
    {
        (k == ShellKey::Back || k == ShellKey::Backspace || k == ShellKey::Menu)
            ? static_cast<void>(ui.optionsOpen = false)
            : (k == ShellKey::Enter
                   ? ExecMeshOption(shell, *box, nowMs)
                   : (k == ShellKey::Up || k == ShellKey::Down
                          ? static_cast<void>(
                                ui.optionsCursor =
                                    (ui.optionsCursor + (k == ShellKey::Up ? 6U : 1U)) % 7U)
                          : static_cast<void>(0)));
        return;
    }
    const std::uint8_t tab = shell.ActiveSubTab();
    if (k == ShellKey::Back || (k == ShellKey::Backspace && tab != kTabChats))
    {
        shell.ReturnHome();
    }
    else if (k == ShellKey::Menu ||
             (tab != kTabChats && k == ShellKey::Char && (ev.ascii | 32) == 'o'))
    {
        ui.optionsOpen = true;
    }
    else if (k == ShellKey::Left || k == ShellKey::Right)
    {
        shell.SetActiveSubTab(
            static_cast<std::uint8_t>((tab + (k == ShellKey::Left ? 2U : 1U)) % 3U));
        shell.SetActiveCursor(shell.ActiveSubTab() == kTabChats ? mesh.SelectedThreadIndex() : 0U);
    }
    else if (k == ShellKey::Tab)
    {
        live_comms::ToggleMeshProtocol(shell, mesh);
    }
    else if (tab == kTabNodes)
    {
        StepCursor(shell, k, std::max<std::size_t>(mesh.NodeCount(), 1U));
        live_comms::StepMeshNodeCursor(shell, k);
    }
    else if (tab == kTabRadio)
    {
        const std::size_t cur = std::min(shell.ActiveCursor(), kRadioCount - 1U);
        if (k != ShellKey::Enter)
        {
            StepCursor(shell, k, kRadioCount);
        }
        else if (cur == 0U)
        {
            live_comms::ToggleMeshProtocol(shell, mesh);
        }
        else
        {
            std::uint8_t* p =
                (cur == 1U) ? &ui.regionIdx : (cur == 2U ? &ui.presetIdx : &ui.txPowerIdx);
            *p = static_cast<std::uint8_t>((*p + 1U) % (cur == 1U ? 4U : 3U));
        }
    }
    else
    {
        HandleChatsInput(shell, *box, ev, nowMs);
    }
}

} // namespace gbx::apps::desktop_shell::views
