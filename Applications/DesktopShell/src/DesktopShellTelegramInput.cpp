/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellTelegramInput.cpp
 *
 * Input handling, thread scrolling, dialog list navigation, search filtering,
 * and Options menu actions for DesktopShell's Telegram messenger view.
 */

#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "DesktopShellCommsLive.hpp"
#include "DesktopShellTelegramState.hpp"

namespace gbx::apps::desktop_shell::views::live_comms
{

std::span<const std::uint8_t> ExtractEnvelope(std::span<const std::uint8_t> buf,
                                              std::uint32_t expectedMagic) noexcept
{
    foundation::BinaryReader r{buf};
    const auto mg = r.ReadU32();
    const auto ver = r.ReadU32();
    const auto len = r.ReadU32();
    const std::size_t tot = (mg && ver && len && *mg == expectedMagic)
                                ? (foundation::CheckpointHeader::kEncodedBytes + *len)
                                : (buf.size() + 1U);
    return (tot <= buf.size()) ? buf.subspan(0U, tot) : std::span<const std::uint8_t>{};
}

SV FormatClockHm(const LiveWallClockSnapshot& clk, std::span<char, 12U> out) noexcept
{
    const std::uint64_t h = clk.hour % 24U;
    const std::uint64_t m = clk.minute % 60U;
    return foundation::BufferWriter{out}
        .write_u64(h)
        .write(m < 10U ? ":0" : ":")
        .write_u64(m)
        .view();
}

SV FormatClockDateHm(const LiveWallClockSnapshot& clk, std::span<char, 40U> out) noexcept
{
    const std::uint64_t h = clk.hour % 24U;
    const std::uint64_t m = clk.minute % 60U;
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

SV FormatTime12h(std::uint32_t mins, std::span<char, 16U> out) noexcept
{
    const std::uint32_t h = (mins / 60U) % 24U;
    const std::uint32_t m = mins % 60U;
    return foundation::BufferWriter{out}
        .write_u64((h % 12U) ? (h % 12U) : 12U)
        .write(m < 10U ? ":0" : ":")
        .write_u64(m)
        .write(h >= 12U ? " pm" : " am")
        .view();
}

SV FormatMailDate(const DesktopShell& sh, std::uint64_t tsMs, std::uint64_t dayMs,
                  std::span<char, 40U> out) noexcept
{
    if (sh.LiveContext() && sh.LiveContext()->mail)
    {
        return sh.LiveClock().synced ? FormatClockDateHm(sh.LiveClock(), out) : SV{"Unsynced"};
    }
    std::array<char, 16U> tb{};
    const auto mins = static_cast<std::uint32_t>((tsMs / 60000ULL) % 1440ULL);
    return foundation::BufferWriter{out}
        .write(tsMs >= dayMs ? "Fri, 25 Dec 2026, " : "Thu, 24 Dec 2026, ")
        .write(FormatTime12h(mins, tb))
        .view();
}

void StepMeshNodeCursor(DesktopShell& sh, ShellKey k) noexcept
{
    if (auto* ctx = sh.LiveContext();
        ctx != nullptr && ctx->mesh != nullptr && (k == ShellKey::Up || k == ShellKey::Down))
    {
        ctx->mesh->ScrollNodeCursor(k == ShellKey::Up ? -1 : 1);
    }
}

void UnsubscribeRssSlot(rss_reader::RssFeedStore& store, std::span<std::uint32_t> feedIds,
                        std::span<std::uint8_t> extra, std::size_t& feedCount,
                        std::size_t cur) noexcept
{
    (void)store.UnsubscribeFeed(feedIds[cur]);
    for (std::size_t i = cur + 1U; i < feedCount; ++i)
    {
        feedIds[i - 1U] = feedIds[i];
        extra[i - 1U] = extra[i];
    }
    extra[--feedCount] = 0U;
}

} // namespace gbx::apps::desktop_shell::views::live_comms

namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace telegram_detail;
using SV = std::string_view;

using live_comms::DispatchTelegramOutgoing;

void OpenThread(DesktopShell& sh, TelegramViewState& st, std::int64_t id) noexcept
{
    if (st.ctrl.SelectDialog(id).is_ok())
    {
        st.inThread = true;
        st.searchMode = false;
        st.optionsOpen = false;
        st.threadScroll = 0U;
        st.inputLen = 0U;
        st.input[0U] = '\0';
        sh.SetActiveCursor(0U);
    }
}

void ExecTelegramOption(DesktopShell& sh, TelegramViewState& st) noexcept
{
    const std::size_t p = st.optionsCursor;
    st.optionsOpen = false;
    std::array<const tg::TelegramDialog*, tg::TelegramChatController::kMaxDialogs> dlgs{};
    const std::size_t n = CollectDialogs(st.ctrl, dlgs);
    const std::int64_t tid = st.inThread
                                 ? st.ctrl.ActiveDialogId()
                                 : (n ? dlgs[std::min(sh.ActiveCursor(), n - 1U)]->dialogId : 101);
    const auto* d = st.ctrl.FindDialog(tid);
    if (p == 0U)
    {
        if (!st.inThread)
        {
            OpenThread(sh, st, tid);
        }
        else if (st.inputLen == 0U)
        {
            static constexpr SV kPrefix{"@reply "};
            std::copy_n(kPrefix.data(), kPrefix.size(), st.input.data());
            st.inputLen = kPrefix.size();
            st.input[st.inputLen] = '\0';
        }
        return;
    }
    if (p == 1U)
    {
        st.qrMode = true;
        st.inThread = false;
        st.searchMode = false;
        if (auto* ctx = sh.LiveContext();
            ctx != nullptr && ctx->bridgeStatus.bridgeConnected &&
            ctx->telegramAuthAction != nullptr)
        {
            (void)ctx->telegramAuthAction(ctx->hostCtx, 1U, {});
        }
        sh.SetActiveCursor(0U);
        return;
    }
    if ((p == 2U || p == 3U) && st.inThread)
    {
        DispatchTelegramOutgoing(sh, st, tid,
                                 p == 2U ? "[Voice note 0:04]" : "[SD: relay_log.txt]");
        st.threadScroll = 0U;
    }
    else if ((p == 4U || p == 5U) && d != nullptr)
    {
        if (p == 4U)
        {
            (void)st.ctrl.SetDialogMuted(tid, !d->muted);
        }
        else
        {
            (void)st.ctrl.SetDialogPinned(tid, !d->pinned);
        }
    }
    else if (p == 6U)
    {
        (void)st.ctrl.ClearDraft(tid);
        st.inThread = false;
    }
}

void HandleSearchOrList(DesktopShell& sh, TelegramViewState& st, const ShellInputEvent& ev) noexcept
{
    const auto k = ev.key;
    if (st.searchMode)
    {
        if (k == ShellKey::Left || k == ShellKey::Right || k == ShellKey::Tab)
        {
            st.searchTab = static_cast<std::uint8_t>((st.searchTab + 1U) % 2U);
            return;
        }
        if (EditLineInput(st.searchQuery.data(), st.searchQuery.size(), st.searchLen, ev))
        {
            sh.SetActiveCursor(0U);
            return;
        }
        std::array<tg::SearchMatch, tg::TelegramChatController::kMaxMessages> hits{};
        const SV q{st.searchQuery.data(), st.searchLen};
        const std::size_t n = st.ctrl.SearchLocal(q.empty() ? "relay" : q, hits);
        if (k == ShellKey::Enter && n > 0U)
        {
            OpenThread(sh, st, hits[std::min(sh.ActiveCursor(), n - 1U)].dialogId);
        }
        else
        {
            StepCursor(sh, k, n);
        }
        return;
    }
    if (k == ShellKey::Left || k == ShellKey::Right || k == ShellKey::Tab)
    {
        st.tab = static_cast<std::uint8_t>((st.tab + (k == ShellKey::Left ? 2U : 1U)) % 3U);
        (void)st.ctrl.SelectFolder(st.tab == 1U ? 1U : (st.tab == 2U ? 2U : 0U));
        sh.SetActiveCursor(0U);
        return;
    }
    if (k == ShellKey::Char && (ev.ascii == '/' || (ev.ascii | 32) == 's'))
    {
        st.searchMode = true;
        sh.SetActiveCursor(0U);
        return;
    }
    std::array<const tg::TelegramDialog*, tg::TelegramChatController::kMaxDialogs> dlgs{};
    const std::size_t n = CollectDialogs(st.ctrl, dlgs);
    const std::size_t cur = n ? std::min(sh.ActiveCursor(), n - 1U) : 0U;
    if (k == ShellKey::Enter && n > 0U)
    {
        OpenThread(sh, st, dlgs[cur]->dialogId);
    }
    else if (k == ShellKey::Char && n > 0U && (ev.ascii | 32) == 'm')
    {
        (void)st.ctrl.SetDialogMuted(dlgs[cur]->dialogId, !dlgs[cur]->muted);
    }
    else
    {
        StepCursor(sh, k, n);
        if (auto* ctx = sh.LiveContext(); ctx != nullptr && ctx->telegram != nullptr &&
                                          (k == ShellKey::Up || k == ShellKey::Down))
        {
            ctx->telegram->ScrollDialogs(k == ShellKey::Up ? -1 : 1);
        }
    }
}

} // namespace

void HandleTelegramInput(DesktopShell& sh, const ShellInputEvent& ev,
                         std::uint64_t nowMs) noexcept
{
    auto* box = sh.ActiveStateAs<live_comms::TelegramLiveBox>();
    if (box == nullptr)
    {
        return;
    }
    auto* st = &box->state;
    if (st->qrMode)
    {
        if (auto* ctx = sh.LiveContext();
            ctx != nullptr && ctx->telegramAuth.state == TelegramAuthState::Authorized)
        {
            st->qrMode = false;
        }
        else if (HandleTelegramQrInput(sh, *st, ev, nowMs))
        {
            return;
        }
    }
    const auto k = ev.key;
    if (st->optionsOpen)
    {
        if (k == ShellKey::Back || k == ShellKey::Backspace || k == ShellKey::Menu)
            st->optionsOpen = false;
        else if (k == ShellKey::Enter)
            ExecTelegramOption(sh, *st);
        else if (k == ShellKey::Up || k == ShellKey::Down)
            st->optionsCursor = (st->optionsCursor + (k == ShellKey::Up ? 6U : 1U)) % 7U;
        return;
    }
    if (k == ShellKey::Menu ||
        (!st->inThread && !st->searchMode && k == ShellKey::Char && (ev.ascii | 32) == 'o'))
        return st->optionsOpen = true, st->optionsCursor = 0U, void();
    if (k == ShellKey::Back || (k == ShellKey::Backspace && !st->inThread && !st->searchMode))
    {
        st->inThread ? (st->inThread = false, void())
                     : (st->searchMode ? (st->searchMode = false, void()) : sh.ReturnHome());
        return sh.SetActiveCursor(0U);
    }
    if (st->inThread)
    {
        if (k == ShellKey::Up || k == ShellKey::Down)
        {
            std::array<const tg::TelegramMessage*, tg::TelegramChatController::kMaxMessages> msgs{};
            const std::size_t total =
                CollectThreadMessages(st->ctrl, st->ctrl.ActiveDialogId(), msgs);
            const std::size_t maxSc = (total > kPageRows) ? (total - kPageRows) : 0U;
            st->threadScroll = (k == ShellKey::Up)
                                   ? std::min(st->threadScroll + 1U, maxSc)
                                   : ((st->threadScroll > 0U) ? (st->threadScroll - 1U) : 0U);
            if (auto* ctx = sh.LiveContext(); ctx != nullptr && ctx->telegram != nullptr)
            {
                ctx->telegram->ScrollMessages(k == ShellKey::Up ? -1 : 1);
            }
        }
        else if (!EditLineInput(st->input.data(), st->input.size(), st->inputLen, ev) &&
                 k == ShellKey::Enter && st->inputLen > 0U)
        {
            DispatchTelegramOutgoing(sh, *st, st->ctrl.ActiveDialogId(),
                                     {st->input.data(), st->inputLen});
            st->threadScroll = 0U;
            st->inputLen = 0U;
            st->input[0U] = '\0';
        }
        return;
    }
    HandleSearchOrList(sh, *st, ev);
}

} // namespace gbx::apps::desktop_shell::views
