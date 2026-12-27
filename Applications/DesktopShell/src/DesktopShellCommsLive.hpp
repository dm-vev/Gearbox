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

inline constexpr std::size_t kMeshEnvBytes = 11264U;
struct MeshLiveBox
{
    mesh_detail::MeshViewState state{};
    std::array<std::uint8_t, kMeshEnvBytes> env{}, scratch{};
};
[[nodiscard]] inline std::span<const std::uint8_t>
ExtractEnvelope(std::span<const std::uint8_t> buf, std::uint32_t expectedMagic) noexcept
{
    foundation::BinaryReader r{buf};
    const auto mg = r.ReadU32(), ver = r.ReadU32(), len = r.ReadU32();
    const std::size_t tot = (mg && ver && len && *mg == expectedMagic)
                                ? (foundation::CheckpointHeader::kEncodedBytes + *len)
                                : (buf.size() + 1U);
    return (tot <= buf.size()) ? buf.subspan(0U, tot) : std::span<const std::uint8_t>{};
}

template <typename LoadFn, typename SaveFn, typename RestoreFn>
inline void SyncCheckpoint(std::span<std::uint8_t> buf, std::uint32_t magic, LoadFn&& loadFn,
                           SaveFn&& saveFn, RestoreFn&& restoreFn) noexcept
{
    loadFn(buf);
    auto env = ExtractEnvelope(buf, magic);
    if (env.empty())
    {
        std::fill_n(buf.data(), foundation::CheckpointHeader::kEncodedBytes, std::uint8_t{0U});
        saveFn(buf);
        env = ExtractEnvelope(buf, magic);
    }
    if (!env.empty())
    {
        restoreFn(env);
    }
}

[[nodiscard]] inline SV FormatClockHm(const LiveWallClockSnapshot& clk,
                                      std::span<char, 12U> out) noexcept
{
    const std::uint64_t h = clk.hour % 24U, m = clk.minute % 60U;
    return foundation::BufferWriter{out}
        .write_u64(h)
        .write(m < 10U ? ":0" : ":")
        .write_u64(m)
        .view();
}

[[nodiscard]] inline SV FormatClockDateHm(const LiveWallClockSnapshot& clk,
                                          std::span<char, 40U> out) noexcept
{
    const std::uint64_t h = clk.hour % 24U, m = clk.minute % 60U;
    return foundation::BufferWriter{out}
        .write_u64(clk.year)
        .write(clk.month < 10U ? "-0" : "-")
        .write_u64(clk.month)
        .write(clk.day < 10U ? "-0" : "-")
        .write_u64(clk.day)
        .write(", ")
        .write_u64(h)
        .write(m < 10U ? ":0" : ":")
        .write_u64(m)
        .view();
}

[[nodiscard]] inline SV FormatTime12h(std::uint32_t mins, std::span<char, 16U> out) noexcept
{
    const std::uint32_t h = (mins / 60U) % 24U, m = mins % 60U;
    return foundation::BufferWriter{out}
        .write_u64((h % 12U) ? (h % 12U) : 12U)
        .write(m < 10U ? ":0" : ":")
        .write_u64(m)
        .write(h >= 12U ? " pm" : " am")
        .view();
}

[[nodiscard]] inline bool SyncTelegramFromLive(DesktopShell& sh,
                                               telegram_detail::TelegramViewState& st) noexcept
{
    auto* ctx = sh.LiveContext();
    if (ctx == nullptr || ctx->telegram == nullptr)
    {
        return false;
    }
    constexpr std::size_t kBuf =
        foundation::CheckpointHeader::kEncodedBytes +
        telegram_detail::tg::TelegramChatController::kMaxCheckpointPayloadBytes;
    std::array<std::uint8_t, kBuf> ckpt{};
    SyncCheckpoint(
        ckpt, telegram_detail::tg::TelegramChatController::kCheckpointMagic,
        [&](std::span<std::uint8_t> b) noexcept { (void)ctx->telegram->LoadState(b); },
        [&](std::span<std::uint8_t> b) noexcept { (void)ctx->telegram->SaveState(b); },
        [&](std::span<const std::uint8_t> e) noexcept { (void)st.ctrl.LoadCheckpoint(e); });
    return true;
}

inline void DispatchTelegramOutgoing(DesktopShell& sh, telegram_detail::TelegramViewState& st,
                                     std::int64_t tid, SV text) noexcept
{
    const auto localMsg = st.ctrl.QueueOutgoing(tid, text);
    auto* ctx = sh.LiveContext();
    if (ctx == nullptr || ctx->telegram == nullptr)
    {
        return;
    }
    const auto liveMsg = ctx->telegram->SendMessage(tid, text);
    if (localMsg.has_value())
    {
        const auto rc = liveMsg.has_value()
                            ? (ctx->bridgeStatus.bridgeConnected
                                   ? telegram_detail::tg::DeliveryReceipt::Delivered
                                   : telegram_detail::tg::DeliveryReceipt::QueuedOffline)
                            : telegram_detail::tg::DeliveryReceipt::Failed;
        (void)st.ctrl.UpdateReceipt(*localMsg, rc);
    }
}

[[nodiscard]] inline bool SyncMailFromLive(DesktopShell& sh, mail_client::MailInboxModel& model,
                                           std::span<std::uint8_t> ckpt) noexcept
{
    auto* ctx = sh.LiveContext();
    if (ctx == nullptr || ctx->mail == nullptr)
    {
        return false;
    }
    SyncCheckpoint(
        ckpt, mail_client::MailInboxModel::kCheckpointMagic,
        [&](std::span<std::uint8_t> b) noexcept { (void)ctx->mail->LoadState(b); },
        [&](std::span<std::uint8_t> b) noexcept { (void)ctx->mail->SaveState(b); },
        [&](std::span<const std::uint8_t> e) noexcept { (void)model.RestoreCheckpoint(e); });
    return true;
}

[[nodiscard]] inline bool SyncMeshFromLive(DesktopShell& sh, MeshLiveBox& box) noexcept
{
    auto* ctx = sh.LiveContext();
    if (ctx == nullptr || ctx->mesh == nullptr)
    {
        return false;
    }
    SyncCheckpoint(
        box.env, mesh_detail::MeshChatController::kCheckpointMagic,
        [&](std::span<std::uint8_t> b) noexcept { (void)ctx->mesh->LoadState(b); },
        [&](std::span<std::uint8_t> b) noexcept { (void)ctx->mesh->SaveState(b, box.scratch); },
        [&](std::span<const std::uint8_t> e) noexcept
        { (void)box.state.mesh.RestoreCheckpoint(e); });
    box.state.ui.feedCount = 0U;
    for (std::size_t i = 0U; i < box.state.mesh.ThreadCount() && i < box.state.ui.feed.size(); ++i)
    {
        if (const auto* th = box.state.mesh.ThreadAt(i); th != nullptr)
        {
            mesh_detail::PushFeed(box.state.ui, th->title.view(),
                                  th->unreadCount > 0U ? "NEW" : "RX", th->lastPreview.view());
        }
    }
    return true;
}

inline void ToggleMeshProtocol(DesktopShell& sh, mesh_detail::MeshChatController& mesh) noexcept
{
    if (auto* ctx = sh.LiveContext(); ctx != nullptr && ctx->mesh != nullptr)
    {
        if (const auto next = ctx->mesh->SwitchProtocol();
            next.has_value() && mesh.ActiveProtocol() != next.value())
        {
            (void)mesh.HotSwitchProtocol();
        }
        return;
    }
    (void)mesh.HotSwitchProtocol();
}

inline void DispatchMeshTx(DesktopShell& sh, MeshLiveBox& box, SV text,
                           std::uint64_t nowMs) noexcept
{
    auto& mesh = box.state.mesh;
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
        if (ctx->mesh->ComposeTransmit(text, wire, nowMs).has_value())
        {
            mesh.MarkActiveRead();
            mesh_detail::PushFeed(ui, "YOU · TX OK", tm, text);
            ui.dutyPermille = std::min<std::uint32_t>(ui.dutyPermille + 1U, 10U);
        }
        else
        {
            const SV hdr =
                (ctx->mesh->OutboxQueuedCount() > prevQ) ? "YOU · Outbox" : "ERR · TX Failed";
            mesh_detail::PushFeed(ui, hdr, tm, text);
        }
        (void)ctx->mesh->SaveState(box.env, box.scratch);
        return;
    }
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

[[nodiscard]] inline bool SyncRssFromLive(DesktopShell& sh, rss_reader::RssFeedStore& store,
                                          std::span<std::uint8_t> ckpt,
                                          std::span<std::uint32_t> feedIds,
                                          std::size_t& feedCount) noexcept
{
    auto* ctx = sh.LiveContext();
    if (ctx == nullptr || ctx->rss == nullptr)
    {
        return false;
    }
    SyncCheckpoint(
        ckpt, rss_reader::RssFeedStore::kCheckpointMagic,
        [&](std::span<std::uint8_t> b) noexcept { (void)ctx->rss->LoadState(b); },
        [&](std::span<std::uint8_t> b) noexcept { (void)ctx->rss->SaveState(b); },
        [&](std::span<const std::uint8_t> e) noexcept { (void)store.RestoreCheckpoint(e); });
    feedCount = 0U;
    std::array<std::uint32_t, rss_reader::RssFeedStore::kMaxArticles> artIds{};
    const std::size_t artN = store.FilterArticles({0U, false, false}, artIds);
    for (std::size_t i = 0U; i < artN && feedCount < feedIds.size(); ++i)
    {
        if (const auto* a = store.FindArticle(artIds[i]);
            a != nullptr && store.FindFeed(a->feedId) != nullptr &&
            std::find(feedIds.begin(), feedIds.begin() + static_cast<std::ptrdiff_t>(feedCount),
                      a->feedId) == (feedIds.begin() + static_cast<std::ptrdiff_t>(feedCount)))
        {
            feedIds[feedCount++] = a->feedId;
        }
    }
    return true;
}

[[nodiscard]] inline bool SyncAiFromLive(DesktopShell& sh, ai_assistant::AiSessionModel& model,
                                         std::span<std::uint8_t> ckpt) noexcept
{
    auto* ctx = sh.LiveContext();
    if (ctx == nullptr || ctx->ai == nullptr)
    {
        return false;
    }
    SyncCheckpoint(
        ckpt, ai_assistant::AiSessionModel::kCheckpointMagic,
        [&](std::span<std::uint8_t> b) noexcept { (void)ctx->ai->LoadState(b); },
        [&](std::span<std::uint8_t> b) noexcept { (void)ctx->ai->SaveState(b); },
        [&](std::span<const std::uint8_t> e) noexcept { (void)model.RestoreCheckpoint(e); });
    model.SetOnline(ctx->bridgeStatus.bridgeConnected);
    return true;
}

[[nodiscard]] inline SV SubmitAiLivePrompt(DesktopShell& sh, ai_assistant::AiSessionModel& model,
                                           std::span<std::uint8_t> ckpt, SV prompt,
                                           std::uint64_t nowMs) noexcept
{
    auto* ctx = sh.LiveContext();
    model.SetOnline(ctx->bridgeStatus.bridgeConnected);
    const auto res = ctx->ai->SubmitPrompt(prompt, nowMs);
    (void)ctx->ai->SaveState(ckpt);
    if (const auto env = ExtractEnvelope(ckpt, ai_assistant::AiSessionModel::kCheckpointMagic);
        !env.empty())
    {
        (void)model.RestoreCheckpoint(env);
    }
    return !res.has_value() ? SV{"Dispatch failed"}
                            : (res->queuedOffline ? SV{"Queued offline"} : SV{"Sent to bridge"});
}

inline void RefreshRssLive(DesktopShell& sh, rss_reader::RssFeedStore& store,
                           std::span<std::uint8_t> ckpt, std::span<std::uint32_t> feedIds,
                           std::size_t& feedCount) noexcept
{
    if (auto* ctx = sh.LiveContext(); ctx != nullptr && ctx->rss != nullptr)
    {
        (void)ctx->rss->RefreshFeed(0U);
        (void)SyncRssFromLive(sh, store, ckpt, feedIds, feedCount);
    }
}

inline void DispatchMailOutbox(DesktopShell& sh, std::span<std::uint8_t> ckpt,
                               std::uint64_t nowMs) noexcept
{
    if (auto* ctx = sh.LiveContext(); ctx != nullptr && ctx->mail != nullptr)
    {
        (void)ctx->mail->SendDraftToOutbox(nowMs), (void)ctx->mail->SaveState(ckpt);
    }
}

[[nodiscard]] inline SV FormatMailDate(const DesktopShell& sh, std::uint64_t tsMs,
                                       std::uint64_t dayMs, std::span<char, 40U> out) noexcept
{
    if (sh.LiveContext() && sh.LiveContext()->mail && sh.LiveClock().synced)
    {
        return FormatClockDateHm(sh.LiveClock(), out);
    }
    std::array<char, 16U> tb{};
    const auto mins = static_cast<std::uint32_t>((tsMs / 60000ULL) % 1440ULL);
    return foundation::BufferWriter{out}
        .write(tsMs >= dayMs ? "Fri, 25 Dec 2026, " : "Thu, 24 Dec 2026, ")
        .write(FormatTime12h(mins, tb))
        .view();
}

} // namespace gbx::apps::desktop_shell::views::live_comms
