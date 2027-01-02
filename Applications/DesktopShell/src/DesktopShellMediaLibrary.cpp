/* Gearbox6 OS — DesktopShellMediaLibrary.cpp */
#include "DesktopShellMediaState.hpp"

namespace gbx::apps::desktop_shell::views::media_detail
{
namespace
{
using Page = LibraryPage;
using Key = ShellKey;
using File = media_player::MediaLibraryFile;
using Index = std::size_t;
constexpr std::array<std::string_view, 4U> categories{"Artists", "Albums", "All songs",
                                                      "Voice memos"};

std::string_view Group(const File& file, Page page) noexcept
{
    if (page == Page::Artists)
        return file.artist.empty() ? "Unknown artist" : file.artist.view();
    return file.album.empty() ? "Unknown album" : file.album.view();
}

void OpenPage(DesktopShell& sh, MediaViewState& st, Page page) noexcept
{
    sh.SetActiveCursor(0U);
    st.page = page;
    st.rowCount = 0;
    if (page == Page::Categories)
    {
        st.filter = page;
        st.rowCount = categories.size();
        return;
    }
    const auto& media = *st.media;
    for (Index i = 0; i < media.Deck().TrackCount(); ++i)
    {
        const auto& file = *media.SongAt(i);
        if (page == Page::Songs)
        {
            if (st.filter != Page::Categories &&
                Group(file, st.filter) != Group(*media.SongAt(st.group), st.filter))
                continue;
        }
        else
        {
            bool seen = false;
            for (Index j = 0; j < st.rowCount; ++j)
            {
                if (Group(file, page) == Group(*media.SongAt(st.rows[j]), page))
                    seen = true;
            }
            if (seen)
                continue;
        }
        st.rows[st.rowCount++] = i;
    }
}

void Activate(DesktopShell& sh, MediaViewState& st, Index cur) noexcept
{
    if (!st.liveMode)
    {
        st.tab = cur == 5 ? kTabVoice : kTabPlaying;
        if (st.tab == kTabPlaying)
            (void)st.deck.Play();
        return;
    }
    if (!st.media || cur >= st.rowCount)
        return;
    if (st.page == Page::Categories)
    {
        if (cur == 3U)
        {
            st.tab = kTabVoice;
            st.error = st.memoStatus;
            return;
        }
        return OpenPage(sh, st, cur == 0 ? Page::Artists : cur == 1 ? Page::Albums : Page::Songs);
    }
    if (st.page != Page::Songs)
    {
        st.filter = st.page;
        st.group = st.rows[cur];
        return OpenPage(sh, st, Page::Songs);
    }
    st.error = st.media->SelectTrack(st.rows[cur]);
    if (st.error.is_ok())
        st.error = st.media->PlayCurrent();
    if (st.error.is_ok())
        st.tab = kTabPlaying;
}

void DemoRows(const DesktopShell& shell, UiBuilder& b, NodeId body, NodeId list) noexcept
{
    const std::size_t cur = std::min<std::size_t>(shell.ActiveCursor(), 5U);
    static constexpr std::array<LibraryCategory, 6U> kE72Rows{{
        {E72IconId::Contacts, "Artists", ""},
        {E72IconId::Media, "Albums", ""},
        {E72IconId::Folder, "Playlists", ""},
        {E72IconId::Music, "All songs", ""},
        {E72IconId::Music, "Genres", ""},
        {E72IconId::Contacts, "Composers", ""},
    }};
    b.Tree().Node(list).padX = 2;
    for (std::size_t i = 0U; i < kE72Rows.size(); ++i)
    {
        const NodeId row = b.AddNode(list, UiNodeKind::ListRow, 30, UiSizeMode::Fixed);
        if (row != kInvalidNode)
        {
            auto& rn = b.Tree().Node(row);
            rn.wMode = UiSizeMode::Fixed, rn.fixedW = 307, rn.icon = kE72Rows[i].icon;
            rn.iconSize = E72IconSize::S24, rn.font = E72FontFace::Row17, rn.i0 = 0, rn.i1 = 1;
            rn.flags |= (i == cur) ? kFlagSelected : kFlagNone;
            b.SetTexts(row, kE72Rows[i].label, kE72Rows[i].count);
        }
    }
    AddAppScrollbar(b, body, 27, 182, 6U, 6U, 0U);
}

void LiveRow(UiBuilder& b, NodeId row, const MediaViewState& st, Index i) noexcept
{
    const auto& media = *st.media;
    std::array<char, 16> buf{};
    foundation::BufferWriter writer{buf};
    if (st.page == Page::Categories)
    {
        if (i == 3)
            writer.write_u64(st.MemoCount());
        if (i == 2)
            writer.write_u64(media.Deck().TrackCount());
        b.SetTexts(row, categories[i], writer.view());
        return;
    }
    const auto& file = *media.SongAt(st.rows[i]);
    if (st.page != Page::Songs)
        return b.SetTexts(row, Group(file, st.page));
    const auto sec = file.durationMs / 1000U;
    writer.write_u64(sec / 60U).write(sec % 60U < 10U ? ":0" : ":").write_u64(sec % 60U);
    b.SetTexts(row, file.title.view(), writer.view());
}

void Notice(UiBuilder& b, NodeId list, std::string_view text) noexcept
{
    const auto node = b.AddNode(list, UiNodeKind::Label, 30, UiSizeMode::Fixed);
    if (node != kInvalidNode)
        b.SetTexts(node, text);
}
} // namespace

void InitLiveMediaDeck(DesktopShell& sh, MediaViewState& st) noexcept
{
    st.liveMode = true;
    st.media = sh.LiveContext()->media;
    st.vuLevel = 0;
    st.recElapsedMs = 0;
    st.dbValues = {};
    if (!st.media)
        return;
    auto& media = *st.media;
    if (media.Deck().GetPlaybackState() == PlaybackState::Stopped)
        st.libraryStatus = media.ScanMusicLibrary();
    if (media.Deck().GetRecorderState() == RecorderState::Idle)
        st.memoStatus = media.ScanRecordings();
    st.volumePct = media.Deck().VolumePercent();
    for (Index i = 0; i < 5; ++i)
        st.dbValues[i] = media.EqBandDb(i);
    IdentifyPreset(st);
    OpenPage(sh, st, Page::Categories);
}

void HandleLibraryInput(DesktopShell& sh, MediaViewState& st, const ShellInputEvent& ev) noexcept
{
    if (ev.key == Key::Back)
    {
        if (st.page == Page::Categories)
            return sh.ReturnHome();
        return OpenPage(sh, st, st.page == Page::Songs ? st.filter : Page::Categories);
    }
    if (ev.key == Key::Up || ev.key == Key::Down)
        return StepCursor(sh, ev.key, st.liveMode ? st.rowCount : 6U);
    if (ev.key == Key::Right || ev.key == Key::Left)
    {
        st.tab = ev.key == Key::Right ? kTabPlaying : kTabVoice;
        return sh.SetActiveCursor(0);
    }
    if (ev.key == Key::Enter)
        Activate(sh, st, sh.ActiveCursor());
}

void BuildLibraryTabNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto& st = *shell.ActiveStateAs<MediaViewState>();
    const auto list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    if (list == kInvalidNode)
        return;
    b.Tree().Node(list).padY = 4;
    if (!st.liveMode)
        return DemoRows(shell, b, body, list);
    if (!st.media)
        return Notice(b, list, "Media service unavailable");
    const auto cur = shell.ActiveCursor();
    const auto first = st.FirstRow(cur);
    for (Index i = first; i < st.rowCount && i < first + 6U; ++i)
    {
        const auto row = b.AddNode(list, UiNodeKind::ListRow, 30, UiSizeMode::Fixed);
        if (row == kInvalidNode)
            break;
        auto& rn = b.Tree().Node(row);
        rn.icon = st.page == Page::Categories && i == 3U ? E72IconId::Notes : E72IconId::Music;
        rn.iconSize = E72IconSize::S24;
        rn.font = E72FontFace::Row17;
        rn.i1 = 1;
        if (i == cur)
            rn.flags |= kFlagSelected;
        LiveRow(b, row, st, i);
    }
    if (!st.libraryStatus.is_ok())
        Notice(b, list, "Cannot read /sd/music");
    else if (!st.media->Deck().TrackCount())
        Notice(b, list, "No tracks in /sd/music");
    if (st.rowCount > 6U)
        AddAppScrollbar(b, body, 28, 180, 6U, st.rowCount, first);
}
} // namespace gbx::apps::desktop_shell::views::media_detail
