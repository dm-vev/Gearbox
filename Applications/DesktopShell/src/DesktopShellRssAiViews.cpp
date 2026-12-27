/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellRssAiViews.cpp
 * RSS reader feed badges, unread dots, article scroll, and offline options.
 */
#include "DesktopShellAppSeeds.hpp"
#include "DesktopShellCommsLive.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/RssReader/RssFeedStore.hpp"
#include <algorithm>
#include <array>
#include <numeric>
#include <span>

namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using namespace rss_reader;
using SV = std::string_view;
using U8 = std::uint8_t;
using I32 = std::int32_t;
using BW = foundation::BufferWriter;
using K = ShellKey;

constexpr auto& kFeedNames = app_seeds::kRssFeedNames;
constexpr auto& kFeedExtra = app_seeds::kRssFeedExtra;
constexpr auto& kArts = app_seeds::kRssArts;
constexpr auto& kRssOpts = app_seeds::kRssOpts;

constexpr std::size_t kRssCkptBytes =
    foundation::CheckpointHeader::kEncodedBytes + RssFeedStore::kMaxPayloadBytes + 64U;

struct RssViewState
{
    RssFeedStore store{};
    std::array<std::uint8_t, kRssCkptBytes> ckpt{};
    std::array<std::uint32_t, RssFeedStore::kMaxFeeds> feedIds{};
    std::array<U8, RssFeedStore::kMaxFeeds> extra{};
    std::array<std::uint32_t, kArts.size()> seedIds{};
    std::size_t feedCount{0U}, readerScroll{0U}, optCursor{0U};
    std::uint32_t filterFeedId{0U};
    U8 tabIdx{0U};
    bool optionsOpen{false}, refreshed{false};
};

[[nodiscard]] std::size_t SeedOf(const RssViewState& st, std::uint32_t id) noexcept
{
    return static_cast<std::size_t>(std::find(st.seedIds.begin(), st.seedIds.end(), id) -
                                    st.seedIds.begin());
}

void AddLbl(UiBuilder& b, NodeId p, std::int16_t h, SV txt, E72FontFace f, std::uint16_t col = 0U,
            E72TextAlign al = E72TextAlign::Start, std::int16_t fw = 0) noexcept
{
    if (const NodeId id = b.AddNode(p, UiNodeKind::Label, h, UiSizeMode::Fixed); id != kInvalidNode)
    {
        auto& n = b.Tree().Node(id);
        n.font = f, n.customColor = col, n.align = al, n.flags |= kFlagDarkBg;
        n.wMode = (fw > 0) ? UiSizeMode::Fixed : UiSizeMode::Fill, n.fixedW = fw,
        b.SetTexts(id, txt);
    }
}
void AddRow(UiBuilder& b, NodeId p, std::int16_t h, E72FontFace f, U8 fl, I32 pill, SV t0, SV t1,
            SV t2, std::uint16_t feedBadge = 0U) noexcept
{
    if (const NodeId r = b.AddNode(p, UiNodeKind::ListRow, h, UiSizeMode::Fixed); r != kInvalidNode)
    {
        auto& rn = b.Tree().Node(r);
        rn.icon = E72IconId::Rss, rn.iconSize = E72IconSize::S24, rn.font = f;
        rn.i0 = (h > 34) ? 1 : 0, rn.i1 = 1, rn.i2 = pill, rn.flags |= fl;
        rn.customColor = feedBadge, b.SetTexts(r, t0, t1, t2);
    }
}

void ExecRssOpt(DesktopShell& sh, RssViewState& st, std::span<std::uint32_t> ids, std::size_t n,
                std::size_t cur, std::uint64_t nowMs) noexcept
{
    st.optionsOpen = false;
    const std::size_t op = st.optCursor;
    const auto* art = (st.tabIdx != 1U && n > 0U) ? st.store.FindArticle(ids[cur]) : nullptr;
    if (art != nullptr && (op <= 2U || op == 6U))
    {
        (op == 1U)   ? static_cast<void>(st.store.SetSaved(art->articleId, !art->IsSaved()))
        : (op == 6U) ? (static_cast<void>(st.tabIdx == 2U ? st.store.SetSaved(art->articleId, false)
                                                          : st.store.SetRead(art->articleId, true)),
                        sh.SetActiveDetailOpen(false))
                     : static_cast<void>(st.readerScroll = 0U, sh.SetActiveDetailOpen(true));
        return;
    }
    if (op == 3U)
    {
        for (std::size_t i = 0U, t = st.store.FilterArticles({0U, true, false}, ids); i < t; ++i)
        {
            (void)st.store.SetRead(ids[i], true);
        }
        st.extra.fill(0U);
    }
    else if (op == 4U && st.feedCount < RssFeedStore::kMaxFeeds)
    {
        if (const auto f = st.store.SubscribeFeed("LoRa RF Weekly", "https://lora.local/rss"); f)
        {
            st.feedIds[st.feedCount] = *f, st.extra[st.feedCount++] = 2U, st.tabIdx = 1U;
            sh.SetActiveCursor(st.feedCount - 1U);
        }
    }
    else if (op == 5U)
    {
        st.filterFeedId = st.tabIdx = 0U, sh.SetActiveCursor(0U);
        if (sh.LiveContext() && sh.LiveContext()->rss)
        {
            st.extra.fill(0U);
            live_comms::RefreshRssLive(sh, st.store, st.ckpt, st.feedIds, st.feedCount);
        }
        else if (!st.refreshed && st.feedCount > 0U)
        {
            st.refreshed =
                st.store.PushArticle(st.feedIds[0U], "T-Deck synced", "<p>Cache fresh.</p>", nowMs)
                    .has_value();
        }
    }
    else if (op == 6U && st.tabIdx == 1U && cur < st.feedCount)
    {
        (void)st.store.UnsubscribeFeed(st.feedIds[cur]);
        for (std::size_t i = cur + 1U; i < st.feedCount; ++i)
            st.feedIds[i - 1U] = st.feedIds[i], st.extra[i - 1U] = st.extra[i];
        st.extra[--st.feedCount] = 0U, sh.SetActiveCursor(0U);
    }
}
void BuildRssReader(const RssViewState& st, UiBuilder& b, NodeId body,
                    const RssArticle& art) noexcept
{
    const std::size_t si = SeedOf(st, art.articleId);
    const NodeId col = b.AddNode(b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill),
                                 UiNodeKind::VStack, 0, UiSizeMode::Fill);
    auto& cn = b.Tree().Node(col);
    cn.wMode = UiSizeMode::Fixed, cn.fixedW = 310, cn.padX = 10, cn.padY = 6, cn.gap = 2;
    AddLbl(b, col, 22, art.title.view(), E72FontFace::Bold14);
    const NodeId meta = b.AddNode(col, UiNodeKind::HStack, 16, UiSizeMode::Fixed);
    const auto* feed = st.store.FindFeed(art.feedId);
    AddLbl(b, meta, 16, feed ? feed->title.view() : "RSS", E72FontFace::Small13, 0x32F1U);
    AddLbl(b, meta, 16, (si >= 4U && si < kArts.size()) ? kArts[si].age : "26 Dec 2026",
           E72FontFace::Small13, 0x52AAU, E72TextAlign::End, 92);
    auto& rn = b.Tree().Node(b.AddNode(col, UiNodeKind::Panel, 1, UiSizeMode::Fixed));
    rn.flags |= kFlagDarkBg, rn.alpha = 56U;
    const SV text = (si < kArts.size()) ? kArts[si].body : art.snippet.view();
    std::size_t lc = 0U;
    for (std::size_t p = 0U; p < text.size() && lc < 16U; ++lc)
    {
        const std::size_t nl = text.find('\n', p), seg = (nl == SV::npos) ? text.size() : nl;
        const std::size_t e = std::min(p + 38U, seg);
        const SV ln = text.substr(p, e - p);
        if (lc >= st.readerScroll && lc < st.readerScroll + 7U)
            AddLbl(b, col, ln.empty() ? 6 : 18, ln, E72FontFace::Title16);
        p = e + ((e == seg && nl != SV::npos) ? 1U : 0U);
    }
    auto& sb = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 26, 6, 188));
    sb.i0 = 7, sb.i1 = std::max<I32>(static_cast<I32>(lc), 7),
    sb.i2 = static_cast<I32>(std::min(st.readerScroll, lc));
}
void BuildRssList(const DesktopShell& sh, const RssViewState& st, UiBuilder& b, NodeId body,
                  std::span<const std::uint32_t> ids, std::size_t n) noexcept
{
    const bool isFeeds = (st.tabIdx == 1U), isSaved = (st.tabIdx == 2U);
    const std::size_t cur = (n > 0U) ? std::min(sh.ActiveCursor(), n - 1U) : 0U;
    const std::size_t vis = isFeeds ? 5U : 4U, first = (cur >= vis) ? (cur - vis + 1U) : 0U;
    if (isFeeds)
    {
        for (std::size_t i = first; i < std::min(n, first + 5U); ++i)
        {
            const auto* f = st.store.FindFeed(st.feedIds[i]);
            const std::size_t u = st.store.UnreadCountForFeed(st.feedIds[i]) + st.extra[i];
            std::array<char, 12U> cb{};
            const auto fl = static_cast<U8>((i == cur ? kFlagSelected : kFlagNone) |
                                            (u ? kFlagAccent : kFlagNone));
            AddRow(b, body, 34, E72FontFace::Row17, fl, static_cast<I32>(u),
                   f ? f->title.view() : "Feed", u ? BW{cb}.write_u64(u).view() : SV{}, {},
                   static_cast<std::uint16_t>((i % 5U) + 1U));
        }
        auto& sb = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 47, 6, 167));
        sb.i0 = 5, sb.i1 = std::max<I32>(static_cast<I32>(n), 5), sb.i2 = static_cast<I32>(first);
        return;
    }
    const NodeId col = b.AddNode(b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill),
                                 UiNodeKind::VStack, 0, UiSizeMode::Fill);
    b.Tree().Node(col).wMode = UiSizeMode::Fixed, b.Tree().Node(col).fixedW = 310;
    const std::size_t tot =
        st.store.TotalUnreadCount() + std::accumulate(st.extra.begin(), st.extra.end(), 0U);
    if (const NodeId h = b.AddNode(col, UiNodeKind::InfoRow, 18, UiSizeMode::Fixed);
        h != kInvalidNode)
    {
        std::array<char, 28U> hb{};
        auto& hn = b.Tree().Node(h);
        hn.flags |= kFlagDarkBg, hn.customColor = 0x52AAU;
        b.SetTexts(h, isSaved ? "" : "Today",
                   BW{hb}
                       .write_u64(isSaved ? n : tot)
                       .write(isSaved ? " saved offline" : " unread")
                       .view());
    }
    for (std::size_t i = first; i < std::min(n, first + 4U); ++i)
    {
        if (const auto* a = st.store.FindArticle(ids[i]); a != nullptr)
        {
            const auto* f = st.store.FindFeed(a->feedId);
            const std::size_t si = SeedOf(st, a->articleId);
            std::array<char, 48U> sb{};
            BW sw{sb};
            sw.write(f ? f->title.view() : "RSS")
                .write(" · ")
                .write(si < kArts.size() ? kArts[si].age : "Now");
            const auto fcol = static_cast<std::uint16_t>(
                ((si < kArts.size() ? kArts[si].feedIdx : 0U) % 5U) + 1U);
            AddRow(b, col, 38, isSaved ? E72FontFace::Title16 : E72FontFace::Bold14,
                   static_cast<U8>(kFlagDarkBg | (i == cur ? kFlagSelected : kFlagNone) |
                                   (!isSaved ? kFlagAccent : kFlagNone)),
                   0, a->title.view(), {}, sw.view(), fcol);
        }
    }
    if (n == 0U)
        AddLbl(b, col, 36, sh.Tr("No articles", "Нет статей"), E72FontFace::Title16, 0U,
               E72TextAlign::Center);
    auto& sb = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 48, 6, 166));
    sb.i0 = 4, sb.i1 = std::max<I32>(static_cast<I32>(n), 4), sb.i2 = static_cast<I32>(first);
}

} // namespace

void InitRssAiView(DesktopShell& sh, ActiveAppId appId, std::uint64_t nowMs) noexcept
{
    if (appId == ActiveAppId::AiAssistant)
    {
        return InitFeedView(sh, appId, nowMs);
    }
    auto* st = sh.EmplaceActiveState<RssViewState>();
    if (live_comms::SyncRssFromLive(sh, st->store, st->ckpt, st->feedIds, st->feedCount))
    {
        return;
    }
    for (std::size_t i = 0U; i < kFeedNames.size(); ++i)
    {
        std::array<char, 16U> ub{};
        const auto fid =
            st->store.SubscribeFeed(kFeedNames[i], BW{ub}.write("https://f").write_u64(i).view());
        st->feedIds[st->feedCount] = fid ? *fid : 0U, st->extra[st->feedCount++] = kFeedExtra[i];
    }
    for (std::size_t rev = kArts.size(); rev > 0U; --rev)
    {
        const auto& s = kArts[rev - 1U];
        if (const auto aid = st->store.PushArticle(st->feedIds[s.feedIdx], s.title, s.body, nowMs))
        {
            st->seedIds[rev - 1U] = *aid;
            (void)st->store.SetRead(*aid, (s.flags & 1U) != 0U),
                (void)st->store.SetSaved(*aid, (s.flags & 2U) != 0U);
        }
    }
}

void HandleRssAiInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* st =
        (sh.CurrentApp() == ActiveAppId::AiAssistant) ? nullptr : sh.ActiveStateAs<RssViewState>();
    if (st == nullptr)
    {
        return (sh.CurrentApp() == ActiveAppId::AiAssistant) ? HandleFeedInput(sh, ev, nowMs)
                                                             : static_cast<void>(0);
    }
    const K k = ev.key;
    const bool opt = (k == K::Menu) || (k == K::Char && (ev.ascii == 'o' || ev.ascii == 'O'));
    std::array<std::uint32_t, RssFeedStore::kMaxArticles> ids{};
    const RssFilter f{(st->tabIdx == 0U) ? st->filterFeedId : 0U, st->tabIdx == 0U,
                      st->tabIdx == 2U};
    const std::size_t n = (st->tabIdx == 1U) ? st->feedCount : st->store.FilterArticles(f, ids);
    const std::size_t cur = (n > 0U) ? std::min(sh.ActiveCursor(), n - 1U) : 0U;
    if (st->optionsOpen)
    {
        (k == K::Back || opt) ? static_cast<void>(st->optionsOpen = false)
        : (k == K::Up || k == K::Down)
            ? static_cast<void>(st->optCursor = (st->optCursor + (k == K::Up ? 6U : 1U)) % 7U)
        : (k == K::Enter) ? ExecRssOpt(sh, *st, ids, n, cur, nowMs)
                          : static_cast<void>(0);
        return;
    }
    if (opt || k == K::Back || sh.ActiveDetailOpen())
    {
        const std::size_t sc = st->readerScroll;
        opt ? static_cast<void>(st->optionsOpen = true, st->optCursor = 0U)
        : (k == K::Back)
            ? (sh.ActiveDetailOpen()
                   ? sh.SetActiveDetailOpen(false)
                   : (st->filterFeedId != 0U
                          ? static_cast<void>(st->filterFeedId = 0U, sh.SetActiveCursor(0U))
                          : sh.ReturnHome()))
        : (k == K::Up && sc)         ? static_cast<void>(--st->readerScroll)
        : (k == K::Down && sc < 12U) ? static_cast<void>(++st->readerScroll)
                                     : static_cast<void>(0);
        return;
    }
    const auto* a = (st->tabIdx != 1U && n > 0U) ? st->store.FindArticle(ids[cur]) : nullptr;
    (k == K::Left || k == K::Right || k == K::Tab)
        ? static_cast<void>(st->tabIdx =
                                static_cast<U8>((st->tabIdx + (k == K::Left ? 2U : 1U)) % 3U),
                            st->filterFeedId = 0U, sh.SetActiveCursor(0U))
    : (k == K::Enter && n > 0U)
        ? (st->tabIdx == 1U
               ? static_cast<void>(st->filterFeedId = st->feedIds[cur], st->tabIdx = 0U,
                                   sh.SetActiveCursor(0U))
               : static_cast<void>(st->readerScroll = 0U, sh.SetActiveDetailOpen(true)))
    : (k == K::Char && a && (ev.ascii == 's' || ev.ascii == 'S'))
        ? static_cast<void>(st->store.SetSaved(a->articleId, !a->IsSaved()))
        : StepCursor(sh, k, n);
    if (auto* c = sh.LiveContext(); c && c->rss && (k == K::Up || k == K::Down))
    {
        st->tabIdx == 1U ? c->rss->ScrollFeeds(k == K::Up ? -1 : 1)
                         : c->rss->ScrollArticles(k == K::Up ? -1 : 1);
    }
}

void BuildRssNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = sh.ActiveStateAs<RssViewState>();
    if (st == nullptr)
    {
        return;
    }
    std::array<std::uint32_t, RssFeedStore::kMaxArticles> ids{};
    const RssFilter f{(st->tabIdx == 0U) ? st->filterFeedId : 0U, st->tabIdx == 0U,
                      st->tabIdx == 2U};
    const std::size_t n = (st->tabIdx == 1U) ? st->feedCount : st->store.FilterArticles(f, ids);
    const std::size_t cur = (n > 0U) ? std::min(sh.ActiveCursor(), n - 1U) : 0U;
    const auto* art = (sh.ActiveDetailOpen() && st->tabIdx != 1U && n > 0U)
                          ? st->store.FindArticle(ids[cur])
                          : nullptr;
    art ? BuildRssReader(*st, b, body, *art)
        : (AddTabStrip(b, body, {"Unread", "Feeds", "Saved"}, st->tabIdx, st->tabIdx != 1U),
           BuildRssList(sh, *st, b, body, ids, n));
    if (st->optionsOpen)
    {
        AddPopupOverlay(b, body, kRssOpts, st->optCursor, 4, 152);
    }
}

} // namespace gbx::apps::desktop_shell::views
