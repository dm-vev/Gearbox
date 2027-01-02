// Gearbox6 OS — live assistant session, options and local simulator fallback.
#pragma once
#include "DesktopShellAiNotes.hpp"
#include "DesktopShellAppSeeds.hpp"
#include "DesktopShellSeeds.hpp"
namespace gbx::apps::desktop_shell::views::ai_detail
{
using namespace ai_assistant;
using namespace api::graphics::e72;
using namespace seeds;
using SV = std::string_view;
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
    AiSessionModel local{};
    AiSessionModel* live{};
    live_comms::AiNotes notes{};
    AiSessionModel& Model() noexcept { return live ? *live : local; }
    const AiSessionModel& Model() const noexcept { return live ? *live : local; }
    void Persist(DesktopShell& sh) noexcept
    {
        if (live && !live_comms::Persist(sh, *sh.LiveContext()->ai, ckpt))
        {
            notice = "Cache write failed";
        }
    }
    std::array<std::uint8_t, kAiCkptBytes> ckpt{};
    std::uint8_t tabIdx{0U}, presetIdx{1U}, chatScroll{0U};
    std::size_t optCursor{1U}, inputLen{0U};
    bool optionsOpen{false};
    std::uint32_t contextBaseTokens{0U};
    std::array<char, 160U> input{};
    SV notice{};
};

inline void SubmitAiPrompt(DesktopShell* sh, AiViewState& st, SV prompt,
                           std::uint64_t nowMs) noexcept
{
    if (sh && sh->LiveContext() && sh->LiveContext()->ai)
    {
        st.notice = live_comms::SubmitAiLivePrompt(*sh, st.ckpt, prompt, nowMs);
        return;
    }
    if (sh && sh->LiveContext())
        return;
    const bool localOff = !kAiPresets[st.presetIdx].online && !st.Model().IsOnline();
    st.Model().SetOnline(localOff ? true : st.Model().IsOnline());
    const auto res = st.Model().SubmitUserPrompt(prompt, nowMs);
    if (res.has_value() && !res.value().queuedOffline &&
        st.Model().BeginAssistantStream(nowMs).has_value())
    {
        SV reply{};
        for (const auto& [kw, text] : kAiReplies)
        {
            reply = (reply.empty() && foundation::AsciiText::ContainsIgnoreCase(prompt, kw))
                        ? text
                        : reply;
        }
        reply = reply.empty() ? "Ready. Ask about email, LoRa log, C++ diff, or brief." : reply;
        (void)st.Model().AppendStreamChunk(reply, AiSessionModel::EstimateTokens(reply));
        (void)st.Model().FinishAssistantStream();
    }
    st.Model().SetOnline(localOff ? false : st.Model().IsOnline());
    st.notice = (res.has_value() && res.value().queuedOffline) ? "Queued offline" : SV{};
}

inline void ExecAiOption(DesktopShell& sh, AiViewState& st) noexcept
{
    st.optionsOpen = false;
    st.notice = {};
    if (!st.live && st.optCursor == 5U)
    {
        st.tabIdx = 2U;
        return sh.SetActiveCursor(0);
    }
    if (st.optCursor == 4U || st.optCursor == 2U)
        st.tabIdx = 0;
    if (st.optCursor == 0U || st.optCursor == 3U)
    {
        if (st.live && (st.Model().IsStreaming() || st.Model().QueuedPromptCount() ||
                        st.live->AwaitingReply()))
        {
            st.notice = "Reply pending";
            return;
        }
        st.chatScroll = 0;
        st.Model().ClearSession();
        st.contextBaseTokens = 0U;
        st.tabIdx = 0U;
        st.notice = (st.optCursor == 0U) ? "New chat" : "Context cleared";
        st.Persist(sh);
        return;
    }
    if (st.live && st.optCursor == 5)
    {
        const auto count = st.Model().TurnCount();
        const auto* turn = count ? st.Model().GetTurnAt(count - 1) : nullptr;
        if (!turn || turn->role != AiRole::Assistant || turn->state != AiTurnState::Complete)
            st.notice = "No completed reply";
        else if (turn->text.size() >= st.input.size())
            st.notice = "Reply too long";
        else
            st.inputLen = foundation::BufferWriter{st.input}.write(turn->text.view()).size();
        st.tabIdx = 0;
        return;
    }
    (st.optCursor == 1U || st.optCursor == 6U)
        ? static_cast<void>(st.tabIdx = 1U, sh.SetActiveCursor(st.presetIdx))
        : ((st.optCursor == 2U)
               ? (st.live
                      ? static_cast<void>(st.notice = sh.LiveContext()->bridgeStatus.bridgeConnected
                                                          ? "Connected"
                                                          : "Disconnected")
                      : st.Model().SetOnline(!st.Model().IsOnline()))
               : static_cast<void>(st.notice = (st.optCursor == 4U) ? st.notes.Save(sh, st.Model())
                                                                    : "Copy unavailable"));
}

inline void InitAiView(DesktopShell& sh, std::uint64_t nowMs) noexcept
{
    auto* st = sh.EmplaceActiveState<AiViewState>();
    (void)st->Model().SetModelPreset(AiModelPreset::BalancedCloud);
    if (auto* ctx = sh.LiveContext(); ctx && ctx->ai)
    {
        st->live = &ctx->ai->Model();
        st->presetIdx = static_cast<std::uint8_t>(st->live->GetModelPreset());
        st->live->SetOnline(ctx->bridgeStatus.bridgeConnected);
        return;
    }
    if (sh.LiveContext())
        return;
    st->Model().SetOnline(true);
    SubmitAiPrompt(nullptr, *st, "Can you summarize Alex's email?", nowMs);
    const std::uint32_t used = st->Model().UsedTokens();
    st->contextBaseTokens = (412U > used) ? (412U - used) : 0U;
}

} // namespace gbx::apps::desktop_shell::views::ai_detail
