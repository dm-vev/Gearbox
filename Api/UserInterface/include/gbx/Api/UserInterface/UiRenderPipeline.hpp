/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiUserInterface
 * File:   UiRenderPipeline.hpp
 * Declarative UiTree overlays, widget data descriptors, and paint hooks.
 */
#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Graphics/Rgb565Canvas.hpp"
#include "gbx/Api/UserInterface/UiTree.hpp"

namespace gbx::api::user_interface::tree
{

// Zero-DRAM viewport callback descriptor passed via UiNode::userData when kFlagAccent is set.
struct PixelViewportCallback
{
    void (*draw)(const void* ctx, graphics::Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                 std::int32_t w, std::int32_t h) noexcept;
    const void* ctx;
};

struct TabStripData
{
    std::array<std::string_view, 4U> labels{};
    std::uint8_t count{0U};
    std::uint8_t active{0U};
};

struct ActionStripData
{
    std::array<std::string_view, 4U> chips{};
    std::uint8_t count{0U};
    std::int8_t active{-1};
};

// kind: 0 = MeshNode green/orange pin, 1 = Waypoint pin, 2 = GPS blue pulse.
struct MapPinItem
{
    std::int16_t dx{0};
    std::int16_t dy{0};
    std::uint8_t kind{0U};
    std::string_view label{};
};

struct MapRoutePoint
{
    std::int16_t x{0};
    std::int16_t y{0};
};

// mode: 0 = OSM SD Tile Map, 1 = Turn-by-Turn Route, 2 = Compass & GPS Telemetry.
struct MapOverlayData
{
    std::array<MapPinItem, 8U> pins{};
    std::uint8_t pinCount{0U};
    std::uint8_t routeBreaks{0U}; // Bit i starts a new segment at route[i].
    std::array<MapRoutePoint, 8U> route{};
    std::uint8_t routeCount{0U};
    bool gpsLocked{false};
    std::uint8_t sats{0U};
    std::uint8_t mode{0U};
    std::uint16_t headingDeg{34U};
    std::int16_t altM{156};
    std::uint16_t speedTenths{42U};
    std::string_view routeBanner{};
    std::string_view routeEta{};
    std::string_view sdBadge{"SD:/maps/osm z14"};
    std::string_view cacheSize{"148 MB"};
    std::array<std::string_view, 6U> telemetry{};
    // A missing reader selects the demo mosaic. A failed live read paints a blank row.
    bool (*readTileRow)(const void* ctx, std::uint8_t zoom, std::int32_t worldX,
                        std::int32_t worldY, std::uint16_t* dst, std::int32_t w) noexcept {nullptr};
    const void* tileCtx{nullptr};
};

struct CalendarEventItem
{
    std::uint8_t slot{0U};
    std::uint8_t span{1U};
    std::uint16_t color565{0x4BF6U};
    std::string_view title{};
    std::uint8_t day{0U};
};

struct CalendarOverlayData
{
    std::string_view dayLabel{};
    std::array<CalendarEventItem, 12U> events{};
    std::uint8_t eventCount{0U};
    std::uint8_t weekMode{0U};
    std::uint8_t activeDay{4U};
};

// mode: 0 = Calculator LCD + 5-col keypad, 1 = Stopwatch metallic readout + Start/Lap/Reset.
struct KeypadData
{
    std::array<std::string_view, 16U> keys{};
    std::uint8_t focus{0U};
    std::uint8_t keyCount{16U};
    std::uint8_t mode{0U};
    bool memoryActive{false};
    std::string_view expr{};
    std::string_view result{};
};

struct EqMeterData
{
    std::array<std::uint8_t, 5U> bands{};
    std::array<std::int8_t, 5U> dbValues{6, 3, 0, 2, 4};
    std::array<std::string_view, 5U> labels{"60 Hz", "230 Hz", "910 Hz", "3.6 kHz", "14 kHz"};
    std::string_view preset{"Preset: Bass booster"};
    std::uint8_t focusBand{0U};
};

// Unified zero-heap renderer translating a laid-out UiTree into RGB565 pixels.
class UiRenderPipeline final
{
public:
    UiRenderPipeline() = delete;

    static void Render(const UiTree& tree, graphics::Rgb565Canvas& canvas) noexcept;
    static void RenderRegion(const UiTree& tree, graphics::Rgb565Canvas& canvas,
                             const graphics::Rectangle& dirtyRect) noexcept;
};

namespace detail
{

[[nodiscard]] const graphics::e72::E72ThemePalette& PaletteFor(E72ThemeId id) noexcept;
void DrawWallpaper(graphics::Rgb565Canvas& canvas, E72ThemeId themeId) noexcept;
void DrawSelectionCard(graphics::Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                       std::int32_t w, std::int32_t h, const graphics::e72::E72ThemePalette& theme,
                       std::uint8_t alpha = 255U) noexcept;
void DrawBevelBox(graphics::Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                  std::int32_t h, std::int32_t radius, graphics::ColorRgb565 top,
                  graphics::ColorRgb565 bottom, graphics::ColorRgb565 border) noexcept;
void DrawDottedLine(graphics::Rgb565Canvas& canvas, std::int32_t x0, std::int32_t x1,
                    std::int32_t y, graphics::ColorRgb565 color) noexcept;
void DrawScrollbar(graphics::Rgb565Canvas& canvas, const graphics::e72::E72ThemePalette& theme,
                   std::int32_t x, std::int32_t y, std::int32_t h, std::size_t visible,
                   std::size_t total, std::size_t first) noexcept;

void PaintChromeNode(const UiTree& tree, const UiNode& node,
                     graphics::Rgb565Canvas& canvas) noexcept;
void PaintMenuNode(const UiTree& tree, const UiNode& node, graphics::Rgb565Canvas& canvas) noexcept;
void PaintAppNode(const UiTree& tree, const UiNode& node, graphics::Rgb565Canvas& canvas) noexcept;
void PaintViewportNode(const UiTree& tree, const UiNode& node,
                       graphics::Rgb565Canvas& canvas) noexcept;
void PaintExtraNode(const UiTree& tree, const UiNode& node,
                    graphics::Rgb565Canvas& canvas) noexcept;
void PaintE72EqMeter(const UiNode& node, graphics::Rgb565Canvas& canvas) noexcept;
void PaintE72MusicDeck(const UiTree& tree, const UiNode& node,
                       graphics::Rgb565Canvas& canvas) noexcept;
void PaintE72Keypad(const UiNode& node, graphics::Rgb565Canvas& canvas) noexcept;
void PaintMapNode(const UiTree& tree, const UiNode& node, graphics::Rgb565Canvas& canvas) noexcept;
void PaintChatCard(const UiTree& tree, const UiNode& node, graphics::Rgb565Canvas& canvas) noexcept;
void DrawPaperclipGlyph(graphics::Rgb565Canvas& canvas, std::int32_t x, std::int32_t y) noexcept;
void DrawRssBadgeGlyph(graphics::Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                       std::uint16_t idx) noexcept;

} // namespace detail

} // namespace gbx::api::user_interface::tree
