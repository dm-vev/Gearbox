// Gearbox6 OS — bounded RSS subscription editor and live store actions.
#pragma once
#include "DesktopShellAppSeeds.hpp"
#include "DesktopShellCommsLive.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
namespace gbx::apps::desktop_shell::views::rss_detail
{
using namespace rss_reader;
using SV = std::string_view;
using U8 = std::uint8_t;
constexpr std::size_t kRssCkptBytes =
    foundation::CheckpointHeader::kEncodedBytes + RssFeedStore::kMaxPayloadBytes + 64U;

struct RssViewState
{
    RssFeedStore local{};
    RssFeedStore* live{};
    std::array<char, 96> url{};
    std::size_t len{};
    bool editing{}, overflow{};
    bool link{};
    std::uint32_t opened{};
    SV notice{};
    RssFeedStore& Store() noexcept { return live ? *live : local; }
    const RssFeedStore& Store() const noexcept { return live ? *live : local; }
    std::uint32_t FeedId(std::size_t i) const noexcept { return Store().FeedAt(i)->feedId; }
    void Save(DesktopShell& sh) noexcept
    {
        if (live && !live_comms::Persist(sh, *sh.LiveContext()->rss, ckpt))
        {
            notice = "Cache write failed";
        }
    }

    std::array<std::uint8_t, kRssCkptBytes> ckpt{};
    std::array<U8, RssFeedStore::kMaxFeeds> extra{};
    std::array<std::uint32_t, app_seeds::kRssArts.size()> seedIds{};
    mutable std::size_t maxScroll{};
    std::size_t readerScroll{0U}, optCursor{0U};
    std::uint32_t filterFeedId{0U};
    U8 tabIdx{0U};
    bool optionsOpen{false}, refreshed{false};
};

inline SV FeedHost(SV url) noexcept
{
    if (!url.starts_with("https://") && !url.starts_with("http://"))
    {
        return {};
    }
    for (unsigned char c : url)
    {
        if (c <= 32 || c >= 127 || c == '\\')
        {
            return {};
        }
    }
    url.remove_prefix(url.find("://") + 3);
    auto host = url.substr(0, url.find_first_of("/?#"));
    if (host.empty() || host.front() == '.' || host.back() == '.' || host.find('@') != SV::npos)
    {
        return {};
    }
    if (const auto colon = host.find(':'); colon != SV::npos)
    {
        auto port = host.substr(colon + 1);
        if (port.empty() || port.size() > 5 || port.find_first_not_of("0123456789") != SV::npos)
        {
            return {};
        }
        unsigned value = 0;
        for (char c : port)
        {
            value = value * 10 + static_cast<unsigned>(c - '0');
        }
        if (!value || value > 65535)
        {
            return {};
        }
        host = host.substr(0, colon);
    }
    if (host.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != SV::npos ||
        host.find("..") != SV::npos)
    {
        return {};
    }
    return host;
}

inline void EditSubscription(DesktopShell& sh, RssViewState& st, const ShellInputEvent& ev) noexcept
{
    if (ev.key == ShellKey::Back)
    {
        st.editing = false;
        st.notice = {};
        return;
    }
    if (ev.key != ShellKey::Enter)
    {
        if (ev.key == ShellKey::Char && st.len + 1 >= st.url.size())
        {
            st.overflow = true;
        }
        (void)EditLineInput(st.url.data(), st.url.size(), st.len, ev);
        if (st.len + 1 < st.url.size())
        {
            st.overflow = false;
        }
        st.notice = st.overflow ? "URL too long" : "";
        return;
    }
    const SV url{st.url.data(), st.len};
    const auto host = FeedHost(url);
    if (host.empty() || st.overflow)
    {
        st.notice = st.overflow ? "URL too long" : "Enter an HTTP or HTTPS URL";
        return;
    }
    auto id = st.Store().SubscribeFeed(host.substr(0, 47), url);
    if (!id)
    {
        st.notice = "Duplicate or feed list full";
        return;
    }
    st.editing = false;
    st.tabIdx = 1;
    sh.SetActiveDetailOpen(false);
    sh.SetActiveCursor(st.Store().FeedCount() - 1);
    st.notice = st.live ? "Saved, pending sync" : "Feed added";
    st.Save(sh);
}
inline void ApplyArticleOption(DesktopShell& sh, RssViewState& st, const RssArticle& art) noexcept
{
    const auto op = st.optCursor;
    if (op == 1)
    {
        const bool save = !art.IsSaved();
        (void)st.Store().SetSaved(art.articleId, save);
        st.notice = save ? "Saved offline" : "Removed from saved";
        if (!save && st.tabIdx == 2)
            sh.SetActiveDetailOpen(false);
    }
    else if (op == 6)
    {
        if (st.tabIdx == 2)
            (void)st.Store().SetSaved(art.articleId, false);
        else
            (void)st.Store().RemoveArticle(art.articleId);
        sh.SetActiveDetailOpen(false);
    }
    else
    {
        if (op == 2 && art.url.empty())
        {
            st.notice = "No link cached";
            return;
        }
        st.link = op == 2;
        st.readerScroll = st.maxScroll = 0;
        st.opened = art.articleId;
        sh.SetActiveDetailOpen(true);
    }
}

inline void ExecRssOpt(DesktopShell& sh, RssViewState& st, std::span<std::uint32_t> ids,
                       std::size_t n, std::size_t cur, std::uint64_t nowMs) noexcept
{
    st.optionsOpen = false;
    const std::size_t op = st.optCursor;
    const auto* art = (st.tabIdx != 1U && n > 0U) ? st.Store().FindArticle(ids[cur]) : nullptr;
    if (op == 2 && (!st.live || !art))
    {
        st.tabIdx = 1U;
        st.filterFeedId = 0;
        sh.SetActiveDetailOpen(false);
        return sh.SetActiveCursor(0);
    }
    if (art == nullptr && (op < 2 || (op == 6 && n == 0)))
    {
        st.notice = "Select an article or feed";
        return;
    }
    if (op == 3 || op == 5)
        sh.SetActiveDetailOpen(false);
    if (art && (op <= 2U || op == 6U))
        return ApplyArticleOption(sh, st, *art);
    const auto selected = st.tabIdx == 1 && n ? st.FeedId(cur) : st.filterFeedId;
    if (op == 3U)
    {
        for (std::size_t i = 0U, t = st.Store().FilterArticles({selected, true, false}, ids); i < t;
             ++i)
        {
            (void)st.Store().SetRead(ids[i], true);
        }
        st.extra.fill(0U);
    }
    else if (op == 4)
    {
        st.editing = true;
        st.url = {};
        st.len = 0;
        st.notice = {};
        st.overflow = false;
        return;
    }
    else if (op == 5U)
    {
        if (sh.LiveContext() && sh.LiveContext()->rss)
        {
            st.extra.fill(0U);
            st.notice = sh.LiveContext()->rss->RefreshFeed(selected).is_ok() ? "Refresh queued"
                                                                             : "Refresh failed";
        }
        else if (!sh.LiveContext() && !st.refreshed && st.Store().FeedCount() > 0U)
        {
            st.refreshed =
                st.Store()
                    .PushArticle(st.FeedId(0), "T-Deck synced", "<p>Cache fresh.</p>", nowMs)
                    .has_value();
        }
    }
    else if (op == 6U && st.tabIdx == 1U && cur < st.Store().FeedCount())
    {
        (void)st.Store().UnsubscribeFeed(st.FeedId(cur));
        st.notice = "Removed feed, kept saved articles";
        st.extra.fill(0);
        sh.SetActiveCursor(0U);
    }
}
} // namespace gbx::apps::desktop_shell::views::rss_detail
