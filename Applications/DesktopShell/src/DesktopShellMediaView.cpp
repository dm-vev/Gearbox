#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

#include "gbx/Applications/MediaPlayer/MediaDeckModel.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using api::graphics::e72::E72FontFace;
using api::graphics::e72::E72IconId;
using api::graphics::e72::E72IconSize;
using api::user_interface::tree::kFlagDarkBg;
using api::user_interface::tree::kFlagSelected;
using api::user_interface::tree::kInvalidNode;
using media_player::MediaDeckModel;
using media_player::PlaybackState;
using media_player::RecorderState;
using media_player::RepeatMode;

constexpr std::uint8_t kTabPlayer = 0U, kTabEq = 1U, kTabRec = 2U;
constexpr std::size_t kVisibleTracks = 3U, kMaxMemos = 4U;
constexpr std::uint64_t kSdFreeBytes = 64ULL * 1024ULL * 1024ULL;
constexpr std::array<std::string_view, 5U> kPresetNames{"Flat", "Bass", "Rock", "Vocal", "Night"};
constexpr std::array<std::string_view, 5U> kEqFreqs{"60", "230", "910", "3k", "14k"};
constexpr std::array<std::array<std::uint8_t, 5U>, 5U> kEqCurves{
    {{4, 4, 4, 4, 4}, {7, 6, 4, 3, 3}, {6, 4, 3, 5, 7}, {3, 4, 7, 6, 4}, {2, 4, 5, 3, 2}}};

struct MediaViewState
{
    MediaDeckModel deck{};
    std::uint8_t tab{kTabPlayer};
    std::uint8_t eqPreset{0U};
    std::uint8_t volumePct{75U};
    std::uint32_t recElapsedMs{0U};
    std::uint32_t recCount{2U};
    std::uint32_t animTickMs{0U};
    std::uint64_t lastTickMs{0ULL};
    std::array<foundation::StaticString<24U>, kMaxMemos> memoNames{};
    std::array<std::uint32_t, kMaxMemos> memoDurationsMs{};
    std::size_t memoCount{0U};
};

void WriteMmSs(foundation::BufferWriter& w, std::uint32_t ms) noexcept
{
    const std::uint32_t sec = ms / 1000U, m = sec / 60U, s = sec % 60U;
    w.write(m < 10U ? "0" : "").write_u64(m).write(s < 10U ? ":0" : ":").write_u64(s);
}

void AddBar(UiBuilder& b, NodeId parent, std::int16_t h, std::int32_t val,
            std::int32_t maxVal) noexcept
{
    if (const NodeId bar = b.AddNode(parent, UiNodeKind::ProgressBar, h, UiSizeMode::Fixed);
        bar != kInvalidNode)
    {
        b.Tree().Node(bar).i0 = val;
        b.Tree().Node(bar).i1 = std::max<std::int32_t>(maxVal, 1);
    }
}

void AddMediaRow(UiBuilder& b, NodeId parent, E72IconId icon, std::string_view title,
                 std::uint32_t durMs, bool selected) noexcept
{
    const NodeId row = b.AddNode(parent, UiNodeKind::ListRow, 31, UiSizeMode::Fixed);
    if (row == kInvalidNode)
        return;
    auto& rn = b.Tree().Node(row);
    rn.icon = icon;
    rn.iconSize = E72IconSize::S16;
    rn.font = E72FontFace::Grid14;
    rn.i0 = rn.i1 = 1;
    rn.flags |= selected ? kFlagSelected : kFlagDarkBg;
    std::array<char, 16U> durBuf{};
    foundation::BufferWriter dw{durBuf};
    WriteMmSs(dw, durMs);
    b.SetTexts(row, title, dw.view());
}

[[nodiscard]] std::string_view RepeatText(RepeatMode mode, bool chip) noexcept
{
    if (mode == RepeatMode::Track)
        return chip ? "Rep:1" : "Track";
    if (mode == RepeatMode::All)
        return chip ? "Rep:All" : "All";
    return chip ? "Rep:Off" : "Off";
}

void PushMemoRecord(MediaViewState& st, std::string_view label, std::uint32_t durMs) noexcept
{
    if (st.memoCount == kMaxMemos)
    {
        std::copy(st.memoNames.begin() + 1, st.memoNames.end(), st.memoNames.begin());
        std::copy(st.memoDurationsMs.begin() + 1, st.memoDurationsMs.end(),
                  st.memoDurationsMs.begin());
        --st.memoCount;
    }
    (void)st.memoNames[st.memoCount].assign(label);
    st.memoDurationsMs[st.memoCount++] = durMs;
}

void StartFreshRecording(MediaViewState& st) noexcept
{
    if (st.deck.GetRecorderState() != RecorderState::Idle)
    {
        PushMemoRecord(st, st.deck.ActiveMemoLabel(), st.recElapsedMs);
        (void)st.deck.StopRecording();
    }
    ++st.recCount;
    std::array<char, 24U> buf{};
    foundation::BufferWriter lw{buf};
    lw.write("Memo-").write(st.recCount < 10U ? "0" : "").write_u64(st.recCount);
    st.recElapsedMs = 0U;
    (void)st.deck.StartRecording(lw.view(), kSdFreeBytes);
}

void JumpDeckToTrack(MediaDeckModel& deck, std::size_t target) noexcept
{
    while (deck.CurrentTrackIndex() < target && deck.NextTrack().is_ok())
    {
    }
    while (deck.CurrentTrackIndex() > target)
    {
        (void)deck.SeekMs(0U);
        if (!deck.PreviousTrack().is_ok())
            break;
    }
}

void BuildPlayerTabNodes(const DesktopShell& shell, const MediaViewState& st, UiBuilder& b,
                         NodeId body) noexcept
{
    AddTabStrip(b, body, {"Player", "EQ", "Rec"}, kTabPlayer);
    const auto curTrack = st.deck.CurrentTrack();
    const std::string_view title = curTrack.has_value() ? curTrack.value().title.view() : "Empty";
    const std::uint32_t durMs = curTrack.has_value() ? curTrack.value().durationMs : 1U;
    const std::uint32_t posMs = st.deck.PositionMs();
    const bool playing = (st.deck.GetPlaybackState() == PlaybackState::Playing);
    if (const NodeId card = b.AddNode(body, UiNodeKind::MusicDeckCard, 48, UiSizeMode::Fixed);
        card != kInvalidNode)
    {
        std::array<char, 40U> metaBuf{};
        foundation::BufferWriter mw{metaBuf};
        WriteMmSs(mw, posMs);
        mw.write(" / ");
        WriteMmSs(mw, durMs);
        mw.write(playing ? "  PLAY" : "  PAUSE");
        b.SetTexts(card, title, mw.view());
    }
    AddBar(b, body, 8, static_cast<std::int32_t>(posMs), static_cast<std::int32_t>(durMs));
    AddActionStrip(
        b, body,
        {"Prev", playing ? "Pause" : "Play", "Next", RepeatText(st.deck.GetRepeatMode(), true)});
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    const std::size_t count = st.deck.TrackCount();
    const std::size_t cur = (count > 0U) ? std::min(shell.ActiveCursor(), count - 1U) : 0U;
    const std::size_t first = (cur >= kVisibleTracks) ? (cur - kVisibleTracks + 1U) : 0U;
    for (std::size_t r = 0U; r < kVisibleTracks && (first + r) < count; ++r)
    {
        const std::size_t idx = first + r;
        if (const auto tr = st.deck.TrackAt(idx); tr.has_value())
            AddMediaRow(b, paper, E72IconId::Music, tr.value().title.view(), tr.value().durationMs,
                        idx == cur);
    }
}

void BuildEqTabNodes(const MediaViewState& st, UiBuilder& b, NodeId body) noexcept
{
    AddTabStrip(b, body, {"Player", "EQ", "Rec"}, kTabEq);
    if (const NodeId eqNode = b.AddNode(body, UiNodeKind::EqMeter, 114, UiSizeMode::Fixed);
        eqNode != kInvalidNode)
    {
        auto& sc = SharedScratch();
        sc.eq = {};
        const bool play = (st.deck.GetPlaybackState() == PlaybackState::Playing);
        const std::uint32_t ph = st.animTickMs / 180U;
        for (std::size_t i = 0U; i < 5U; ++i)
        {
            std::int32_t lvl = static_cast<std::int32_t>(kEqCurves[st.eqPreset][i]);
            const auto m =
                static_cast<std::int32_t>((ph + static_cast<std::uint32_t>(i * 2U)) % 4U);
            if (play)
                lvl += (m == 0) ? -1 : ((m == 2) ? 1 : 0);
            sc.eq.bands[i] = static_cast<std::uint8_t>(std::clamp<std::int32_t>(lvl, 1, 8));
            sc.eq.labels[i] = kEqFreqs[i];
        }
        (void)sc.labels[0U].assign("Preset: ");
        (void)sc.labels[0U].append(kPresetNames[st.eqPreset]);
        sc.eq.preset = sc.labels[0U].view();
        b.Tree().Node(eqNode).userData = &sc.eq;
    }
    AddBar(b, body, 8, static_cast<std::int32_t>(st.volumePct), 100);
    std::array<char, 16U> volBuf{};
    foundation::BufferWriter vw{volBuf};
    vw.write_u64(st.volumePct).write_char('%');
    AddInfoRow(b, body, "Volume", vw.view());
    AddInfoRow(b, body, "Repeat", RepeatText(st.deck.GetRepeatMode(), false));
}

void BuildRecTabNodes(const MediaViewState& st, UiBuilder& b, NodeId body) noexcept
{
    AddTabStrip(b, body, {"Player", "EQ", "Rec"}, kTabRec);
    const RecorderState rs = st.deck.GetRecorderState();
    const std::string_view badge = (rs == RecorderState::Recording)
                                       ? "REC"
                                       : ((rs == RecorderState::Paused) ? "PAUSED" : "IDLE");
    if (const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 24, UiSizeMode::Fixed);
        hdr != kInvalidNode)
    {
        b.Tree().Node(hdr).icon = E72IconId::Media;
        b.SetTexts(hdr, "Voice Recorder", badge);
    }
    std::array<char, 20U> timerBuf{};
    foundation::BufferWriter tw{timerBuf};
    WriteMmSs(tw, st.recElapsedMs);
    AddInfoRow(b, body, "Elapsed", tw.view());
    AddBar(b, body, 10, static_cast<std::int32_t>(st.deck.CurrentLevel()), 1000);
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    const std::size_t vis = std::min<std::size_t>(st.memoCount, 3U);
    for (std::size_t r = 0U; r < vis; ++r)
    {
        const std::size_t idx = (st.memoCount - vis) + r;
        AddMediaRow(b, paper, E72IconId::Media, st.memoNames[idx].view(), st.memoDurationsMs[idx],
                    false);
    }
    AddActionStrip(b, body, {"Enter:Rec/Stop", "r:New"});
}

void HandlePlayerInput(DesktopShell& shell, MediaViewState& st, const ShellInputEvent& ev) noexcept
{
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
        return StepCursor(shell, ev.key, st.deck.TrackCount());
    if (ev.key == ShellKey::Enter)
    {
        if (const std::size_t cur = shell.ActiveCursor(); cur != st.deck.CurrentTrackIndex())
        {
            JumpDeckToTrack(st.deck, cur);
            return static_cast<void>(st.deck.Play());
        }
        return static_cast<void>((st.deck.GetPlaybackState() == PlaybackState::Playing)
                                     ? st.deck.Pause()
                                     : st.deck.Play());
    }
    if (ev.key == ShellKey::Right || ev.key == ShellKey::Left)
    {
        (void)((ev.key == ShellKey::Right) ? st.deck.NextTrack() : st.deck.PreviousTrack());
        shell.SetActiveCursor(st.deck.CurrentTrackIndex());
    }
    else if (ev.key == ShellKey::Char && (ev.ascii == 'r' || ev.ascii == 'R'))
        st.deck.SetRepeatMode(static_cast<RepeatMode>(
            (static_cast<std::uint8_t>(st.deck.GetRepeatMode()) + 1U) % 3U));
}

void HandleEqInput(MediaViewState& st, const ShellInputEvent& ev) noexcept
{
    if (ev.key == ShellKey::Right || ev.key == ShellKey::Left)
        st.eqPreset =
            static_cast<std::uint8_t>((st.eqPreset + (ev.key == ShellKey::Right ? 1U : 4U)) % 5U);
    else if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        const std::int32_t next =
            static_cast<std::int32_t>(st.volumePct) + (ev.key == ShellKey::Up ? 5 : -5);
        st.volumePct = static_cast<std::uint8_t>(std::clamp<std::int32_t>(next, 0, 100));
        st.deck.SetVolume(st.volumePct);
    }
}

void HandleRecInput(MediaViewState& st, const ShellInputEvent& ev) noexcept
{
    if (ev.key == ShellKey::Char && (ev.ascii == 'r' || ev.ascii == 'R'))
        return StartFreshRecording(st);
    if (ev.key != ShellKey::Enter)
        return;
    const RecorderState rs = st.deck.GetRecorderState();
    if (rs == RecorderState::Recording)
    {
        PushMemoRecord(st, st.deck.ActiveMemoLabel(), st.recElapsedMs);
        (void)st.deck.StopRecording();
    }
    else
        (rs == RecorderState::Idle) ? StartFreshRecording(st)
                                    : (void)st.deck.ResumeRecording(kSdFreeBytes);
}

} // namespace

void InitMediaView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    auto* st = shell.EmplaceActiveState<MediaViewState>();
    st->lastTickMs = nowMs;
    (void)st->deck.EnqueueTrack("01. Gearbox Boot Chime", "/sd/audio/boot.wav", 92000U);
    (void)st->deck.EnqueueTrack("02. LoRa Night Drift", "/sd/audio/drift.wav", 184000U);
    (void)st->deck.EnqueueTrack("03. Symbian Horizon", "/sd/audio/horizon.wav", 215000U);
    (void)st->deck.EnqueueTrack("04. T-Deck Ambient", "/sd/audio/ambient.wav", 163000U);
    (void)st->deck.EnqueueTrack("05. Relay Beacon", "/sd/audio/beacon.wav", 128000U);
    st->deck.SetVolume(st->volumePct);
    (void)st->deck.Play();
    PushMemoRecord(*st, "Memo-01", 14000U);
    PushMemoRecord(*st, "Memo-02", 27000U);
    shell.SetActiveCursor(0U);
}

void HandleMediaInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t) noexcept
{
    auto* st = shell.ActiveStateAs<MediaViewState>();
    if (st == nullptr)
        return;
    if (ev.key == ShellKey::Tab)
        st->tab = static_cast<std::uint8_t>((st->tab + 1U) % 3U);
    else if (st->tab == kTabPlayer)
        HandlePlayerInput(shell, *st, ev);
    else
        (st->tab == kTabEq) ? HandleEqInput(*st, ev) : HandleRecInput(*st, ev);
}

void TickMediaView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    auto* st = shell.ActiveStateAs<MediaViewState>();
    if (st == nullptr)
        return;
    const std::uint64_t raw = (nowMs > st->lastTickMs) ? (nowMs - st->lastTickMs) : 16ULL;
    st->lastTickMs = nowMs;
    const auto dt = static_cast<std::uint32_t>(std::min<std::uint64_t>(raw, 200ULL));
    st->animTickMs += dt;
    st->deck.AdvanceMs(dt);
    if (st->deck.GetRecorderState() == RecorderState::Recording)
    {
        st->recElapsedMs += dt;
        const auto lvl = static_cast<std::uint16_t>(220U + ((st->animTickMs * 7U + 131U) % 680U));
        (void)st->deck.FeedAudioLevel(lvl, dt, kSdFreeBytes);
    }
}

void BuildMediaNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = shell.ActiveStateAs<MediaViewState>();
    if (st == nullptr)
        return;
    if (st->tab == kTabPlayer)
        return BuildPlayerTabNodes(shell, *st, b, body);
    (st->tab == kTabEq) ? BuildEqTabNodes(*st, b, body) : BuildRecTabNodes(*st, b, body);
}

} // namespace gbx::apps::desktop_shell::views
