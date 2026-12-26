#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <utility>

#include "gbx/Applications/AiAssistant/AiSessionModel.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace ai_assistant;
using namespace api::graphics::e72;
using namespace api::user_interface::tree;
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
constexpr std::array<std::pair<E72IconId, SV>, 6U> kAiPrompts{{
    {E72IconId::Messaging, "Summarize email"},
    {E72IconId::Notes, "Draft reply"},
    {E72IconId::Mesh, "Explain LoRa log"},
    {E72IconId::Internet, "Translate message"},
    {E72IconId::ControlPanel, "Check C++ diff"},
    {E72IconId::Clock, "Morning brief"},
}};
constexpr std::array<std::pair<SV, SV>, 8U> kAiReplies{{
    {"alex", "Meet at the north gate at 8:30 am. Bring a radio and spare batteries."},
    {"summarize", "Meet at the north gate at 8:30 am. Bring a radio and spare batteries."},
    {"draft", "Copy that, I will be at the north gate at 8:30 am with spare cells."},
    {"lora", "EU868 Ch0: 3 nodes active, avg RSSI -72 dBm, 0 packet drops."},
    {"mesh", "EU868 Ch0: 3 nodes active, avg RSSI -72 dBm, 0 packet drops."},
    {"translate", "RU->EN: Ready for field relay check at 08:30."},
    {"diff", "C++20 diff clean: zero heap, -fno-exceptions, static pools OK."},
    {"brief", "Morning brief: 2 unread emails, 18 RSS items, battery 82%."},
}};
constexpr std::array<SV, 7U> kAiOpts{"New chat",      "Switch model ▸", "Go offline",
                                     "Clear context", "Save as Note",   "Copy reply",
                                     "Token stats"};

struct AiViewState
{
    AiSessionModel model{};
    std::uint8_t tabIdx{0U}, presetIdx{1U};
    std::size_t optCursor{1U}, inputLen{0U};
    bool optionsOpen{false};
    std::uint32_t contextBaseTokens{0U};
    std::array<char, 65U> input{};
    SV notice{};
};

void SubmitAiPrompt(AiViewState& st, SV prompt, std::uint64_t nowMs) noexcept
{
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
        st.model.ClearSession();
        st.contextBaseTokens = 0U;
        st.tabIdx = 0U;
        st.notice = (st.optCursor == 0U) ? "New chat" : "Context cleared";
        return;
    }
    (st.optCursor == 1U || st.optCursor == 6U)
        ? static_cast<void>(st.tabIdx = 1U, sh.SetActiveCursor(st.presetIdx))
        : ((st.optCursor == 2U)
               ? st.model.SetOnline(!st.model.IsOnline())
               : static_cast<void>(st.notice =
                                       (st.optCursor == 4U) ? "Saved as Note" : "Reply copied"));
}

void InitAiView(DesktopShell& sh, std::uint64_t nowMs) noexcept
{
    auto* st = sh.EmplaceActiveState<AiViewState>();
    (void)st->model.SetModelPreset(AiModelPreset::BalancedCloud);
    st->model.SetOnline(true);
    SubmitAiPrompt(*st, "Can you summarize Alex's email?", nowMs);
    const std::uint32_t used = st->model.UsedTokens();
    st->contextBaseTokens = (412U > used) ? (412U - used) : 0U;
}

void HandleAiInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* st = sh.ActiveStateAs<AiViewState>();
    const bool isOpt = (ev.key == ShellKey::Menu) ||
                       (ev.key == ShellKey::Char && (ev.ascii == 'o' || ev.ascii == 'O'));
    if (st == nullptr || (!st->optionsOpen && ev.key == ShellKey::Back))
    {
        (ev.key == ShellKey::Back) ? sh.ReturnHome() : static_cast<void>(0);
        return;
    }
    if (st->optionsOpen)
    {
        (ev.key == ShellKey::Back || isOpt)
            ? static_cast<void>(st->optionsOpen = false)
            : ((ev.key == ShellKey::Up || ev.key == ShellKey::Down)
                   ? static_cast<void>(st->optCursor =
                                           (st->optCursor + ((ev.key == ShellKey::Up) ? 6U : 1U)) %
                                           7U)
                   : ((ev.key == ShellKey::Enter) ? ExecAiOption(sh, *st) : static_cast<void>(0)));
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
    if (st->tabIdx == 0U && !EditLineInput(st->input.data(), st->input.size(), st->inputLen, ev) &&
        ev.key == ShellKey::Enter && st->inputLen > 0U)
    {
        SubmitAiPrompt(*st, {st->input.data(), st->inputLen}, nowMs);
        st->input[0U] = '\0';
        st->inputLen = 0U;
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
                      *st, kAiPrompts[std::min(sh.ActiveCursor(), kAiPrompts.size() - 1U)].second,
                      nowMs),
                  st->tabIdx = 0U, sh.SetActiveCursor(0U))
            : StepCursor(sh, ev.key, kAiPrompts.size());
    }
}

void BuildAiChat(const AiViewState& st, UiBuilder& b, NodeId body) noexcept
{
    if (const NodeId strip = b.AddNode(body, UiNodeKind::Panel, 20, UiSizeMode::Fixed);
        strip != kInvalidNode)
    {
        b.Tree().Node(strip).alpha = 96U;
        b.Tree().Node(strip).padX = 12;
        std::array<char, 48U> sb{};
        const SV txt = foundation::BufferWriter{sb}
                           .write(kAiPresets[st.presetIdx].name)
                           .write(" · ")
                           .write(st.model.IsOnline() ? "Online" : "Offline")
                           .write(st.notice.empty() ? "" : " · ")
                           .write(st.notice)
                           .view();
        const NodeId lbl = b.AddNode(strip, UiNodeKind::Label, 0, UiSizeMode::Fill);
        b.Tree().Node(lbl).font = E72FontFace::Small13;
        b.Tree().Node(lbl).customColor = 0xEF5DU;
        b.SetTexts(lbl, txt);
    }
    const NodeId feed = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    const std::size_t count = st.model.TurnCount();
    for (std::size_t i = (count > 2U) ? (count - 2U) : 0U; i < count; ++i)
    {
        const auto* t = st.model.GetTurnAt(i);
        const bool isAi = (t != nullptr && t->role == AiRole::Assistant);
        if (const NodeId c =
                b.AddNode(feed, UiNodeKind::ChatMessage, isAi ? 68 : 48, UiSizeMode::Fixed);
            c != kInvalidNode && t != nullptr)
        {
            b.Tree().Node(c).flags |=
                static_cast<std::uint8_t>(kFlagActive | (isAi ? kFlagSelected : kFlagNone));
            const std::uint32_t m = 610U + t->turnId, h24 = (m / 60U) % 24U;
            std::array<char, 16U> ts{};
            const SV tsV = foundation::BufferWriter{ts}
                               .write_u64((h24 % 12U == 0U) ? 12U : (h24 % 12U))
                               .write((m % 60U) < 10U ? ":0" : ":")
                               .write_u64(m % 60U)
                               .write(h24 >= 12U ? " pm" : " am")
                               .view();
            b.SetTexts(c, isAi ? "AI Assist" : "You", tsV, t->text.view());
        }
    }
    AddSymbianInput(b, body, SV{st.input.data(), st.inputLen}, "Ask AI...", !st.optionsOpen);
}

void BuildAiPresets(const DesktopShell& sh, const AiViewState& st, UiBuilder& b,
                    NodeId body) noexcept
{
    const std::size_t cur = std::min(sh.ActiveCursor(), kAiPresets.size() - 1U);
    for (std::size_t i = 0U; i < kAiPresets.size(); ++i)
    {
        const bool on = (i == st.presetIdx) ? st.model.IsOnline() : kAiPresets[i].online;
        AddAiRow(b, body, 31, kAiPresets[i].icon, i == cur, false, kAiPresets[i].name,
                 on ? "Online" : "Offline");
    }
    const std::uint32_t cap = st.model.GetTokenBudget();
    const std::uint32_t used = std::min(st.contextBaseTokens + st.model.UsedTokens(), cap);
    std::array<char, 32U> tb{};
    const SV tok = foundation::BufferWriter{tb}
                       .write("Tokens: ")
                       .write_u64(used)
                       .write(" / ")
                       .write_u64(cap)
                       .view();
    if (const NodeId pb = b.AddNode(body, UiNodeKind::ProgressBar, 46, UiSizeMode::Fixed);
        pb != kInvalidNode)
    {
        auto& pn = b.Tree().Node(pb);
        pn.flags |= static_cast<std::uint8_t>(kFlagExpanded | kFlagActive);
        pn.i0 = static_cast<std::int32_t>(used);
        pn.i1 = static_cast<std::int32_t>(cap);
        b.SetTexts(pb, "Context Window", tok);
    }
}

void BuildAiPrompts(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const std::size_t cur = std::min(sh.ActiveCursor(), kAiPrompts.size() - 1U);
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    b.Tree().Node(list).wMode = UiSizeMode::Fixed;
    b.Tree().Node(list).fixedW = 310;
    for (std::size_t i = 0U; i < kAiPrompts.size(); ++i)
    {
        AddAiRow(b, list, 28, kAiPrompts[i].first, i == cur, i > 0U, kAiPrompts[i].second, {});
    }
    if (const NodeId sb = b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 47, 6, 168);
        sb != kInvalidNode)
    {
        b.Tree().Node(sb).i0 = b.Tree().Node(sb).i1 = static_cast<std::int32_t>(kAiPrompts.size());
    }
}

} // namespace

void BuildAiNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = sh.ActiveStateAs<AiViewState>();
    if (st == nullptr)
    {
        return;
    }
    AddTabStrip(b, body, {"Chat", "Presets", "Prompts"}, st->tabIdx, false);
    (st->tabIdx == 1U)
        ? BuildAiPresets(sh, *st, b, body)
        : ((st->tabIdx == 2U) ? BuildAiPrompts(sh, b, body) : BuildAiChat(*st, b, body));
    if (st->optionsOpen)
    {
        auto opts = kAiOpts;
        opts[2U] = st->model.IsOnline() ? "Go offline" : "Go online";
        AddPopupOverlay(b, body, opts, st->optCursor, 4, 170);
    }
}

void InitFeedView(DesktopShell& sh, ActiveAppId app, std::uint64_t ms) noexcept
{
    (app == ActiveAppId::MailClient)             ? InitMailView(sh, ms)
    : (app == ActiveAppId::RssReader)            ? InitRssAiView(sh, app, ms)
    : (app == ActiveAppId::AiAssistant)          ? InitAiView(sh, ms)
    : (app == ActiveAppId::TelegramCommunicator) ? InitTelegramView(sh, ms)
    : (app == ActiveAppId::MeshCommunicator)     ? InitMeshView(sh, ms)
                                                 : static_cast<void>(0);
}

void HandleFeedInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t ms) noexcept
{
    const ActiveAppId app = sh.CurrentApp();
    (app == ActiveAppId::MailClient)             ? HandleMailInput(sh, ev, ms)
    : (app == ActiveAppId::RssReader)            ? HandleRssAiInput(sh, ev, ms)
    : (app == ActiveAppId::AiAssistant)          ? HandleAiInput(sh, ev, ms)
    : (app == ActiveAppId::TelegramCommunicator) ? HandleTelegramInput(sh, ev, ms)
    : (app == ActiveAppId::MeshCommunicator)     ? HandleMeshInput(sh, ev, ms)
    : (ev.key == ShellKey::Back)                 ? sh.ReturnHome()
                                                 : static_cast<void>(0);
}

void BuildFeedViewNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const ActiveAppId app = sh.CurrentApp();
    (app == ActiveAppId::MailClient)             ? BuildMailNodes(sh, b, body)
    : (app == ActiveAppId::RssReader)            ? BuildRssNodes(sh, b, body)
    : (app == ActiveAppId::AiAssistant)          ? BuildAiNodes(sh, b, body)
    : (app == ActiveAppId::TelegramCommunicator) ? BuildTelegramNodes(sh, b, body)
    : (app == ActiveAppId::MeshCommunicator)     ? BuildMeshNodes(sh, b, body)
                                                 : static_cast<void>(0);
}

} // namespace gbx::apps::desktop_shell::views
