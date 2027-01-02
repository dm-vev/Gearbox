// Gearbox6 OS — render saved summaries and article links.
#pragma once
#include "DesktopShellReaderLines.hpp"
#include "DesktopShellRssEditor.hpp"
#include "gbx/Api/System/TimeZone.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
namespace gbx::apps::desktop_shell::views::rss_detail
{
using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using BW = foundation::BufferWriter;
inline constexpr auto& kArticles = app_seeds::kRssArts;
inline void AddLbl(UiBuilder& b, NodeId p, std::int16_t h, SV txt, E72FontFace f,
                   std::uint16_t col = 0U, E72TextAlign al = E72TextAlign::Start,
                   std::int16_t fw = 0) noexcept
{
    if (const NodeId id = b.AddNode(p, UiNodeKind::Label, h, UiSizeMode::Fixed); id != kInvalidNode)
    {
        auto& n = b.Tree().Node(id);
        n.font = f, n.customColor = col, n.align = al, n.flags |= kFlagDarkBg;
        n.wMode = (fw > 0) ? UiSizeMode::Fixed : UiSizeMode::Fill, n.fixedW = fw,
        b.SetTexts(id, txt);
    }
}
inline SV Published(const RssArticle& art, std::span<char, 24> out) noexcept
{
    if (!art.publishedMs)
        return "Undated";
    const auto date = api::system::CivilDateTime::civil_from_days(art.publishedMs / 86400000ULL);
    return BW{out}
        .write_u64(date.day)
        .write(".")
        .write_u64(date.month)
        .write(".")
        .write_u64(date.year)
        .view();
}
inline constexpr std::size_t kArticlePageRows = 7U;
inline std::size_t SeedOf(const RssViewState& st, std::uint32_t id) noexcept
{
    if (st.live)
        return kArticles.size();
    return static_cast<std::size_t>(std::find(st.seedIds.begin(), st.seedIds.end(), id) -
                                    st.seedIds.begin());
}
inline ReaderLines ArticleLines(const RssViewState& st, const RssArticle& art) noexcept
{
    const auto seed = SeedOf(st, art.articleId);
    const auto text = st.link                   ? art.url.view()
                      : seed < kArticles.size() ? kArticles[seed].body
                                                : art.snippet.view();
    return {text, 290};
}
inline void BuildRssReader(const RssViewState& st, UiBuilder& b, NodeId body,
                           const RssArticle& art) noexcept
{
    const auto si = SeedOf(st, art.articleId);
    const NodeId col = b.AddNode(b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill),
                                 UiNodeKind::VStack, 0, UiSizeMode::Fill);
    auto& cn = b.Tree().Node(col);
    cn.wMode = UiSizeMode::Fixed, cn.fixedW = 310, cn.padX = 10, cn.padY = 6, cn.gap = 2;
    AddLbl(b, col, 22, art.title.view(), E72FontFace::Bold14);
    const NodeId meta = b.AddNode(col, UiNodeKind::HStack, 16, UiSizeMode::Fixed);
    const auto* feed = st.Store().FindFeed(art.feedId);
    AddLbl(b, meta, 16, feed ? feed->title.view() : "RSS", E72FontFace::Small13, 0x32F1U);
    std::array<char, 24> date{};
    AddLbl(b, meta, 16,
           (si >= 4U && si < kArticles.size()) ? kArticles[si].age
           : st.live                           ? Published(art, date)
                                               : "26 Dec 2026",
           E72FontFace::Small13, 0x52AAU, E72TextAlign::End, 92);
    auto& rn = b.Tree().Node(b.AddNode(col, UiNodeKind::Panel, 1, UiSizeMode::Fixed));
    rn.flags |= kFlagDarkBg, rn.alpha = 56U;
    const auto page = ArticleLines(st, art);
    st.maxScroll = page.MaxScroll(kArticlePageRows);
    const auto first = std::min(st.readerScroll, st.maxScroll);
    for (auto i = first; i < page.count && i < first + kArticlePageRows; ++i)
    {
        const auto line = page.lines[i];
        AddLbl(b, col, line.empty() ? 6 : 18, line, E72FontFace::Title16);
    }
    AddAppScrollbar(b, body, 26, 188, kArticlePageRows, page.count, first);
}
} // namespace gbx::apps::desktop_shell::views::rss_detail
