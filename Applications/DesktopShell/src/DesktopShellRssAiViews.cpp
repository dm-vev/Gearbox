#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/AiAssistant/AiSessionModel.hpp"
#include "gbx/Applications/RssReader/RssFeedStore.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace ai_assistant;
using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using namespace rss_reader;

using SV = std::string_view;

struct RssArtSeed
{
    std::uint8_t feed, flags;
    SV title, html;
};

constexpr std::array<SV, 3U> kFeedTitles{"Gearbox Dev", "LoRa RF Weekly", "Embedded C++"};
constexpr std::array<SV, 3U> kFeedUrls{"https://gbx.local/rss", "https://lora.local/feed",
                                       "https://cpp.local/atom"};
constexpr std::array<RssArtSeed, 6U> kArticles{
    {{0U, 2U, "Zero-Heap UiTree API", "<p>Unified S60v3 widgets power all 19 apps.</p>"},
     {0U, 1U, "Host ASan Smoke Gate", "<p>Headless smoke suite validates every frame.</p>"},
     {1U, 0U, "EU868 Range Field Test", "<p>T-Deck Plus node link reached 4.2 km LOS.</p>"},
     {1U, 0U, "Solar Relay Duty Cycle", "<p>Deep sleep trimmed standby draw to 1.8 mA.</p>"},
     {2U, 0U, "Freestanding C++20 Tips", "<p>Use std::span and StaticString for zero heap.</p>"},
     {2U, 0U, "Compile-Time ABI Checks", "<p>Static asserts lock World0/World1 C2x layouts.</p>"}}};
constexpr std::array<std::pair<SV, SV>, 6U> kReplies{
    {{"mesh", "Mesh: 3 EU868 nodes active, avg RSSI -72 dBm, 0 drops."},
     {"lora", "Mesh: 3 EU868 nodes active, avg RSSI -72 dBm, 0 drops."},
     {"battery", "Battery at 82% (4.01 V). Est. 18h idle / 9h LoRa TX."},
     {"status", "OS healthy: World0 pool 48% used, uptime nominal."},
     {"memory", "OS healthy: World0 pool 48% used, uptime nominal."},
     {"help", "Try: status, mesh, lora, battery, or Prompts tab."}}};
constexpr std::array<SV, 4U> kPrompts{"Mesh node health", "Battery forecast", "Draft LoRa checkin",
                                      "OS memory report"};
constexpr std::array<SV, 3U> kPresets{"FastLocal", "Balanced", "Reasoning"};

struct RssViewState
{
    RssFeedStore store{};
    std::array<std::uint32_t, 3U> feedIds{};
    std::size_t feedCount{0U};
    std::uint8_t tabIdx{0U};
};

struct AiViewState
{
    AiSessionModel model{};
    std::uint8_t tabIdx{0U};
    std::size_t inputLen{0U};
    std::array<char, 65U> input{};
};

void SubmitAiPrompt(AiViewState& st, std::string_view prompt, std::uint64_t nowMs) noexcept
{
    const auto res = st.model.SubmitUserPrompt(prompt, nowMs);
    if (!res.has_value() || res.value().queuedOffline ||
        !st.model.BeginAssistantStream(nowMs).has_value())
    {
        return;
    }
    std::string_view reply{};
    for (const auto& [kw, text] : kReplies)
    {
        reply =
            (reply.empty() && foundation::AsciiText::ContainsIgnoreCase(prompt, kw)) ? text : reply;
    }
    reply = reply.empty() ? "Local model ready. Ask status, mesh, or battery." : reply;
    (void)st.model.AppendStreamChunk(reply, AiSessionModel::EstimateTokens(reply));
    (void)st.model.FinishAssistantStream();
}

void AddStyledRow(UiBuilder& b, NodeId p, std::int16_t h, E72IconId ic, std::uint8_t fl, SV t0,
                  SV t1) noexcept
{
    if (const NodeId r = b.AddNode(p, UiNodeKind::ListRow, h, UiSizeMode::Fixed); r != kInvalidNode)
    {
        auto& rn = b.Tree().Node(r);
        rn.icon = ic;
        rn.iconSize = E72IconSize::S16;
        rn.font = E72FontFace::Title16;
        rn.i0 = rn.i1 = 1;
        rn.flags |= fl;
        b.SetTexts(r, t0, t1);
    }
}

[[nodiscard]] bool CycleTab(DesktopShell& sh, std::uint8_t& t, std::uint8_t c, ShellKey k) noexcept
{
    if (k != ShellKey::Left && k != ShellKey::Right && k != ShellKey::Tab)
    {
        return false;
    }
    t = static_cast<std::uint8_t>((t + ((k == ShellKey::Left) ? (c - 1U) : 1U)) % c);
    sh.SetActiveCursor(0U);
    return true;
}

void HandleRssInput(DesktopShell& shell, const ShellInputEvent& ev) noexcept
{
    auto* st = shell.ActiveStateAs<RssViewState>();
    if (st == nullptr || ev.key == ShellKey::Back)
    {
        (st && shell.ActiveDetailOpen()) ? shell.SetActiveDetailOpen(false) : shell.ReturnHome();
        return;
    }
    std::array<std::uint32_t, RssFeedStore::kMaxArticles> ids{};
    const bool isFeeds = (st->tabIdx == 3U);
    const std::size_t n =
        isFeeds ? st->feedCount
                : st->store.FilterArticles({0U, st->tabIdx == 1U, st->tabIdx == 2U}, ids);
    const std::size_t cur = (n > 0U) ? std::min(shell.ActiveCursor(), n - 1U) : 0U;
    const auto* a = (!isFeeds && n > 0U) ? st->store.FindArticle(ids[cur]) : nullptr;
    if (ev.key == ShellKey::Char && a != nullptr)
    {
        const bool isSave = (ev.ascii == 's' || ev.ascii == 'S');
        if (isSave || (shell.ActiveDetailOpen() && (ev.ascii == 'm' || ev.ascii == 'M')))
        {
            isSave ? (void)st->store.SetSaved(ids[cur], !a->IsSaved())
                   : (void)st->store.SetRead(ids[cur], false);
        }
    }
    else if (!shell.ActiveDetailOpen() && !CycleTab(shell, st->tabIdx, 4U, ev.key))
    {
        (ev.key == ShellKey::Enter && a != nullptr)
            ? (static_cast<void>(st->store.SetRead(ids[cur], true)),
               shell.SetActiveDetailOpen(true))
            : StepCursor(shell, ev.key, n);
    }
}

void HandleAiInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* st = shell.ActiveStateAs<AiViewState>();
    if (st == nullptr || ev.key == ShellKey::Back)
    {
        shell.ReturnHome();
        return;
    }
    if (CycleTab(shell, st->tabIdx, 3U, ev.key))
    {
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
        const std::size_t c = std::min<std::size_t>(shell.ActiveCursor(), 3U);
        const bool tog = (ev.key == ShellKey::Char && (ev.ascii == 'o' || ev.ascii == 'O')) ||
                         (ev.key == ShellKey::Enter && c == 3U);
        tog ? st->model.SetOnline(!st->model.IsOnline())
            : ((ev.key == ShellKey::Enter)
                   ? static_cast<void>(st->model.SetModelPreset(static_cast<AiModelPreset>(c)))
                   : StepCursor(shell, ev.key, 4U));
    }
    if (st->tabIdx == 2U)
    {
        (ev.key == ShellKey::Enter)
            ? static_cast<void>(
                  SubmitAiPrompt(*st, kPrompts[std::min<std::size_t>(shell.ActiveCursor(), 3U)],
                                 nowMs),
                  st->tabIdx = 0U, shell.SetActiveCursor(0U))
            : StepCursor(shell, ev.key, kPrompts.size());
    }
}

} // namespace

void InitRssAiView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept
{
    if (appId == ActiveAppId::RssReader)
    {
        auto* st = shell.EmplaceActiveState<RssViewState>();
        for (std::size_t i = 0U; i < 3U; ++i)
        {
            const auto fid = st->store.SubscribeFeed(kFeedTitles[i], kFeedUrls[i]);
            st->feedIds[st->feedCount++] = fid.has_value() ? fid.value() : 0U;
        }
        for (const auto& a : kArticles)
        {
            const auto aid = st->store.PushArticle(st->feedIds[a.feed], a.title, a.html, nowMs);
            if (aid.has_value())
            {
                (void)st->store.SetRead(aid.value(), (a.flags & 1U) != 0U);
                (void)st->store.SetSaved(aid.value(), (a.flags & 2U) != 0U);
            }
        }
        return;
    }
    auto* st = shell.EmplaceActiveState<AiViewState>();
    (void)st->model.SetModelPreset(AiModelPreset::FastLocal);
    st->model.SetOnline(true);
    SubmitAiPrompt(*st, "Status summary?", nowMs);
}

void HandleRssAiInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    (shell.CurrentApp() == ActiveAppId::RssReader) ? HandleRssInput(shell, ev)
                                                   : HandleAiInput(shell, ev, nowMs);
}

void BuildRssNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = shell.ActiveStateAs<RssViewState>();
    if (st == nullptr)
    {
        return;
    }
    std::array<std::uint32_t, RssFeedStore::kMaxArticles> ids{};
    const bool isFeeds = (st->tabIdx == 3U);
    const std::size_t n =
        isFeeds ? st->feedCount
                : st->store.FilterArticles({0U, st->tabIdx == 1U, st->tabIdx == 2U}, ids);
    const std::size_t cur = (n > 0U) ? std::min(shell.ActiveCursor(), n - 1U) : 0U;
    if (const auto* d = (shell.ActiveDetailOpen() && !isFeeds && n > 0U)
                            ? st->store.FindArticle(ids[cur])
                            : nullptr;
        d != nullptr)
    {
        const auto* f = st->store.FindFeed(d->feedId);
        AddDetailPaper(b, body, d->title.view(), f ? f->title.view() : "RSS", d->snippet.view());
        AddActionStrip(b, body, {"s:Save", "m:Unread", "Back"});
        return;
    }
    AddTabStrip(b, body, {"All", "Unread", "Saved", "Feeds"}, st->tabIdx, true);
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    const std::size_t first = (cur >= 5U) ? (cur - 4U) : 0U;
    for (std::size_t i = first; i < std::min(n, first + 5U); ++i)
    {
        const auto fl = static_cast<std::uint8_t>(kFlagDarkBg | (i == cur ? kFlagSelected : 0));
        std::array<char, 20U> bdg{};
        foundation::BufferWriter bw{bdg};
        const auto* f = isFeeds ? st->store.FindFeed(st->feedIds[i]) : nullptr;
        const auto* a = isFeeds ? nullptr : st->store.FindArticle(ids[i]);
        const SV title = isFeeds ? (f ? f->title.view() : "Feed") : (a ? a->title.view() : "");
        const SV badge =
            isFeeds
                ? bw.write_u64(st->store.UnreadCountForFeed(st->feedIds[i])).write(" new").view()
                : ((a && a->IsSaved()) ? "SAVE" : ((a && a->IsRead()) ? "READ" : "NEW"));
        AddStyledRow(b, paper, 34, E72IconId::Rss, fl, title, badge);
    }
    if (n == 0U)
    {
        const NodeId e = b.AddNode(paper, UiNodeKind::Label, 32, UiSizeMode::Fixed);
        b.SetTexts(e, shell.IsRussian() ? "Нет статей" : "No articles");
        b.Tree().Node(e).flags |= kFlagDarkBg;
        b.Tree().Node(e).align = E72TextAlign::Center;
    }
    if (const NodeId sb =
            (n > 5U) ? b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 46, 6, 168) : kInvalidNode;
        sb != kInvalidNode)
    {
        auto& s = b.Tree().Node(sb);
        s.i0 = 5;
        s.i1 = static_cast<std::int32_t>(n);
        s.i2 = static_cast<std::int32_t>(first);
    }
}

void BuildAiNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = shell.ActiveStateAs<AiViewState>();
    if (st == nullptr)
    {
        return;
    }
    AddTabStrip(b, body, {"Chat", "Presets", "Prompts"}, st->tabIdx, false);
    if (st->tabIdx == 1U)
    {
        const std::size_t cur = std::min<std::size_t>(shell.ActiveCursor(), 3U);
        for (std::size_t i = 0U; i < 3U; ++i)
        {
            const NodeId r = b.AddNode(body, UiNodeKind::SettingRow, 34, UiSizeMode::Fixed);
            const bool act = (static_cast<std::size_t>(st->model.GetModelPreset()) == i);
            b.Tree().Node(r).flags |= (i == cur) ? kFlagSelected : kFlagNone;
            b.SetTexts(r, kPresets[i], act ? "ACTIVE" : "SELECT");
        }
        AddInfoRow(b, body, "Link Mode (o)", st->model.IsOnline() ? "Online" : "Offline",
                   cur == 3U);
        std::array<char, 40U> tok{};
        const auto used = st->model.UsedTokens(), cap = st->model.GetTokenBudget();
        foundation::BufferWriter tw{tok};
        tw.write("Tokens: ").write_u64(used).write("/").write_u64(cap);
        const NodeId tl = b.AddNode(body, UiNodeKind::Label, 16, UiSizeMode::Fixed);
        b.SetTexts(tl, tw.view());
        b.Tree().Node(tl).font = E72FontFace::Small13;
        if (const NodeId pb = b.AddNode(body, UiNodeKind::ProgressBar, 8, UiSizeMode::Fixed);
            pb != kInvalidNode)
        {
            b.Tree().Node(pb).i0 = static_cast<std::int32_t>(used);
            b.Tree().Node(pb).i1 = static_cast<std::int32_t>(cap);
        }
        AddActionStrip(b, body, {"Enter:Pick", "o:Online", "Tab:View"});
        return;
    }
    if (st->tabIdx == 2U)
    {
        const std::size_t cur = std::min<std::size_t>(shell.ActiveCursor(), 3U);
        const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
        for (std::size_t i = 0U; i < kPrompts.size(); ++i)
        {
            AddStyledRow(b, list, 37, E72IconId::Aichat, (i == cur) ? kFlagSelected : kFlagNone,
                         kPrompts[i], "ASK");
        }
        AddActionStrip(b, body, {"Enter:Send", "Tab:View", "Back:Home"});
        return;
    }
    const SV pName = kPresets[static_cast<std::size_t>(st->model.GetModelPreset()) % 3U];
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 24, UiSizeMode::Fixed);
    b.Tree().Node(hdr).icon = E72IconId::Aichat;
    b.SetTexts(hdr, shell.IsRussian() ? "ИИ Ассистент" : "AI Assist",
               st->model.IsOnline() ? pName : "Offline");
    const NodeId feed = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    const std::size_t count = st->model.TurnCount();
    for (std::size_t i = (count > 3U) ? (count - 3U) : 0U; i < count; ++i)
    {
        const auto* t = st->model.GetTurnAt(i);
        const bool u = (t != nullptr && t->role == AiRole::User);
        b.SetTexts(b.AddNode(feed, UiNodeKind::ChatMessage, 40, UiSizeMode::Fixed),
                   u ? "You" : "AI", u ? "TX" : "LOCAL", t ? t->text.view() : "");
    }
    std::array<char, 72U> inpBuf{};
    foundation::BufferWriter iw{inpBuf};
    iw.write("AI> ").write({st->input.data(), st->inputLen}).write("_");
    b.SetTexts(b.AddNode(body, UiNodeKind::TextInput, 26, UiSizeMode::Fixed), iw.view());
}

} // namespace gbx::apps::desktop_shell::views
