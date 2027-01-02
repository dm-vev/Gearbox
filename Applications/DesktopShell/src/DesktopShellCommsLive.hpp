/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellCommsLive.hpp
 *
 * Shared zero-heap live-binding synchronization, checkpoint envelope parsing,
 * wall-clock timestamp formatting, and dispatch helpers for Telegram, Mail,
 * LoRa Mesh, RSS, and AI Assist views inside `DesktopShell`.
 */

#pragma once

#include <algorithm>
#include <array>
#include <span>
#include <string_view>

#include "DesktopShellMeshState.hpp"
#include "DesktopShellTelegramState.hpp"
#include "gbx/Applications/AiAssistant/AiLiveBinding.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Applications/MailClient/MailLiveBinding.hpp"
#include "gbx/Applications/MeshCommunicator/MeshLiveBinding.hpp"
#include "gbx/Applications/RssReader/RssLiveBinding.hpp"
#include "gbx/Applications/TelegramCommunicator/TelegramLiveBinding.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views::live_comms
{

using SV = std::string_view;

inline constexpr std::size_t kTgCkptBytes =
    foundation::CheckpointHeader::kEncodedBytes +
    telegram_detail::tg::TelegramChatController::kMaxCheckpointPayloadBytes;
struct MeshLiveBox
{
    mesh_detail::MeshViewState state{};
};
struct TelegramLiveBox
{
    telegram_detail::TelegramViewState state{};
    std::array<std::uint8_t, kTgCkptBytes> ckpt{};
};

[[nodiscard]] SV FormatClockHm(const LiveWallClockSnapshot& clk, std::span<char, 12U> out) noexcept;
[[nodiscard]] SV FormatClockDateHm(const LiveWallClockSnapshot& clk,
                                   std::span<char, 40U> out) noexcept;
[[nodiscard]] SV FormatTime12h(std::uint32_t mins, std::span<char, 16U> out) noexcept;

template <typename Binding>
inline bool Persist(DesktopShell& sh, Binding& binding, std::span<std::uint8_t> ckpt) noexcept
{
    if (binding.SaveState(ckpt).is_ok())
    {
        return true;
    }
    if (auto* ctx = sh.LiveContext())
    {
        (void)ctx->commsStatus.assign("Cache write failed");
        ctx->commsDirty = true;
    }
    return false;
}

inline bool DispatchTelegramOutgoing(DesktopShell& sh, telegram_detail::TelegramViewState& st,
                                     std::int64_t tid, SV text) noexcept
{
    auto* ctx = sh.LiveContext();
    if (!ctx || !ctx->telegram)
    {
        return !ctx && st.Controller().QueueOutgoing(tid, text).has_value();
    }
    const auto sent = ctx->telegram->SendMessage(tid, text, st.reply);
    auto* box = sh.ActiveStateAs<TelegramLiveBox>();
    if (!sent)
    {
        st.notice = "Send failed";
    }
    if (!Persist(sh, *ctx->telegram, box->ckpt))
    {
        st.notice = "Cache write failed";
    }
    return sent.has_value();
}

[[nodiscard]] inline bool SyncMeshFromLive(DesktopShell& sh, MeshLiveBox& box) noexcept
{
    auto* ctx = sh.LiveContext();
    if (ctx == nullptr || ctx->mesh == nullptr)
    {
        return false;
    }
    box.state.live = &ctx->mesh->Controller();
    return true;
}

inline void ToggleMeshProtocol(DesktopShell& sh, mesh_detail::MeshChatController& mesh) noexcept
{
    if (auto* ctx = sh.LiveContext(); ctx != nullptr && ctx->mesh != nullptr)
    {
        if (!ctx->mesh->SwitchProtocol().has_value())
        {
            (void)ctx->meshStatus.assign("Radio switch failed");
            return;
        }
        ctx->radio.preset = mesh.ActiveProtocol() == api::mesh_radio::MeshProtocolKind::MeshCore
                                ? api::mesh_radio::ModemPresetKind::MeshCoreStandard
                                : api::mesh_radio::ModemPresetKind::LongFast;
        if (const auto* th = mesh.ActiveThread(); th && th->parked)
        {
            for (std::size_t i = 0U; i < mesh.ThreadCount(); ++i)
            {
                if (!mesh.ThreadAt(i)->parked)
                {
                    (void)mesh.SelectThread(i);
                    break;
                }
            }
        }
        sh.NotifySettingsChanged();
        if (!ctx->settingsSaved || !ctx->persistSettings)
            (void)ctx->meshStatus.assign("Settings not saved");
        return;
    }
    (void)mesh.HotSwitchProtocol();
}

inline void DispatchMeshTx(DesktopShell& sh, MeshLiveBox& box, SV text,
                           std::uint64_t nowMs) noexcept
{
    auto& mesh = box.state.Controller();
    auto& ui = box.state.ui;
    std::array<std::uint8_t, 256U> wire{};
    std::array<char, 12U> tBuf{};
    auto* ctx = sh.LiveContext();
    const bool isLive = (ctx != nullptr && ctx->mesh != nullptr);
    const SV tm = (isLive && sh.LiveClock().synced) ? FormatClockHm(sh.LiveClock(), tBuf)
                                                    : SV{isLive ? "Live" : "10:12"};
    if (isLive)
    {
        const std::uint32_t prevQ = ctx->mesh->OutboxQueuedCount();
        const auto sent = ctx->mesh->ComposeTransmit(text, wire, nowMs);
        if (sent.has_value())
        {
            (void)ctx->meshStatus.assign(mesh.ActiveThread()->peerNode32 ==
                                                 api::mesh_radio::kBroadcastNodeNumber32
                                             ? "Broadcast queued #"
                                             : "Pending #");
            (void)ctx->meshStatus.append_unsigned(sent->packetId);
            (void)ctx->meshStatus.append(" to ");
            (void)ctx->meshStatus.append_unsigned(mesh.ActiveThread()->peerNode32);
        }
        else
        {
            (void)ctx->meshStatus.assign(ctx->mesh->OutboxQueuedCount() > prevQ ? "Saved offline"
                                                                                : "TX failed");
        }
        return;
    }
    if (ctx)
        return;
    if (mesh.ComposeWireMessage(text, wire, nowMs).has_value())
    {
        mesh.MarkActiveRead();
        mesh_detail::PushFeed(ui, "YOU · Direct TX", tm, text);
        ui.dutyPermille = std::min<std::uint32_t>(ui.dutyPermille + 1U, 10U);
    }
    else
    {
        mesh_detail::PushFeed(ui, "ERR · TX Failed", tm, text);
    }
}

inline SV SubmitAiLivePrompt(DesktopShell& sh, std::span<std::uint8_t> ckpt, SV prompt,
                             std::uint64_t nowMs) noexcept
{
    auto* ctx = sh.LiveContext();
    ctx->ai->Model().SetOnline(ctx->bridgeStatus.bridgeConnected);
    const auto res = ctx->ai->SubmitPrompt(prompt, nowMs);
    if (!res)
    {
        return "Dispatch failed";
    }
    if (!Persist(sh, *ctx->ai, ckpt))
    {
        return "Cache write failed";
    }
    return res->queuedOffline ? "Queued offline" : "Queued";
}

[[nodiscard]] SV FormatMailDate(const DesktopShell& sh, std::uint64_t tsMs, std::uint64_t dayMs,
                                std::span<char, 40U> out) noexcept;
void StepMeshNodeCursor(DesktopShell& sh, ShellKey k) noexcept;
template <typename ComposeFn>
inline void ExecMailAction(DesktopShell& sh, mail_client::MailInboxModel& model,
                           std::span<std::uint8_t> ckpt, std::size_t opt,
                           const mail_client::MailMessage* cur, std::uint32_t id,
                           std::uint64_t nowMs, ComposeFn&& onCompose) noexcept
{
    auto* ctx = sh.LiveContext();
    if (opt == 3U || (opt <= 2U && cur != nullptr))
    {
        onCompose(opt == 3U ? nullptr : cur, opt == 2U);
    }
    else if (opt == 4U && cur != nullptr)
    {
        (void)model.SetRead(id, !cur->IsRead());
    }
    else if (opt == 5U && cur != nullptr)
    {
        (void)model.MoveToFolder(id, mail_client::MailFolder::Archive);
        sh.SetActiveDetailOpen(false);
    }
    if ((opt == 4 || opt == 5 || opt == 6) && ctx && ctx->mail)
    {
        (void)Persist(sh, *ctx->mail, ckpt);
    }
    else if (opt == 6U && model.PeekNextQueued() != nullptr)
    {
        (void)model.MarkQueuedSent(model.PeekNextQueued()->queueId, nowMs);
    }
}

} // namespace gbx::apps::desktop_shell::views::live_comms

#include "DesktopShellCommsClock.hpp"
