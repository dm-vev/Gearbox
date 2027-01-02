// Gearbox6 OS — render saved summaries and article links.
#pragma once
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
inline void BuildRssReader(const RssViewState& st, UiBuilder& b, NodeId body,
                           const RssArticle& art) noexcept
{
    const std::size_t si =
        std::find(st.seedIds.begin(), st.seedIds.end(), art.articleId) - st.seedIds.begin();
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
    const SV text = st.link                   ? art.url.view()
                    : (si < kArticles.size()) ? kArticles[si].body
                                              : art.snippet.view();
    std::size_t lc = 0U;
    for (std::size_t p = 0U; p < text.size() && lc < 16U; ++lc)
    {
        const std::size_t nl = text.find('\n', p), seg = (nl == SV::npos) ? text.size() : nl;
        const std::size_t e = std::min(p + 38U, seg);
        const SV ln = text.substr(p, e - p);
        if (lc >= st.readerScroll && lc < st.readerScroll + 7U)
        {
            AddLbl(b, col, ln.empty() ? 6 : 18, ln, E72FontFace::Title16);
        }
        p = e + ((e == seg && nl != SV::npos) ? 1U : 0U);
    }
    st.maxScroll = lc > 7U ? lc - 7U : 0U;
    auto& sb = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 26, 6, 188));
    sb.i0 = 7, sb.i1 = std::max<std::int32_t>(static_cast<std::int32_t>(lc), 7),
    sb.i2 = static_cast<std::int32_t>(std::min(st.readerScroll, lc));
}
} // namespace gbx::apps::desktop_shell::views::rss_detail
