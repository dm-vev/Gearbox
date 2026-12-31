/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project | Layer 4 DesktopShell | DesktopShellFeedViews.cpp
 * AI Assist conversation scroll, presets, quick prompts, and feed dispatch.
 */
#include "DesktopShellAppSeeds.hpp"
#include "DesktopShellCommsLive.hpp"
#include "DesktopShellSeeds.hpp"
#include "gbx/Applications/AiAssistant/AiSessionModel.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include <algorithm>
#include <array>
#include <span>
#include <utility>

namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace ai_assistant;
using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using namespace seeds;

struct AiPreset
{
    E72IconId icon;
    SV name;
    bool online;
    AiModelPreset backend;
};

constexpr std::array<AiPreset, 4U> kAiPresets{{
    {E72IconId::Aichat, "Local Quick", false, AiModelPreset::FastLocal},
    {E72IconId::Internet, "Bridge Pro", true, AiModelPreset::BalancedCloud},
    {E72IconId::ControlPanel, "Code Review", true, AiModelPreset::ReasoningCloud},
    {E72IconId::Messaging, "Translate RU–EN", false, AiModelPreset::FastLocal},
}};
constexpr auto& kAiPrompts = app_seeds::kAiPrompts;

constexpr std::size_t kAiCkptBytes =
    foundation::CheckpointHeader::kEncodedBytes + AiSessionModel::kMaxPayloadBytes + 64U;

struct AiViewState
{
    AiSessionModel model{};
    std::array<std::uint8_t, kAiCkptBytes> ckpt{};
    std::uint8_t tabIdx{0U}, presetIdx{1U}, chatScroll{0U};
    std::size_t optCursor{1U}, inputLen{0U};
    bool optionsOpen{false};
    std::uint32_t contextBaseTokens{0U};
    std::array<char, 65U> input{};
    SV notice{};
};

void SubmitAiPrompt(DesktopShell* sh, AiViewState& st, SV prompt, std::uint64_t nowMs) noexcept
{
    if (sh && sh->LiveContext() && sh->LiveContext()->ai)
    {
        st.notice = live_comms::SubmitAiLivePrompt(*sh, st.model, st.ckpt, prompt, nowMs);
        return;
    }
    const bool localOff = !kAiPresets[st.presetIdx].online && !st.model.IsOnline();
    st.model.SetOnline(localOff ? true : st.model.IsOnline());
    const auto res = st.model.SubmitUserPrompt(prompt, nowMs);
    if (res.has_value() && !res.value().queuedOffline &&
        st.model.BeginAssistantStream(nowMs).has_value())
    {
        SV reply{};
        for (const auto& [kw, text] : kAiReplies)
        {
            reply = (reply.empty() && foundation::AsciiText::ContainsIgnoreCase(prompt, kw))
                        ? text
                        : reply;
        }
        reply = reply.empty() ? "Ready. Ask about email, LoRa log, C++ diff, or brief." : reply;
        (void)st.model.AppendStreamChunk(reply, AiSessionModel::EstimateTokens(reply));
        (void)st.model.FinishAssistantStream();
    }
    st.model.SetOnline(localOff ? false : st.model.IsOnline());
    st.notice = (res.has_value() && res.value().queuedOffline) ? "Queued offline" : SV{};
}

void AddAiRow(UiBuilder& b, NodeId p, std::int16_t h, E72IconId ic, bool sel, bool dots, SV title,
              SV right) noexcept
{
    if (const NodeId r = b.AddNode(p, UiNodeKind::ListRow, h, UiSizeMode::Fixed); r != kInvalidNode)
    {
        auto& rn = b.Tree().Node(r);
        rn.icon = ic;
        rn.iconSize = E72IconSize::S24;
        rn.font = E72FontFace::Row17;
        rn.i0 = dots ? 1 : 0;
        rn.i1 = 1;
        rn.flags |= sel ? kFlagSelected : kFlagNone;
        b.SetTexts(r, title, right);
    }
}

void ExecAiOption(DesktopShell& sh, AiViewState& st) noexcept
{
    st.optionsOpen = false;
    st.notice = {};
    if (st.optCursor == 0U || st.optCursor == 3U)
    {
        st.model.ClearSession(), st.contextBaseTokens = 0U, st.tabIdx = 0U;
        st.notice = (st.optCursor == 0U) ? "New chat" : "Context cleared";
        return;
    }
    const auto* last =
        st.model.TurnCount() ? st.model.GetTurnAt(st.model.TurnCount() - 1U) : nullptr;
    (st.optCursor == 1U || st.optCursor == 6U)
        ? static_cast<void>(st.tabIdx = 1U, sh.SetActiveCursor(st.presetIdx))
        : (st.optCursor == 2U
               ? st.model.SetOnline(!st.model.IsOnline())
               : static_cast<void>(st.notice =
                                       (st.optCursor == 4U)
                                           ? SaveAiReplyToNotes(sh, last ? last->text.view() : SV{})
                                           : "Copied"));
}

void InitAiView(DesktopShell& sh, std::uint64_t nowMs) noexcept
{
    auto* st = sh.EmplaceActiveState<AiViewState>();
    (void)st->model.SetModelPreset(AiModelPreset::BalancedCloud);
    if (live_comms::SyncAiFromLive(sh, st->model, st->ckpt))
    {
        return;
    }
    st->model.SetOnline(true);
    SubmitAiPrompt(nullptr, *st, "Can you summarize Alex's email?", nowMs);
    const std::uint32_t used = st->model.UsedTokens();
    st->contextBaseTokens = (412U > used) ? (412U - used) : 0U;
}

void HandleAiInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* st = sh.ActiveStateAs<AiViewState>();
    const bool isOpt = (ev.key == ShellKey::Menu) ||
                       (ev.key == ShellKey::Char && (ev.ascii == 'o' || ev.ascii == 'O'));
    const bool isBack = (ev.key == ShellKey::Back) || (ev.key == ShellKey::Backspace && st &&
                                                       (st->optionsOpen || st->inputLen == 0U));
    if (st == nullptr || (!st->optionsOpen && isBack))
    {
        return isBack ? sh.ReturnHome() : static_cast<void>(0);
    }
    if (st->optionsOpen)
    {
        (isBack || isOpt) ? static_cast<void>(st->optionsOpen = false)
        : (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
            ? static_cast<void>(st->optCursor =
                                    (st->optCursor + ((ev.key == ShellKey::Up) ? 6U : 1U)) % 7U)
            : ((ev.key == ShellKey::Enter) ? ExecAiOption(sh, *st) : static_cast<void>(0));
        return;
    }
    if (isOpt && (ev.key == ShellKey::Menu || st->tabIdx != 0U || st->inputLen == 0U))
    {
        st->optionsOpen = true;
        st->optCursor = 1U;
        return;
    }
    if (ev.key == ShellKey::Left || ev.key == ShellKey::Right || ev.key == ShellKey::Tab)
    {
        st->tabIdx =
            static_cast<std::uint8_t>((st->tabIdx + ((ev.key == ShellKey::Left) ? 2U : 1U)) % 3U);
        sh.SetActiveCursor((st->tabIdx == 1U) ? st->presetIdx : 0U);
        return;
    }
    if (st->tabIdx == 0U && (ev.key == ShellKey::Up || ev.key == ShellKey::Down))
    {
        const std::size_t maxSc = (st->model.TurnCount() > 2U) ? (st->model.TurnCount() - 2U) : 0U;
        st->chatScroll = static_cast<std::uint8_t>(
            (ev.key == ShellKey::Up) ? std::min<std::size_t>(st->chatScroll + 1U, maxSc)
                                     : (st->chatScroll ? (st->chatScroll - 1U) : 0U));
    }
    else if (st->tabIdx == 0U &&
             !EditLineInput(st->input.data(), st->input.size(), st->inputLen, ev) &&
             ev.key == ShellKey::Enter && st->inputLen > 0U)
    {
        SubmitAiPrompt(&sh, *st, {st->input.data(), st->inputLen}, nowMs);
        st->chatScroll = 0U, st->input[0U] = '\0', st->inputLen = 0U;
    }
    else if (st->tabIdx == 1U)
    {
        const std::size_t c = std::min(sh.ActiveCursor(), kAiPresets.size() - 1U);
        (ev.key == ShellKey::Enter)
            ? static_cast<void>(st->presetIdx = static_cast<std::uint8_t>(c),
                                (void)st->model.SetModelPreset(kAiPresets[c].backend),
                                st->model.SetOnline(kAiPresets[c].online))
            : StepCursor(sh, ev.key, kAiPresets.size());
    }
    else if (st->tabIdx == 2U)
    {
        (ev.key == ShellKey::Enter)
            ? static_cast<void>(
                  SubmitAiPrompt(
                      &sh, *st,
                      kAiPrompts[std::min(sh.ActiveCursor(), kAiPrompts.size() - 1U)].second,
                      nowMs),
                  st->tabIdx = 0U, sh.SetActiveCursor(0U))
            : StepCursor(sh, ev.key, kAiPrompts.size());
    }
}

void BuildAiChat(const DesktopShell& sh, const AiViewState& st, UiBuilder& b, NodeId body) noexcept
{
    if (const NodeId strip = b.AddNode(body, UiNodeKind::Panel, 20, UiSizeMode::Fixed);
        strip != kInvalidNode)
    {
        b.Tree().Node(strip).alpha = 96U, b.Tree().Node(strip).padX = 12;
        const bool isLive = (sh.LiveContext() && sh.LiveContext()->ai);
        const auto* ctx = sh.LiveContext();
        std::array<char, 64U> sb{};
        const SV txt =
            foundation::BufferWriter{sb}
                .write(isLive ? ctx->bridgeStatus.endpoint.view() : kAiPresets[st.presetIdx].name)
                .write((isLive ? ctx->bridgeStatus.bridgeConnected : st.model.IsOnline())
                           ? " · Online" : " · Offline")
                .write(st.notice.empty() ? "" : " · ").write(st.notice).view();
        const NodeId lbl = b.AddNode(strip, UiNodeKind::Label, 0, UiSizeMode::Fill);
        auto& ln = b.Tree().Node(lbl);
        ln.font = E72FontFace::Small13, ln.customColor = 0xEF5DU, b.SetTexts(lbl, txt);
    }
    const NodeId feed = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    b.Tree().Node(feed).wMode = UiSizeMode::Fixed, b.Tree().Node(feed).fixedW = 312;
    const std::size_t count = st.model.TurnCount();
    const std::size_t maxSc = (count > 2U) ? (count - 2U) : 0U;
    const std::size_t endIdx = count - std::min<std::size_t>(st.chatScroll, maxSc);
    const std::size_t startIdx = (endIdx > 2U) ? (endIdx - 2U) : 0U;
    if (count == 0U && sh.LiveContext() && sh.LiveContext()->ai)
    {
        const NodeId emp = b.AddNode(feed, UiNodeKind::Label, 40, UiSizeMode::Fixed);
        b.Tree().Node(emp).align = E72TextAlign::Center;
        b.SetTexts(emp, sh.LiveContext()->bridgeStatus.bridgeConnected
                            ? "Ask AI via CompanionBridge" : "Bridge offline · prompts queue");
    }
    for (std::size_t i = startIdx; i < endIdx; ++i)
    {
        const auto* t = st.model.GetTurnAt(i);
        const bool isAi = (t != nullptr && t->role == AiRole::Assistant);
        if (const NodeId c = b.AddNode(feed, UiNodeKind::ChatMessage, isAi ? 68 : 48, UiSizeMode::Fixed);
            c != kInvalidNode && t != nullptr)
        {
            b.Tree().Node(c).flags |= static_cast<std::uint8_t>(kFlagActive | (isAi ? kFlagSelected : kFlagNone));
            std::array<char, 16U> ts{};
            std::array<char, 12U> hm{};
            const SV tm = (sh.LiveContext() && sh.LiveContext()->ai && sh.LiveClock().synced)
                              ? live_comms::FormatClockHm(sh.LiveClock(), hm)
                              : live_comms::FormatTime12h(610U + t->turnId, ts);
            b.SetTexts(c, isAi ? "AI Assist" : "You", tm, t->text.view());
        }
    }
    if (count > 2U)
    {
        AddAppScrollbar(b, body, 66, 118, 2U, count, startIdx);
    }
    AddSymbianInput(b, body, SV{st.input.data(), st.inputLen}, "Ask AI...", !st.optionsOpen);
}

void BuildAiPresets(const DesktopShell& sh, const AiViewState& st, UiBuilder& b,
                    NodeId body) noexcept
{
    const std::size_t cur = std::min(sh.ActiveCursor(), kAiPresets.size() - 1U);
    for (std::size_t i = 0U; i < kAiPresets.size(); ++i)
        AddAiRow(b, body, 31, kAiPresets[i].icon, i == cur, false, kAiPresets[i].name,
                 ((i == st.presetIdx) ? st.model.IsOnline() : kAiPresets[i].online) ? "Online" : "Offline");
    const std::uint32_t cap = st.model.GetTokenBudget(),
                        used = std::min(st.contextBaseTokens + st.model.UsedTokens(), cap);
    std::array<char, 32U> tb{};
    const SV tok = foundation::BufferWriter{tb}.write("Tokens: ").write_u64(used).write(" / ").write_u64(cap).view();
    if (const NodeId pb = b.AddNode(body, UiNodeKind::ProgressBar, 46, UiSizeMode::Fixed);
        pb != kInvalidNode)
    {
        auto& pn = b.Tree().Node(pb);
        pn.flags |= static_cast<std::uint8_t>(kFlagExpanded | kFlagActive);
        pn.i0 = static_cast<std::int32_t>(used), pn.i1 = static_cast<std::int32_t>(cap);
        b.SetTexts(pb, "Context Window", tok);
    }
}

void BuildAiPrompts(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const std::size_t cur = std::min(sh.ActiveCursor(), kAiPrompts.size() - 1U);
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    b.Tree().Node(list).wMode = UiSizeMode::Fixed, b.Tree().Node(list).fixedW = 310;
    for (std::size_t i = 0U; i < kAiPrompts.size(); ++i)
    {
        AddAiRow(b, list, 28, kAiPrompts[i].first, i == cur, i > 0U, kAiPrompts[i].second, {});
    }
    AddAppScrollbar(b, body, 47, 168, kAiPrompts.size(), kAiPrompts.size(), 0U);
}
} // namespace
void BuildAiNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = sh.ActiveStateAs<AiViewState>();
    if (!st)
    {
        return;
    }
    AddTabStrip(b, body, {"Chat", "Presets", "Prompts"}, st->tabIdx, false);
    st->tabIdx == 1U
        ? BuildAiPresets(sh, *st, b, body)
        : (st->tabIdx == 2U ? BuildAiPrompts(sh, b, body) : BuildAiChat(sh, *st, b, body));
    if (st->optionsOpen)
    {
        auto opts = kAiOpts;
        opts[2U] = st->model.IsOnline() ? "Go offline" : "Go online";
        AddPopupOverlay(b, body, opts, st->optCursor, 4, 170);
    }
}

void InitFeedView(DesktopShell& sh, ActiveAppId a, std::uint64_t ms) noexcept
{
    a == ActiveAppId::MailClient             ? InitMailView(sh, ms)
    : a == ActiveAppId::RssReader            ? InitRssAiView(sh, a, ms)
    : a == ActiveAppId::AiAssistant          ? InitAiView(sh, ms)
    : a == ActiveAppId::TelegramCommunicator ? InitTelegramView(sh, ms)
    : a == ActiveAppId::MeshCommunicator     ? InitMeshView(sh, ms)
                                             : static_cast<void>(0);
}
void HandleFeedInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t ms) noexcept
{
    const ActiveAppId a = sh.CurrentApp();
    a == ActiveAppId::MailClient             ? HandleMailInput(sh, ev, ms)
    : a == ActiveAppId::RssReader            ? HandleRssAiInput(sh, ev, ms)
    : a == ActiveAppId::AiAssistant          ? HandleAiInput(sh, ev, ms)
    : a == ActiveAppId::TelegramCommunicator ? HandleTelegramInput(sh, ev, ms)
    : a == ActiveAppId::MeshCommunicator     ? HandleMeshInput(sh, ev, ms)
    : ev.key == ShellKey::Back               ? sh.ReturnHome()
                                             : static_cast<void>(0);
}
void BuildFeedViewNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const ActiveAppId a = sh.CurrentApp();
    a == ActiveAppId::MailClient             ? BuildMailNodes(sh, b, body)
    : a == ActiveAppId::RssReader            ? BuildRssNodes(sh, b, body)
    : a == ActiveAppId::AiAssistant          ? BuildAiNodes(sh, b, body)
    : a == ActiveAppId::TelegramCommunicator ? BuildTelegramNodes(sh, b, body)
    : a == ActiveAppId::MeshCommunicator     ? BuildMeshNodes(sh, b, body)
                                             : static_cast<void>(0);
}

} // namespace gbx::apps::desktop_shell::views
