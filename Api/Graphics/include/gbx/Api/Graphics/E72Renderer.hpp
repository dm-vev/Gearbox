#pragma once

#include <cstdint>
#include <string_view>

#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/E72FontsData.hpp"
#include "gbx/Api/Graphics/E72IconsData.hpp"
#include "gbx/Api/Graphics/E72ThemesData.hpp"
#include "gbx/Api/Graphics/Rgb565Canvas.hpp"

namespace gbx::api::graphics::e72
{

enum class E72IconSize : std::uint8_t
{
    S44 = 0U,
    S32 = 1U,
    S16 = 2U,
    S24 = 3U,
};

enum class E72TextAlign : std::uint8_t
{
    Start = 0U,
    Center = 1U,
    End = 2U,
};

// Zero-heap Nokia E72 Symbian S60v3 FP2 rasterizer backed by DROM-baked assets.
// All coordinates are pixel-exact on a 320x240 RGB565 canvas.
class E72Renderer final
{
public:
    E72Renderer() = delete;

    [[nodiscard]] static constexpr ColorRgb565 C565(std::uint16_t raw) noexcept
    {
        return ColorRgb565::from_raw(raw);
    }

    [[nodiscard]] static ColorRgb565 Blend(ColorRgb565 dst, ColorRgb565 src,
                                           std::uint8_t alpha) noexcept;
    static void FillRect(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                         std::int32_t h, ColorRgb565 color) noexcept;
    static void FillRectAlpha(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                              std::int32_t h, ColorRgb565 color, std::uint8_t alpha) noexcept;
    static void FillRoundRect(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                              std::int32_t h, std::int32_t radius, ColorRgb565 color,
                              std::uint8_t alpha = 255U) noexcept;
    static void StrokeRoundRect(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                                std::int32_t w, std::int32_t h, std::int32_t radius,
                                ColorRgb565 color, std::uint8_t alpha = 255U) noexcept;
    static void FillRoundGradV(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                               std::int32_t h, std::int32_t radius, ColorRgb565 top,
                               ColorRgb565 bottom, std::uint8_t alpha = 255U) noexcept;
    static void DrawLine(Rgb565Canvas& canvas, std::int32_t x0, std::int32_t y0, std::int32_t x1,
                         std::int32_t y1, ColorRgb565 color, std::int32_t thickness = 1) noexcept;

    static void DrawIcon(Rgb565Canvas& canvas, E72IconId id, E72IconSize sizeSlot, std::int32_t x,
                         std::int32_t y, std::uint8_t alpha = 255U) noexcept;
    static void DrawIconScaled(Rgb565Canvas& canvas, E72IconId id, E72IconSize sizeSlot,
                               std::int32_t cx, std::int32_t cy, std::uint16_t scaleQ8,
                               std::uint8_t alpha = 255U) noexcept;
    static void DrawIconRotated(Rgb565Canvas& canvas, E72IconId id, E72IconSize sizeSlot,
                                std::int32_t cx, std::int32_t cy, std::uint16_t angleDeg,
                                std::uint8_t alpha = 255U) noexcept;

    [[nodiscard]] static std::int32_t CapHeight(E72FontFace face) noexcept;
    [[nodiscard]] static std::int32_t LineHeight(E72FontFace face) noexcept;
    [[nodiscard]] static std::int32_t MeasureText(std::string_view utf8, E72FontFace face) noexcept;
    static std::int32_t DrawText(Rgb565Canvas& canvas, std::int32_t x, std::int32_t baselineY,
                                 std::string_view utf8, ColorRgb565 color, E72FontFace face,
                                 std::int32_t maxWidth = 320, std::uint8_t alpha = 255U) noexcept;
    static void DrawTextCentered(Rgb565Canvas& canvas, std::int32_t centerX, std::int32_t baselineY,
                                 std::string_view utf8, ColorRgb565 color, E72FontFace face,
                                 std::int32_t maxWidth = 320, std::uint8_t alpha = 255U) noexcept;
    static void DrawTextRight(Rgb565Canvas& canvas, std::int32_t rightX, std::int32_t baselineY,
                              std::string_view utf8, ColorRgb565 color, E72FontFace face,
                              std::int32_t maxWidth = 320, std::uint8_t alpha = 255U) noexcept;
    static void DrawTextVertCentered(Rgb565Canvas& canvas, std::int32_t anchorX, std::int32_t boxY,
                                     std::int32_t boxH, std::string_view utf8, ColorRgb565 color,
                                     E72FontFace face, std::int32_t maxWidth = 320,
                                     E72TextAlign align = E72TextAlign::Start,
                                     std::uint8_t alpha = 255U) noexcept;
};

} // namespace gbx::api::graphics::e72
