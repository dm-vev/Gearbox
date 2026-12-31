/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellLiveSync.cpp
 *
 * Live-context synchronization helpers shared across DesktopShell views:
 * background comms dirty tracking, AI turn persistence to PocketPim Notes,
 * real `/flash`+`/sd` usage and file preview readers, and live PSRAM stats.
 */

#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/FileManager/FileBrowserLiveVfs.hpp"
#include "gbx/Applications/PocketPim/PimNotebookModel.hpp"
#include "gbx/Applications/PocketPim/PimStorageSync.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace api::user_interface::tree;

} // namespace

void RefreshOpenFeedFromLive(DesktopShell& shell) noexcept
{
    InitFeedView(shell, shell.CurrentApp(), shell.LastNowMs());
}

void TickCoreView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    static std::uint32_t s_lastCommsVer = 0U;
    static std::uint32_t s_lastAuthVer = 0U;
    static std::uint64_t s_lastQrPollMs = 0ULL;
    static bool s_lastWifi = false;
    static bool s_lastBridge = false;
    auto* ctx = shell.LiveContext();
    if (ctx == nullptr)
    {
        return;
    }
    if (shell.CurrentApp() == ActiveAppId::TelegramCommunicator &&
        ctx->bridgeStatus.bridgeConnected &&
        ctx->telegramAuth.state == TelegramAuthState::QrPending &&
        ctx->telegramAuthAction != nullptr && (nowMs - s_lastQrPollMs) >= 2500ULL)
    {
        s_lastQrPollMs = nowMs;
        (void)ctx->telegramAuthAction(ctx->hostCtx, 2U, {});
    }
    const auto& bs = ctx->bridgeStatus;
    const auto authVer = ctx->telegramAuth.authVersion;
    if (bs.commsVersion == s_lastCommsVer && authVer == s_lastAuthVer &&
        bs.wifiConnected == s_lastWifi && bs.bridgeConnected == s_lastBridge)
    {
        return;
    }
    const bool commsChanged = (bs.commsVersion != s_lastCommsVer);
    s_lastCommsVer = bs.commsVersion;
    s_lastAuthVer = authVer;
    s_lastWifi = bs.wifiConnected;
    s_lastBridge = bs.bridgeConnected;
    shell.MarkDirty();
    if (commsChanged && (shell.CurrentApp() == ActiveAppId::TelegramCommunicator ||
                         shell.CurrentApp() == ActiveAppId::MailClient ||
                         shell.CurrentApp() == ActiveAppId::MeshCommunicator ||
                         shell.CurrentApp() == ActiveAppId::RssReader ||
                         shell.CurrentApp() == ActiveAppId::AiAssistant))
    {
        RefreshOpenFeedFromLive(shell);
    }
}

std::string_view SaveAiReplyToNotes(DesktopShell& shell, std::string_view replyText) noexcept
{
    auto* ctx = shell.LiveContext();
    if (ctx == nullptr || ctx->pimPort == nullptr || replyText.empty())
    {
        return (ctx != nullptr && ctx->pimPort != nullptr) ? "Nothing to save" : "No PIM storage";
    }
    pocket_pim::PimNotebookModel pim{};
    std::array<char, 2048U> io{};
    (void)pocket_pim::PimStorageSync::LoadAll(pim, *ctx->pimPort, io);
    const bool ok = pim.AddNote("AI Reply", replyText, 1U).has_value() &&
                    pocket_pim::PimStorageSync::SaveAll(pim, *ctx->pimPort, io).is_ok();
    return ok ? "Saved to Notes" : "Save failed";
}

void FormatLiveDriveStats(const DesktopShellLiveContext* ctx, std::size_t driveIdx,
                          std::string_view& outUsage, std::int32_t& outUsed,
                          std::int32_t& outTotal) noexcept
{
    if (ctx == nullptr || driveIdx >= 2U)
    {
        return;
    }
    const auto& ss = ctx->sysStats;
    const bool mnt = (driveIdx == 0U) ? ss.flashMounted : ss.sdMounted;
    const std::uint32_t totKb = (driveIdx == 0U) ? ss.flashTotalKb : ss.sdTotalKb;
    const std::uint32_t freeKb = (driveIdx == 0U) ? ss.flashFreeKb : ss.sdFreeKb;
    if (!mnt)
    {
        outUsage = "Not mounted";
        outUsed = 0;
        outTotal = 1;
        return;
    }
    if (totKb > 0U)
    {
        auto& sc = SharedScratch();
        std::array<char, 28U> ub{};
        const std::uint32_t uKb = (totKb >= freeKb) ? (totKb - freeKb) : 0U;
        (void)sc.labels[driveIdx].assign(foundation::BufferWriter{ub}
                                             .write_u64(uKb)
                                             .write(" / ")
                                             .write_u64(totKb)
                                             .write(" KB")
                                             .view());
        outUsage = sc.labels[driveIdx].view();
        outUsed = static_cast<std::int32_t>(uKb);
        outTotal = static_cast<std::int32_t>(totKb);
    }
}

void BuildLiveFilePreviewNodes(const file_manager::FileBrowserLiveVfs& vfs, bool isDir,
                               UiBuilder& b, NodeId paper) noexcept
{
    auto addLine = [&](std::string_view text) noexcept
    {
        const NodeId ln = b.AddNode(paper, UiNodeKind::Label, 18, UiSizeMode::Fixed);
        b.Tree().Node(ln).font = api::graphics::e72::E72FontFace::Mono14;
        b.Tree().Node(ln).flags |= kFlagDarkBg;
        b.SetTexts(ln, text);
    };
    if (isDir)
    {
        addLine("(directory)");
        return;
    }
    std::array<std::uint8_t, 128U> raw{};
    const auto n = vfs.ReadSelectedFile(raw);
    const std::size_t take = n.has_value() ? std::min<std::size_t>(n.value(), 114U) : 0U;
    if (take == 0U)
    {
        addLine(n.has_value() ? "(empty file)" : "(unreadable)");
        return;
    }
    auto& sc = SharedScratch();
    for (std::size_t off = 0U, row = 0U; off < take && row < 3U; off += 38U, ++row)
    {
        std::array<char, 40U> txt{};
        std::size_t len = 0U;
        for (; len < 38U && (off + len) < take; ++len)
        {
            const char c = static_cast<char>(raw[off + len]);
            txt[len] = (c >= 32 && c < 127) ? c : '.';
        }
        (void)sc.labels[row].assign(std::string_view{txt.data(), len});
        addLine(sc.labels[row].view());
    }
}

void BuildLivePsramBar(const DesktopShellLiveContext* ctx, UiBuilder& b, NodeId panel) noexcept
{
    const NodeId psram = b.AddNode(panel, UiNodeKind::ProgressBar, 42, UiSizeMode::Fixed);
    if (psram == kInvalidNode)
    {
        return;
    }
    auto& prn = b.Tree().Node(psram);
    prn.flags |= kFlagExpanded;
    if (ctx != nullptr && ctx->sysStats.psramTotalKb > 0U)
    {
        const std::uint32_t tot = ctx->sysStats.psramTotalKb;
        const std::uint32_t used =
            (tot >= ctx->sysStats.psramFreeKb) ? (tot - ctx->sysStats.psramFreeKb) : 0U;
        prn.i0 = static_cast<std::int32_t>(used / 64U);
        prn.i1 = static_cast<std::int32_t>(std::max<std::uint32_t>(tot / 64U, 1U));
        auto& sc = SharedScratch();
        std::array<char, 40U> buf{};
        (void)sc.labels[3].assign(foundation::BufferWriter{buf}
                                      .write_u64(used)
                                      .write(" / ")
                                      .write_u64(tot)
                                      .write(" KB")
                                      .view());
        b.SetTexts(psram, "World1 PSRAM", sc.labels[3].view());
        return;
    }
    prn.i0 = 18;
    prn.i1 = 80;
    b.SetTexts(psram, "World1 PSRAM", "1.8 / 8.0 MB");
}

void BuildLiveSramBar(const DesktopShellLiveContext* ctx, UiBuilder& b, NodeId panel) noexcept
{
    const NodeId sram = b.AddNode(panel, UiNodeKind::ProgressBar, 42, UiSizeMode::Fixed);
    if (sram == kInvalidNode)
    {
        return;
    }
    auto& sn = b.Tree().Node(sram);
    sn.flags |= static_cast<std::uint8_t>(kFlagExpanded | kFlagAccent);
    if (ctx != nullptr && ctx->sysStats.sramTotalKb > 0U)
    {
        sn.i0 = static_cast<std::int32_t>(ctx->sysStats.sramUsedKb);
        sn.i1 = static_cast<std::int32_t>(ctx->sysStats.sramTotalKb);
        auto& sc = SharedScratch();
        std::array<char, 40U> buf{};
        (void)sc.labels[4].assign(foundation::BufferWriter{buf}
                                      .write_u64(ctx->sysStats.sramUsedKb)
                                      .write(" / ")
                                      .write_u64(ctx->sysStats.sramTotalKb)
                                      .write(" KB")
                                      .view());
        b.SetTexts(sram, "World0 SRAM", sc.labels[4].view());
        return;
    }
    sn.i0 = 242;
    sn.i1 = 256;
    b.SetTexts(sram, "World0 SRAM", "242 / 256 KB");
}

void BuildLiveBootFields(const DesktopShellLiveContext* ctx, UiBuilder& b, NodeId body) noexcept
{
    auto& sc = SharedScratch();
    std::string_view slotVal = "Slot A (verified)";
    std::string_view rbVal = "14";
    std::string_view lockVal = "Unlocked (dev)";
    if (ctx != nullptr)
    {
        const auto& ss = ctx->sysStats;
        slotVal = (ss.activeSlot == 0U) ? (ss.bootVerified ? "Slot A (verified)" : "Slot A")
                                        : (ss.bootVerified ? "Slot B (verified)" : "Slot B");
        std::array<char, 16U> rbBuf{};
        (void)sc.labels[5].assign(foundation::BufferWriter{rbBuf}.write_u64(ss.rollbackIndex).view());
        rbVal = sc.labels[5].view();
        lockVal = ss.bootLocked ? "Locked (prod)" : "Unlocked (dev)";
    }
    const std::array<std::pair<std::string_view, std::string_view>, 4U> fields{{
        {"Active slot", slotVal},
        {"Rollback index", rbVal},
        {"Bootloader", lockVal},
        {"Kernel ABI", "v1.0 C2x"},
    }};
    for (const auto& [label, val] : fields)
    {
        b.SetTexts(b.AddNode(body, UiNodeKind::SettingRow, 26, UiSizeMode::Fixed), label, val);
    }
}

} // namespace gbx::apps::desktop_shell::views
