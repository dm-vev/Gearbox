/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellRssAiViews.cpp
 * RSS reader feed badges, unread dots, article scroll, and offline options.
 */
#include <algorithm>
#include <array>
#include <numeric>
#include <span>

#include "DesktopShellAppSeeds.hpp"
#include "DesktopShellRssEditor.hpp"
#include "DesktopShellRssReader.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/RssReader/RssFeedStore.hpp"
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
using namespace rss_detail;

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

void BuildRssList(const DesktopShell& sh, const RssViewState& st, UiBuilder& b, NodeId body,
                  std::span<const std::uint32_t> ids, std::size_t n) noexcept
{
    const bool isFeeds = (st.tabIdx == 1U), isSaved = (st.tabIdx == 2U);
    const std::size_t cur = (n > 0U) ? std::min(sh.ActiveCursor(), n - 1U) : 0U;
    const std::size_t vis = isFeeds ? 5U : 4U, first = (cur >= vis) ? (cur - vis + 1U) : 0U;
    if (isFeeds)
    {
        if (n == 0)
            return AddInfoRow(b, body, sh.Tr("No feeds", "Нет лент"),
                              st.live ? sh.Tr("Add a feed", "Добавить ленту") : "");
        for (std::size_t i = first; i < std::min(n, first + 5U); ++i)
        {
            const auto* f = st.Store().FindFeed(st.FeedId(i));
            const std::size_t u = st.Store().UnreadCountForFeed(st.FeedId(i)) + st.extra[i];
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
        st.Store().TotalUnreadCount() + std::accumulate(st.extra.begin(), st.extra.end(), 0U);
    if (const NodeId h = b.AddNode(col, UiNodeKind::InfoRow, 18, UiSizeMode::Fixed);
        h != kInvalidNode)
    {
        std::array<char, 28U> hb{};
        auto& hn = b.Tree().Node(h);
        hn.flags |= kFlagDarkBg, hn.customColor = 0x52AAU;
        b.SetTexts(h, isSaved || st.live ? "" : "Today",
                   BW{hb}
                       .write_u64(isSaved ? n : tot)
                       .write(isSaved ? " saved offline" : " unread")
                       .view());
    }
    for (std::size_t i = first; i < std::min(n, first + 4U); ++i)
    {
        if (const auto* a = st.Store().FindArticle(ids[i]); a != nullptr)
        {
            const auto* f = st.Store().FindFeed(a->feedId);
            const std::size_t si = SeedOf(st, a->articleId);
            std::array<char, 48U> sb{};
            BW sw{sb};
            std::array<char, 24> date{};
            sw.write(f ? f->title.view() : "RSS")
                .write(" · ")
                .write(si < kArts.size() ? kArts[si].age
                       : st.live         ? Published(*a, date)
                                         : "Now");
            const auto fcol = static_cast<std::uint16_t>(
                ((si < kArts.size() ? kArts[si].feedIdx : a->feedId) % 5U) + 1U);
            AddRow(b, col, 38, isSaved ? E72FontFace::Title16 : E72FontFace::Bold14,
                   static_cast<U8>(kFlagDarkBg | (i == cur ? kFlagSelected : kFlagNone) |
                                   (!isSaved ? kFlagAccent : kFlagNone)),
                   0, a->title.view(), {}, sw.view(), fcol);
        }
    }
    if (n == 0U)
    {
        AddLbl(b, col, 36, sh.Tr("No articles", "Нет статей"), E72FontFace::Title16, 0U,
               E72TextAlign::Center);
    }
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
    if (auto* ctx = sh.LiveContext(); ctx && ctx->rss)
    {
        st->live = &ctx->rss->Store();
        return;
    }
    if (sh.LiveContext())
        return;
    for (std::size_t i = 0U; i < kFeedNames.size(); ++i)
    {
        std::array<char, 16U> ub{};
        const auto fid =
            st->Store().SubscribeFeed(kFeedNames[i], BW{ub}.write("https://f").write_u64(i).view());
        if (fid)
        {
            st->extra[i] = kFeedExtra[i];
        }
    }
    for (std::size_t rev = kArts.size(); rev > 0U; --rev)
    {
        const auto& s = kArts[rev - 1U];
        if (const auto aid = st->Store().PushArticle(st->FeedId(s.feedIdx), s.title, s.body, nowMs))
        {
            st->seedIds[rev - 1U] = *aid;
            (void)st->Store().SetRead(*aid, (s.flags & 1U) != 0U),
                (void)st->Store().SetSaved(*aid, (s.flags & 2U) != 0U);
        }
    }
}

static bool ReaderAction(DesktopShell& sh, RssViewState* st, const ShellInputEvent& ev,
                         std::span<std::uint32_t> ids, std::size_t n, std::size_t& cur,
                         std::uint64_t nowMs) noexcept
{
    const auto k = ev.key;
    if (sh.ActiveDetailOpen() && st->opened)
    {
        const auto it = std::find(ids.begin(), ids.begin() + n, st->opened);
        if (it == ids.begin() + n)
        {
            sh.SetActiveDetailOpen(false);
            st->optionsOpen = false;
            return true;
        }
        if (static_cast<std::size_t>(it - ids.begin()) != cur)
        {
            cur = it - ids.begin();
            sh.SetActiveCursor(cur);
        }
        if (!st->optionsOpen && k == K::Back)
        {
            (void)st->Store().SetRead(st->opened, true);
            st->Save(sh);
            sh.SetActiveDetailOpen(false);
            return true;
        }
        if (!st->optionsOpen && (k == K::Up || k == K::Down))
        {
            // Input may arrive before the reader has rendered its first page.
            if (const auto* art = st->Store().FindArticle(st->opened);
                k == K::Down && art && !st->readerScroll)
                st->maxScroll = ArticleLines(*st, *art).MaxScroll(kArticlePageRows);
            if (k == K::Down && st->readerScroll < st->maxScroll)
                ++st->readerScroll;
            else if (k == K::Up && st->readerScroll)
                --st->readerScroll;
            return true;
        }
        if (k == K::Char && (ev.ascii | 32) == 's')
        {
            st->optCursor = 1;
            ExecRssOpt(sh, *st, ids, n, cur, nowMs);
            st->Save(sh);
            return true;
        }
    }
    return false;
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
    if (st->editing)
    {
        return EditSubscription(
            sh, *st, ev.key == ShellKey::Menu ? ShellInputEvent{ShellKey::Enter, 0, true} : ev);
    }
    st->notice = {};
    const K k = ev.key;
    const bool opt = (k == K::Menu) || (k == K::Char && (ev.ascii == 'o' || ev.ascii == 'O'));
    std::array<std::uint32_t, RssFeedStore::kMaxArticles> ids{};
    const RssFilter f{(st->tabIdx == 0U) ? st->filterFeedId : 0U, st->tabIdx == 0U,
                      st->tabIdx == 2U};
    const std::size_t n =
        (st->tabIdx == 1U) ? st->Store().FeedCount() : st->Store().FilterArticles(f, ids);
    std::size_t cur = (n > 0U) ? std::min(sh.ActiveCursor(), n - 1U) : 0U;
    if (ReaderAction(sh, st, ev, ids, n, cur, nowMs))
        return;
    if (st->optionsOpen)
    {
        (k == K::Back || opt) ? static_cast<void>(st->optionsOpen = false)
        : (k == K::Up || k == K::Down)
            ? static_cast<void>(st->optCursor = (st->optCursor + (k == K::Up ? 6U : 1U)) % 7U)
        : (k == K::Enter) ? ExecRssOpt(sh, *st, ids, n, cur, nowMs)
                          : static_cast<void>(0);
        if (k == K::Enter && (st->optCursor == 1 || st->optCursor == 3 || st->optCursor == 6))
        {
            st->Save(sh);
            sh.SetActiveCursor(0);
        }
        return;
    }
    if (opt)
    {
        st->optionsOpen = true;
        st->optCursor = 0U;
        return;
    }
    if (sh.ActiveDetailOpen())
        return;
    if (k == K::Back)
    {
        if (!st->filterFeedId)
            return sh.ReturnHome();
        st->filterFeedId = 0U;
        return sh.SetActiveCursor(0U);
    }
    const auto* a = (st->tabIdx != 1U && n > 0U) ? st->Store().FindArticle(ids[cur]) : nullptr;
    (k == K::Left || k == K::Right || k == K::Tab)
        ? static_cast<void>(st->tabIdx =
                                static_cast<U8>((st->tabIdx + (k == K::Left ? 2U : 1U)) % 3U),
                            st->filterFeedId = 0U, sh.SetActiveCursor(0U))
    : (k == K::Enter && n > 0U)
        ? (st->tabIdx == 1U ? static_cast<void>(st->filterFeedId = st->FeedId(cur), st->tabIdx = 0U,
                                                sh.SetActiveCursor(0U))
                            : static_cast<void>(st->opened = ids[cur], st->link = false,
                                                st->readerScroll = st->maxScroll = 0U,
                                                sh.SetActiveDetailOpen(true)))
    : (k == K::Char && a && (ev.ascii == 's' || ev.ascii == 'S'))
        ? static_cast<void>((void)st->Store().SetSaved(a->articleId, !a->IsSaved()), st->Save(sh))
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
    SV status = st->notice;
    if (st->live && status.empty())
    {
        status = sh.LiveContext()->commsStatus.view();
        if (status.empty() && !sh.LiveContext()->bridgeStatus.bridgeConnected)
            status = "Offline - cached items";
    }
    if (!status.empty())
        b.SetTexts(b.Tree().Node(b.Tree().Root()).firstChild, status);
    if (st->editing)
    {
        b.SetTexts(b.AddNode(body, UiNodeKind::Label, 24, UiSizeMode::Fixed),
                   sh.Tr("RSS or Atom feed URL", "Адрес RSS или Atom"));
        AddSymbianInput(b, body, {st->url.data(), st->len}, "https://", true);
        return;
    }
    std::array<std::uint32_t, RssFeedStore::kMaxArticles> ids{};
    const RssFilter f{(st->tabIdx == 0U) ? st->filterFeedId : 0U, st->tabIdx == 0U,
                      st->tabIdx == 2U};
    const std::size_t n =
        (st->tabIdx == 1U) ? st->Store().FeedCount() : st->Store().FilterArticles(f, ids);
    const auto* art = (sh.ActiveDetailOpen() && st->tabIdx != 1U && n > 0U)
                          ? st->Store().FindArticle(st->opened)
                          : nullptr;
    art ? BuildRssReader(*st, b, body, *art)
        : (AddTabStrip(b, body, {"Unread", "Feeds", "Saved"}, st->tabIdx, st->tabIdx != 1U),
           BuildRssList(sh, *st, b, body, ids, n));
    if (st->optionsOpen)
    {
        auto opts = kRssOpts;
        opts[1] = "Save / unsave";
        if (st->live && st->tabIdx != 1U && n)
            opts[2] = "View link";
        opts[6] = st->tabIdx == 2   ? "Unsave"
                  : st->tabIdx == 1 ? "Remove feed"
                                    : "Delete local article";
        AddPopupOverlay(b, body, opts, st->optCursor, 4, 152);
    }
}

} // namespace gbx::apps::desktop_shell::views
