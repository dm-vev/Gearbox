#pragma once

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

} // namespace detail

} // namespace gbx::api::user_interface::tree
