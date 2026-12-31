/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiGraphics
 * File:   QrCodeEncoder.cpp
 *
 * Freestanding ISO/IEC 18004 Byte-mode ECC-L QR Code encoder (Versions 1..5)
 * with GF(256) Reed-Solomon parity, 8-mask penalty selection, and RGB565 draw.
 */

#include "gbx/Api/Graphics/QrCodeEncoder.hpp"

#include <algorithm>
#include <array>

namespace gbx::api::graphics
{
namespace
{

struct VersionSpec
{
    std::uint8_t version;
    std::uint8_t maxBytes;
    std::uint8_t dataCodewords;
    std::uint8_t ecCodewords;
    std::uint8_t alignCenter; // 0 = none (V1).
};

// Single RS block for all ECC Level L versions 1..5 (ISO/IEC 18004 Table 9).
constexpr std::array<VersionSpec, 5U> kVersions{{
    {1U, 17U, 19U, 7U, 0U},
    {2U, 32U, 34U, 10U, 18U},
    {3U, 53U, 55U, 15U, 22U},
    {4U, 78U, 80U, 20U, 26U},
    {5U, 106U, 108U, 26U, 30U},
}};

[[nodiscard]] const VersionSpec* SelectVersion(std::size_t byteCount) noexcept
{
    if (byteCount == 0U || byteCount > QrCodeEncoder::kMaxPayloadBytes)
    {
        return nullptr;
    }
    for (const auto& v : kVersions)
    {
        if (byteCount <= v.maxBytes)
        {
            return &v;
        }
    }
    return nullptr;
}

[[nodiscard]] std::uint8_t GfMul(std::uint8_t a, std::uint8_t b) noexcept
{
    std::uint8_t res = 0U;
    for (int i = 0; i < 8; ++i)
    {
        if ((b & 1U) != 0U)
        {
            res ^= a;
        }
        const bool hi = (a & 0x80U) != 0U;
        a = static_cast<std::uint8_t>(a << 1U);
        if (hi)
        {
            a ^= 0x1DU; // x^8 + x^4 + x^3 + x^2 + 1 (0x11D)
        }
        b >>= 1U;
    }
    return res;
}

void ComputeReedSolomon(std::span<const std::uint8_t> data, std::uint8_t ecLen,
                        std::span<std::uint8_t> outEc) noexcept
{
    std::array<std::uint8_t, 28U> gen{};
    gen[ecLen - 1U] = 1U;
    std::uint8_t root = 1U;
    for (std::uint8_t i = 0U; i < ecLen; ++i, root = GfMul(root, 0x02U))
        for (std::uint8_t j = 0U; j < ecLen; ++j)
            gen[j] = static_cast<std::uint8_t>(GfMul(gen[j], root) ^
                                               (((j + 1U) < ecLen) ? gen[j + 1U] : 0U));
    std::fill_n(outEc.data(), ecLen, std::uint8_t{0U});
    for (const std::uint8_t byte : data)
    {
        const auto factor = static_cast<std::uint8_t>(byte ^ outEc[0U]);
        for (std::uint8_t j = 0U; (j + 1U) < ecLen; ++j)
            outEc[j] = static_cast<std::uint8_t>(outEc[j + 1U] ^ GfMul(gen[j], factor));
        outEc[ecLen - 1U] = GfMul(gen[ecLen - 1U], factor);
    }
}

void BuildCodewords(std::string_view text, const VersionSpec& spec,
                    std::array<std::uint8_t, 134U>& outCw) noexcept
{
    outCw.fill(0U);
    std::size_t bitPos = 0U;
    auto pushBits = [&](std::uint32_t val, int count) noexcept
    {
        for (int i = count - 1; i >= 0; --i)
        {
            if (((val >> i) & 1U) != 0U)
            {
                const std::size_t byteIdx = bitPos >> 3U;
                const auto shift = static_cast<std::uint8_t>(7U - (bitPos & 7U));
                outCw[byteIdx] = static_cast<std::uint8_t>(outCw[byteIdx] | (1U << shift));
            }
            ++bitPos;
        }
    };
    pushBits(0b0100U, 4); // Byte mode.
    pushBits(static_cast<std::uint32_t>(text.size()), 8);
    for (const char ch : text)
    {
        pushBits(static_cast<std::uint8_t>(ch), 8);
    }
    const std::size_t dataBits = static_cast<std::size_t>(spec.dataCodewords) * 8U;
    pushBits(0U, static_cast<int>(std::min<std::size_t>(4U, dataBits - bitPos)));
    while ((bitPos & 7U) != 0U) pushBits(0U, 1);
    std::uint8_t padByte = 0xECU;
    while (bitPos < dataBits)
    {
        pushBits(padByte, 8);
        padByte = (padByte == 0xECU) ? 0x11U : 0xECU;
    }
    ComputeReedSolomon(std::span<const std::uint8_t>{outCw.data(), spec.dataCodewords},
                       spec.ecCodewords,
                       std::span<std::uint8_t>{outCw.data() + spec.dataCodewords, spec.ecCodewords});
}

void DrawFinder(QrMatrix& qr, QrMatrix& isFunc, int cx, int cy) noexcept
{
    for (int dy = -4; dy <= 4; ++dy)
        for (int dx = -4; dx <= 4; ++dx)
        {
            const int x = cx + dx, y = cy + dy;
            if (x < 0 || y < 0 || x >= qr.size || y >= qr.size)
                continue;
            const int dist = std::max(std::abs(dx), std::abs(dy));
            qr.SetModule(static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y),
                         dist != 2 && dist != 4);
            isFunc.SetModule(static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y), true);
        }
}

void DrawFormatBits(QrMatrix& qr, QrMatrix& isFunc, std::uint8_t mask) noexcept
{
    const std::uint32_t data = (0b01U << 3U) | (mask & 7U); // ECC Level L = 01
    std::uint32_t rem = data;
    for (int i = 0; i < 10; ++i)
    {
        rem = (rem << 1U) ^ (((rem >> 9U) & 1U) * 0x537U);
    }
    const std::uint32_t bits = ((data << 10U) | rem) ^ 0x5412U;
    auto bit = [&](int i) noexcept { return ((bits >> i) & 1U) != 0U; };
    auto setF = [&](int x, int y, bool d) noexcept
    {
        qr.SetModule(static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y), d);
        isFunc.SetModule(static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y), true);
    };
    const int n = qr.size;
    for (int i = 0; i <= 5; ++i)
        setF(8, i, bit(i));
    setF(8, 7, bit(6));
    setF(8, 8, bit(7));
    setF(7, 8, bit(8));
    for (int i = 9; i < 15; ++i)
        setF(14 - i, 8, bit(i));
    for (int i = 0; i < 8; ++i)
        setF(n - 1 - i, 8, bit(i));
    for (int i = 8; i < 15; ++i)
        setF(8, n - 15 + i, bit(i));
    setF(8, n - 8, true); // Dark module.
}

void DrawFunctionPatterns(QrMatrix& qr, QrMatrix& isFunc, const VersionSpec& spec) noexcept
{
    const int n = qr.size;
    for (int i = 0; i < n; ++i)
    {
        qr.SetModule(6U, static_cast<std::uint8_t>(i), (i & 1) == 0);
        isFunc.SetModule(6U, static_cast<std::uint8_t>(i), true);
        qr.SetModule(static_cast<std::uint8_t>(i), 6U, (i & 1) == 0);
        isFunc.SetModule(static_cast<std::uint8_t>(i), 6U, true);
    }
    DrawFinder(qr, isFunc, 3, 3);
    DrawFinder(qr, isFunc, n - 4, 3);
    DrawFinder(qr, isFunc, 3, n - 4);
    if (spec.alignCenter != 0U)
        for (int dy = -2; dy <= 2; ++dy)
            for (int dx = -2; dx <= 2; ++dx)
                qr.SetModule(static_cast<std::uint8_t>(spec.alignCenter + dx),
                             static_cast<std::uint8_t>(spec.alignCenter + dy),
                             std::max(std::abs(dx), std::abs(dy)) != 1),
                    isFunc.SetModule(static_cast<std::uint8_t>(spec.alignCenter + dx),
                                     static_cast<std::uint8_t>(spec.alignCenter + dy), true);
    DrawFormatBits(qr, isFunc, 0U);
}

void PlaceDataBits(QrMatrix& qr, const QrMatrix& isFunc, const std::array<std::uint8_t, 134U>& cw,
                   std::size_t totalCw) noexcept
{
    std::size_t bitIdx = 0U, totalBits = totalCw * 8U;
    const int n = qr.size;
    for (int right = n - 1; right >= 1; right -= 2)
    {
        if (right == 6) right = 5;
        for (int vert = 0; vert < n; ++vert)
        {
            const int y = (((right + 1) & 2) == 0) ? (n - 1 - vert) : vert;
            for (int j = 0; j < 2; ++j)
            {
                const auto x = static_cast<std::uint8_t>(right - j);
                const auto yu = static_cast<std::uint8_t>(y);
                if (!isFunc.GetModule(x, yu) && bitIdx < totalBits)
                    qr.SetModule(x, yu, ((cw[bitIdx >> 3U] >> (7U - (bitIdx & 7U))) & 1U) != 0U),
                        ++bitIdx;
            }
        }
    }
}

[[nodiscard]] bool MaskBit(std::uint8_t mask, int x, int y) noexcept
{
    switch (mask)
    {
    case 0U: return ((x + y) & 1) == 0;
    case 1U: return (y & 1) == 0;
    case 2U: return (x % 3) == 0;
    case 3U: return ((x + y) % 3) == 0;
    case 4U: return (((y / 2) + (x / 3)) & 1) == 0;
    case 5U: return (((x * y) % 2) + ((x * y) % 3)) == 0;
    case 6U: return ((((x * y) % 2) + ((x * y) % 3)) & 1) == 0;
    default: return ((((x + y) % 2) + ((x * y) % 3)) & 1) == 0;
    }
}

void ApplyMask(QrMatrix& qr, const QrMatrix& isFunc, std::uint8_t mask) noexcept
{
    for (std::uint8_t y = 0U; y < qr.size; ++y)
        for (std::uint8_t x = 0U; x < qr.size; ++x)
            if (!isFunc.GetModule(x, y) && MaskBit(mask, x, y))
                qr.SetModule(x, y, !qr.GetModule(x, y));
}

[[nodiscard]] std::uint32_t PenaltyScore(const QrMatrix& qr) noexcept
{
    std::uint32_t score = 0U;
    const int n = qr.size;
    std::uint32_t darkCount = 0U;
    for (int y = 0; y < n; ++y)
    {
        bool prevH = qr.GetModule(0U, static_cast<std::uint8_t>(y));
        bool prevV = qr.GetModule(static_cast<std::uint8_t>(y), 0U);
        int runH = 1;
        int runV = 1;
        darkCount += prevH ? 1U : 0U;
        for (int x = 1; x < n; ++x)
        {
            const bool ch = qr.GetModule(static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y));
            const bool cv = qr.GetModule(static_cast<std::uint8_t>(y), static_cast<std::uint8_t>(x));
            darkCount += ch ? 1U : 0U;
            runH = (ch == prevH) ? (runH + 1) : (score += (runH >= 5) ? static_cast<std::uint32_t>(runH - 2) : 0U, 1);
            runV = (cv == prevV) ? (runV + 1) : (score += (runV >= 5) ? static_cast<std::uint32_t>(runV - 2) : 0U, 1);
            prevH = ch;
            prevV = cv;
        }
        score += (runH >= 5) ? static_cast<std::uint32_t>(runH - 2) : 0U;
        score += (runV >= 5) ? static_cast<std::uint32_t>(runV - 2) : 0U;
    }
    const std::uint32_t total = static_cast<std::uint32_t>(n * n);
    const std::uint32_t diff = (darkCount * 2U > total) ? (darkCount * 2U - total) : (total - darkCount * 2U);
    score += ((diff * 10U) / total) * 10U;
    return score;
}

} // namespace

bool QrCodeEncoder::Encode(std::string_view text, QrMatrix& out) noexcept
{
    const VersionSpec* spec = SelectVersion(text.size());
    if (spec == nullptr)
    {
        out.size = 0U;
        out.version = 0U;
        return false;
    }
    std::array<std::uint8_t, 134U> codewords{};
    BuildCodewords(text, *spec, codewords);

    QrMatrix isFunc{};
    out.Clear(spec->version);
    isFunc.Clear(spec->version);
    DrawFunctionPatterns(out, isFunc, *spec);
    PlaceDataBits(out, isFunc, codewords, static_cast<std::size_t>(spec->dataCodewords) + spec->ecCodewords);

    std::uint8_t bestMask = 0U;
    std::uint32_t bestPenalty = 0xFFFFFFFFU;
    for (std::uint8_t m = 0U; m < 8U; ++m)
    {
        ApplyMask(out, isFunc, m);
        DrawFormatBits(out, isFunc, m);
        const std::uint32_t p = PenaltyScore(out);
        if (p < bestPenalty)
        {
            bestPenalty = p;
            bestMask = m;
        }
        ApplyMask(out, isFunc, m);
    }
    ApplyMask(out, isFunc, bestMask);
    DrawFormatBits(out, isFunc, bestMask);
    return true;
}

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
