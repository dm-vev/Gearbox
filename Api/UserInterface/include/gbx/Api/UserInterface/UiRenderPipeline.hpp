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

// kind: 0 = MeshNode orange diamond, 1 = Waypoint green flag, 2 = GPS blue pulse.
struct MapPinItem
{
    std::int16_t dx{0};
    std::int16_t dy{0};
    std::uint8_t kind{0U};
    std::string_view label{};
};

struct MapOverlayData
{
    std::array<MapPinItem, 8U> pins{};
    std::uint8_t pinCount{0U};
    bool gpsLocked{false};
    std::uint8_t sats{0U};
};

struct CalendarEventItem
{
    std::uint8_t slot{0U};
    std::uint8_t span{1U};
    std::uint16_t color565{0x4BF6U};
    std::string_view title{};
};

struct CalendarOverlayData
{
    std::string_view dayLabel{};
    std::array<CalendarEventItem, 6U> events{};
    std::uint8_t eventCount{0U};
};

struct KeypadData
{
    std::array<std::string_view, 16U> keys{};
    std::uint8_t focus{0U};
};

struct EqMeterData
{
    std::array<std::uint8_t, 5U> bands{};
    std::array<std::string_view, 5U> labels{};
    std::string_view preset{};
};

// Unified zero-heap renderer translating a laid-out UiTree into RGB565 pixels.
class UiRenderPipeline final
{
public:
    UiRenderPipeline() = delete;

    static void Render(const UiTree& tree, graphics::Rgb565Canvas& canvas) noexcept;
};

namespace detail
{

[[nodiscard]] const graphics::e72::E72ThemePalette& PaletteFor(E72ThemeId id) noexcept;
void DrawWallpaper(graphics::Rgb565Canvas& canvas, E72ThemeId themeId) noexcept;
void DrawSelectionCard(graphics::Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                       std::int32_t w, std::int32_t h, const graphics::e72::E72ThemePalette& theme,
                       std::uint8_t alpha = 255U) noexcept;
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

} // namespace detail

} // namespace gbx::api::user_interface::tree
