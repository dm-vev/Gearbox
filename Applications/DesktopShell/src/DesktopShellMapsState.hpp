/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellMapsState.hpp
 *
 * Internal pan/zoom and overlay state for the desktop shell Offline Maps view.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/OfflineMaps/GpxTrackBrowser.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views::maps_detail
{

using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using offline_maps::MapTileViewer;

inline constexpr std::uint8_t kTabMap = 0U;
inline constexpr std::uint8_t kTabRoute = 1U;
inline constexpr std::uint8_t kTabPins = 2U;
inline constexpr std::uint8_t kTabGps = 3U;
inline constexpr std::uint8_t kTabCount = 4U;
inline constexpr std::size_t kVisiblePinRows = 4U;
inline constexpr std::int32_t kPanStepPx = 16;
inline constexpr std::int32_t kSeedLatE7 = 557558000;
inline constexpr std::int32_t kSeedLonE7 = 376173000;
inline constexpr std::uint8_t kSeedZoom = 14U;

inline constexpr std::array<std::string_view, 6U> kMapOptions{
    "Center GPS", "Toggle route", "Add waypoint", "Clear route", "Switch layer", "SD tile info"};

inline constexpr std::array<std::string_view, 6> kLiveOptions{
    "Center GPS", "Toggle route", "Add waypoint", "Clear route", "Browse GPX", "SD tile info"};
inline constexpr std::array<std::string_view, 5> kPinOptions{
    "Add waypoint", "Rename", "Move to center", "Delete", "Browse GPX"};

struct SeedPinItem
{
    E72IconId icon;
    std::string_view name;
    std::string_view distBearing;
    std::string_view coords;
    std::int16_t panX;
    std::int16_t panY;
};

inline constexpr std::array<SeedPinItem, 4U> kSeedPins{{
    {E72IconId::Folder, "Home Base", "420 m SW", "55.7531° N   37.6126° E", -24, 18},
    {E72IconId::Mesh, "Node K3PL (LoRa)", "1.4 km NE", "55.7647° N   37.6331° E", 48, -32},
    {E72IconId::Mesh, "Ridge Relay", "3.2 km NW", "55.7761° N   37.5812° E", -96, -24},
    {E72IconId::Maps, "Water Point", "860 m SE", "55.7503° N   37.6270° E", 36, 28},
}};

struct MapsViewState
{
    MapTileViewer local{};
    MapTileViewer* active{&local};
    MapTileViewer candidate{};
    offline_maps::IMapStorage* storage{};
    offline_maps::MapPinStorage pins{};
    offline_maps::GpxTrackBrowser browser{};
    offline_maps::GpxTrack track{};
    foundation::StaticString<32> cache{"Unavailable"};
    foundation::StaticString<23> draft{};
    std::string_view notice{};
    bool pinsReady{}, browsing{}, editing{}, confirmDelete{};
    std::uint32_t targetId{};
    [[nodiscard]] MapTileViewer& Viewer() noexcept { return *active; }
    [[nodiscard]] const MapTileViewer& Viewer() const noexcept { return *active; }
    std::uint8_t tab{kTabMap};
    std::int32_t panX{0};
    std::int32_t panY{0};
    std::uint16_t headingDeg{0U};

    bool routeActive{false};
    bool topoLayer{false};
    bool popupOpen{false};
    bool liveMode{false};
    bool hasTarget{false};
    std::int32_t targetLatE7{0};
    std::int32_t targetLonE7{0};
    foundation::StaticString<24U> targetName{};
    std::size_t popupCursor{0U};
    [[nodiscard]] std::span<const std::string_view> Options() const noexcept
    {
        if (!liveMode)
            return kMapOptions;
        if (tab == kTabPins)
            return kPinOptions;
        return kLiveOptions;
    }
};

bool MapListTouch(DesktopShell& shell, MapsViewState& st, bool tap, int x, int y,
                  std::uint64_t now) noexcept;
void RefreshCache(MapsViewState& st) noexcept;
void BrowseTracks(DesktopShell& shell, MapsViewState& st) noexcept;
void HandleMapDialog(DesktopShell& shell, MapsViewState& st, const ShellInputEvent& ev) noexcept;
void BuildMapDialog(const DesktopShell& shell, const MapsViewState& st, UiBuilder& b,
                    NodeId body) noexcept;
void PinAction(DesktopShell& shell, MapsViewState& st, std::size_t action) noexcept;
void HandlePinsInput(DesktopShell& shell, MapsViewState& st, const ShellInputEvent& ev) noexcept;
void ProjectPin(const MapTileViewer& view, MapOverlayData& overlay, std::int32_t lat,
                std::int32_t lon, std::uint8_t kind, std::string_view label) noexcept;
void PopulateTrack(const MapsViewState& st, MapOverlayData& overlay) noexcept;

inline void WriteCoordPart(foundation::BufferWriter& w, std::int32_t valE7, char posH,
                           char negH) noexcept
{
    const bool neg = (valE7 < 0);
    const std::int64_t a = neg ? -static_cast<std::int64_t>(valE7) : valE7;
    const auto frac = static_cast<std::uint64_t>((a / 1000LL) % 10000LL);
    const char h = neg ? negH : posH;
    w.write_u64(static_cast<std::uint64_t>(a / 10000000LL))
        .write(frac < 10ULL ? ".000" : (frac < 100ULL ? ".00" : (frac < 1000ULL ? ".0" : ".")))
        .write_u64(frac)
        .write("° ")
        .write(h == 'N' ? "N" : (h == 'S' ? "S" : (h == 'E' ? "E" : "W")));
}

inline void PopulateLiveRoute(const MapsViewState& st, ViewScratch& sc) noexcept
{
    if (!st.routeActive || !st.hasTarget)
    {
        sc.mapOverlay.routeCount = 0U;
        sc.mapOverlay.routeBanner = "No active route";
        sc.mapOverlay.routeEta = "Select a pin to navigate";
        return;
    }
    const double dLatM =
        static_cast<double>(st.targetLatE7 - st.Viewer().GetCenterLatE7()) * 0.011132;
    const double latRad = static_cast<double>(st.Viewer().GetCenterLatE7()) * 1e-7 * 0.0174532925;
    const double r2 = latRad * latRad;
    const double cosLat = 1.0 - r2 * (0.5 - r2 * (0.04166667 - r2 * 0.00138889));
    const double dLonM =
        (static_cast<double>(st.targetLonE7) - st.Viewer().GetCenterLonE7()) * 0.011132 * cosLat;
    const double sq = dLatM * dLatM + dLonM * dLonM;
    double rt = sq > 1.0 ? sq * 0.5 : (sq > 0.0 ? 1.0 : 0.0);
    for (int i = 0; i < 16 && rt > 0.0; ++i)
    {
        rt = 0.5 * (rt + sq / rt);
    }
    const auto distM = static_cast<std::uint64_t>(rt);
    static constexpr std::array<std::string_view, 8U> kDir{"N", "NE", "E", "SE",
                                                           "S", "SW", "W", "NW"};
    const double ax = dLonM < 0.0 ? -dLonM : dLonM, ay = dLatM < 0.0 ? -dLatM : dLatM;
    const std::size_t oct =
        (ay >= ax * 2.41421356)
            ? (dLatM >= 0.0 ? 0U : 4U)
            : ((ax >= ay * 2.41421356)
                   ? (dLonM >= 0.0 ? 2U : 6U)
                   : (dLatM >= 0.0 ? (dLonM >= 0.0 ? 1U : 7U) : (dLonM >= 0.0 ? 3U : 5U)));
    sc.mapOverlay.routeCount = 2U;
    sc.mapOverlay.route[0U] = {160, 96};
    sc.mapOverlay.route[1U] = {
        static_cast<std::int16_t>(std::clamp<int>(160 + static_cast<int>(dLonM / 10.0), 30, 290)),
        static_cast<std::int16_t>(std::clamp<int>(96 - static_cast<int>(dLatM / 10.0), 36, 168))};
    std::array<char, 40U> b1{}, b2{};
    (void)sc.labels[5U].assign(
        foundation::BufferWriter{b1}.write("Direct -> ").write(st.targetName.view()).view());
    foundation::BufferWriter w2{b2};
    (distM >= 1000ULL) ? w2.write_u64(distM / 1000ULL)
                             .write(".")
                             .write_u64((distM % 1000ULL) / 100ULL)
                             .write(" km")
                       : w2.write_u64(distM).write(" m");
    (void)sc.labels[6U].assign(w2.write(" · ").write(kDir[oct]).view());
    sc.mapOverlay.routeBanner = sc.labels[5U].view();
    sc.mapOverlay.routeEta = sc.labels[6U].view();
}

void BuildMapOrRouteNodes(const MapsViewState& st, UiBuilder& b, NodeId body) noexcept;
void BuildPinsTabNodes(const DesktopShell& shell, const MapsViewState& st, UiBuilder& b,
                       NodeId body) noexcept;
void BuildGpsTabNodes(const MapsViewState& st, UiBuilder& b, NodeId body) noexcept;

} // namespace gbx::apps::desktop_shell::views::maps_detail
