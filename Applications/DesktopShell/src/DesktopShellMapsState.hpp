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

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/OfflineMaps/MapTileViewer.hpp"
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

struct CustomPin
{
    foundation::StaticString<24U> name{};
    foundation::StaticString<32U> coords{};
    std::int16_t dx{0};
    std::int16_t dy{0};
};

struct MapsViewState
{
    MapTileViewer viewer{};
    std::uint8_t tab{kTabMap};
    std::int32_t panX{0};
    std::int32_t panY{0};
    std::uint16_t headingDeg{34U};
    std::uint32_t nextWpTag{1U};
    bool routeActive{true};
    bool topoLayer{false};
    bool popupOpen{false};
    bool liveMode{false};
    std::size_t popupCursor{0U};
    std::size_t customPinCount{0U};
    std::array<CustomPin, 4U> customPins{};
};

void BuildMapOrRouteNodes(const MapsViewState& st, UiBuilder& b, NodeId body) noexcept;
void BuildPinsTabNodes(const DesktopShell& shell, const MapsViewState& st, UiBuilder& b,
                       NodeId body) noexcept;
void BuildGpsTabNodes(const MapsViewState& st, UiBuilder& b, NodeId body) noexcept;

} // namespace gbx::apps::desktop_shell::views::maps_detail
