/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Verification — Host Unit Test
 * File:   TestQrCodeEncoder.cpp
 *
 * Verifies ISO/IEC 18004 Byte-mode ECC-L QR encoder Versions 1..5 invariants,
 * Telegram QR login URL encoding, rejection of invalid lengths, and optionally
 * writes a PBM image for OpenCV scannability verification when given an arg.
 */

#include <array>
#include <cstdio>
#include <cstdlib>
#include <string_view>

#include "gbx/Api/Graphics/QrCodeEncoder.hpp"

namespace
{

using gbx::api::graphics::QrCodeEncoder;
using gbx::api::graphics::QrMatrix;

void Require(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "[FAIL] %s\n", msg);
        std::abort();
    }
}

void CheckFinderPatterns(const QrMatrix& qr) noexcept
{
    const auto n = qr.Size();
    const std::array<std::pair<std::uint8_t, std::uint8_t>, 3U> origins{
        {{0U, 0U}, {static_cast<std::uint8_t>(n - 7U), 0U}, {0U, static_cast<std::uint8_t>(n - 7U)}}};
    for (const auto& [ox, oy] : origins)
    {
        for (std::uint8_t dy = 0U; dy < 7U; ++dy)
        {
            for (std::uint8_t dx = 0U; dx < 7U; ++dx)
            {
                const bool border = (dx == 0U || dx == 6U || dy == 0U || dy == 6U);
                const bool center = (dx >= 2U && dx <= 4U && dy >= 2U && dy <= 4U);
                Require(qr.GetModule(static_cast<std::uint8_t>(ox + dx),
                                     static_cast<std::uint8_t>(oy + dy)) == (border || center),
                        "finder pattern mismatch");
            }
        }
    }
    Require(qr.GetModule(8U, static_cast<std::uint8_t>(n - 8U)), "dark module missing");
}

void DumpPgm(const QrMatrix& qr, const char* path) noexcept
{
    FILE* f = std::fopen(path, "wb");
    Require(f != nullptr, "open pgm");
    constexpr int kQuiet = 4;
    constexpr int kScale = 6;
    const int side = (static_cast<int>(qr.Size()) + (kQuiet * 2)) * kScale;
    std::fprintf(f, "P5\n%d %d\n255\n", side, side);
    for (int y = 0; y < side; ++y)
    {
        const int my = (y / kScale) - kQuiet;
        for (int x = 0; x < side; ++x)
        {
            const int mx = (x / kScale) - kQuiet;
            const bool dark = (mx >= 0 && my >= 0 && mx < qr.Size() && my < qr.Size()) &&
                              qr.GetModule(static_cast<std::uint8_t>(mx),
                                           static_cast<std::uint8_t>(my));
            const unsigned char px = dark ? 0U : 255U;
            (void)std::fputc(px, f);
        }
    }
    (void)std::fclose(f);
}

} // namespace

int main(int argc, char** argv)
{
    QrMatrix qr{};
    Require(!QrCodeEncoder::Encode("", qr), "empty input rejected");
    Require(qr.Empty(), "empty clears matrix");

    std::array<char, 110U> tooLong{};
    tooLong.fill('A');
    Require(!QrCodeEncoder::Encode(std::string_view{tooLong.data(), 107U}, qr), "107B rejected");

    Require(QrCodeEncoder::Encode("HELLO", qr) && qr.Version() == 1U && qr.Size() == 21U, "V1");
    CheckFinderPatterns(qr);

    constexpr std::string_view kV2{"https://gearbox6.local/pair?v=2"};
    Require(QrCodeEncoder::Encode(kV2, qr) && qr.Version() == 2U && qr.Size() == 25U, "V2");
    CheckFinderPatterns(qr);

    constexpr std::string_view kTgUrl{
        "tg://login?token=AQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHw"};
    Require(QrCodeEncoder::Encode(kTgUrl, qr) && qr.Version() == 4U && qr.Size() == 33U, "TG V4");
    CheckFinderPatterns(qr);

    if (argc > 1)
    {
        DumpPgm(qr, argv[1]);
    }

    std::printf("[PASS] TestQrCodeEncoder\n");
    return 0;
}
