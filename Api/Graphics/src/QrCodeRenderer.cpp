// Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
#include "gbx/Api/Graphics/QrCodeEncoder.hpp"
#include <algorithm>

namespace gbx::api::graphics
{
void QrCodeEncoder::Draw(Rgb565Canvas& canvas, const QrMatrix& qr, std::int32_t x, std::int32_t y,
                         std::int32_t scalePx, std::int32_t quietModules) noexcept
{
    if (qr.Empty() || scalePx <= 0)
    {
        return;
    }
    const std::int32_t q = std::max<std::int32_t>(quietModules, 0);
    const std::int32_t fullPx = (static_cast<std::int32_t>(qr.Size()) + (q * 2)) * scalePx;
    canvas.FillRect(Rectangle{static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
                              static_cast<std::uint16_t>(fullPx),
                              static_cast<std::uint16_t>(fullPx)},
                    ColorRgb565{0xFFFFU});
    const std::int32_t ox = x + (q * scalePx);
    const std::int32_t oy = y + (q * scalePx);
    const auto modSz = static_cast<std::uint16_t>(scalePx);
    for (std::uint8_t my = 0U; my < qr.Size(); ++my)
        for (std::uint8_t mx = 0U; mx < qr.Size(); ++mx)
            if (qr.GetModule(mx, my))
                canvas.FillRect(
                    Rectangle{
                        static_cast<std::int16_t>(ox + (static_cast<std::int32_t>(mx) * scalePx)),
                        static_cast<std::int16_t>(oy + (static_cast<std::int32_t>(my) * scalePx)),
                        modSz, modSz},
                    ColorRgb565{0x0000U});
}

} // namespace gbx::api::graphics
