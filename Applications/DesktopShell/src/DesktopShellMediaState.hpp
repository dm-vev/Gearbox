/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellMediaState.hpp
 *
 * Internal deck, playlist, and tab state for the desktop shell Media Player.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/MediaPlayer/MediaLiveAudioBinding.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views::media_detail
{

using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using media_player::MediaDeckModel;
using media_player::PlaybackState;
using media_player::RecorderState;

inline constexpr std::uint8_t kTabLibrary = 0U;
inline constexpr std::uint8_t kTabPlaying = 1U;
inline constexpr std::uint8_t kTabEq = 2U;
inline constexpr std::uint8_t kTabVoice = 3U;
inline constexpr std::uint8_t kTabCount = 4U;
inline constexpr std::size_t kMaxMemos = 4U;
inline constexpr std::uint64_t kSdFreeBytes = 64ULL * 1024ULL * 1024ULL;

struct LibraryCategory
{
    E72IconId icon;
    std::string_view label;
    std::string_view count;
};

struct TrackMeta
{
    std::string_view title;
    std::string_view artist;
    std::string_view albumMeta;
    std::uint32_t durationMs;
};

inline constexpr std::array<TrackMeta, 4U> kSeedTracks{{
    {"Last Light", "Mira Vale", "Echo Lake · FLAC 44.1 kHz", 258000U},
    {"Night Drift", "K. Sorensen", "Nordic FM · FLAC 48 kHz", 214000U},
    {"Symbian Horizon", "E72 Ensemble", "Zodium · MP3 320 kbps", 195000U},
    {"Relay Beacon", "Field Ops", "LoRa Sessions · WAV", 163000U},
}};

inline constexpr std::array<std::string_view, 6U> kPresetLabels{
    "Default preset", "Bass booster", "Classical", "Jazz", "Pop", "Rock"};
enum class LibraryPage : std::uint8_t
{
    Categories,
    Artists,
    Albums,
    Songs
};
inline constexpr std::array<std::string_view, 5U> kEqFreqLabels{"60 Hz", "230 Hz", "910 Hz",
                                                                "3.6 kHz", "14 kHz"};

struct MediaViewState
{
    MediaDeckModel deck{};
    std::uint8_t tab{kTabLibrary};
    std::uint8_t eqPreset{0U};
    std::uint8_t focusBand{0U};
    std::uint8_t volumePct{75U};
    std::uint8_t recBtnFocus{0U};
    std::uint8_t vuLevel{14U};
    std::array<std::int8_t, 5U> dbValues{6, 3, 0, 2, 4};
    std::uint32_t recElapsedMs{14000U};
    std::uint32_t recSeq{13U};
    std::uint32_t animTickMs{0U};
    std::uint64_t lastTickMs{0ULL};
    std::array<foundation::StaticString<24U>, kMaxMemos> memoNames{};
    std::array<std::uint32_t, kMaxMemos> memoDurationsMs{};
    std::size_t memoCount{0U};
    bool liveMode{false};
    media_player::MediaLiveAudioBinding* media{};
    bool editEq{}, confirmDelete{};
    LibraryPage page{}, filter{};
    std::array<std::size_t, MediaDeckModel::kMaxTracks> rows{};
    std::size_t rowCount{}, group{}, memoCursor{};
    foundation::Status error{}, libraryStatus{}, memoStatus{};

    const MediaDeckModel& CurrentDeck() const noexcept { return media ? media->Deck() : deck; }
    std::size_t FirstRow(std::size_t cursor) const noexcept
    {
        return cursor >= 6U ? cursor - 5U : 0U;
    }
    std::size_t FirstMemo() const noexcept { return memoCursor ? memoCursor - 1U : 0U; }
    std::size_t MemoCount() const noexcept { return media ? media->RecordingCount() : memoCount; }
};

void InitLiveMediaDeck(DesktopShell& sh, MediaViewState& st) noexcept;
void HandleLibraryInput(DesktopShell& sh, MediaViewState& st, const ShellInputEvent& ev) noexcept;
void HandlePlayingInput(MediaViewState& st, const ShellInputEvent& ev) noexcept;
void HandleEqInput(MediaViewState& st, const ShellInputEvent& ev) noexcept;
void HandleVoiceInput(MediaViewState& st, const ShellInputEvent& ev) noexcept;
bool MediaTouch(DesktopShell& sh, const api::input::TouchGestureEvent& gesture,
                std::uint64_t nowMs) noexcept;
void SeekTo(MediaViewState& st, std::uint32_t ms) noexcept;
void SetVolume(MediaViewState& st, std::uint8_t pct) noexcept;
void IdentifyPreset(MediaViewState& st) noexcept;
void SetBand(MediaViewState& st, std::uint8_t band, std::int8_t gain) noexcept;
void PushMemoRecord(MediaViewState& st, std::string_view label, std::uint32_t durMs) noexcept;
void BuildLibraryTabNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void BuildPlayingTabNodes(const MediaViewState& st, UiBuilder& b, NodeId body) noexcept;
void BuildEqTabNodes(const MediaViewState& st, UiBuilder& b, NodeId body) noexcept;
void BuildVoiceTabNodes(const MediaViewState& st, UiBuilder& b, NodeId body) noexcept;

} // namespace gbx::apps::desktop_shell::views::media_detail
