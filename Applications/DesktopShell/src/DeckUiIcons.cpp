#include "gbx/Applications/DesktopShell/DeckUiArt.hpp"

namespace gbx::apps::desktop_shell::art
{
namespace
{

constexpr ColorRgb565 kDark = Hex(0x101731U);
constexpr ColorRgb565 kWhite = Hex(0xFFFFFFU);
constexpr ColorRgb565 kSilver = Hex(0xA7B6DCU);
constexpr ColorRgb565 kGold = Hex(0xFFC341U);
constexpr ColorRgb565 kAqua = Hex(0x50DDFFU);
constexpr ColorRgb565 kLime = Hex(0x7CEE94U);

[[nodiscard]] std::int32_t IntSqrtRound(std::int32_t v) noexcept
{
    if (v <= 0)
    {
        return 0;
    }
    std::int32_t lo = 0;
    std::int32_t hi = v;
    while (lo <= hi)
    {
        const std::int32_t mid = lo + (hi - lo) / 2;
        if (mid * mid <= v)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid - 1;
        }
    }
    const std::int32_t r = hi;
    return ((r + 1) * (r + 1) - v < v - r * r) ? (r + 1) : r;
}

void IconTile(Rgb565Canvas& c, std::int32_t ox, std::int32_t oy, std::int32_t a, std::int32_t b,
              std::int32_t w, std::int32_t h, ColorRgb565 top, ColorRgb565 bot) noexcept
{
    DrawBevelBox(c, ox + a - 1, oy + b - 1, w + 2, h + 2, kDark);
    FillGradV(c, ox + a, oy + b, w, h, top, bot);
    FillRect(c, ox + a + 1, oy + b, w - 2, 1, kWhite);
}

void DrawMesh(Rgb565Canvas& c, std::int32_t ox, std::int32_t oy) noexcept
{
    for (const std::int32_t side : {-1, 1})
    {
        for (const std::int32_t r : {7, 11})
        {
            for (std::int32_t i = -6; i <= 6; ++i)
            {
                const std::int32_t u = IntSqrtRound(r * r - i * i);
                FillRect(c, ox + 13 + side * u, oy + 10 + i, 2, 1, kLime);
            }
        }
    }
    DrawDisk(c, ox + 14, oy + 10, 4, kDark);
    DrawDisk(c, ox + 14, oy + 10, 3, kLime);
    DrawDisk(c, ox + 13, oy + 9, 1, kWhite);
    for (const std::int32_t s : {-1, 1})
    {
        DrawThickLine(c, ox + 13, oy + 14, ox + 13 + 6 * s, oy + 24, kSilver, 2);
    }
    FillRect(c, ox + 10, oy + 20, 9, 2, kWhite);
}

void DrawTelegram(Rgb565Canvas& c, std::int32_t ox, std::int32_t oy) noexcept
{
    DrawDisk(c, ox + 14, oy + 13, 13, kDark);
    DrawDisk(c, ox + 14, oy + 13, 12, Hex(0x2198E6U));
    DrawDisk(c, ox + 14, oy + 12, 11, Hex(0x32BDFAU));
    for (std::int32_t i = 0; i < 16; ++i)
    {
        const std::int32_t dy = (i * 41) / 100;
        const std::int32_t h = (i < 6) ? ((i * 16 + 199) / 100) : ((1400 - i * 76 + 99) / 100);
        FillRect(c, ox + 21 - i, oy + 6 + dy, 1, h, kWhite);
    }
    DrawThickLine(c, ox + 10, oy + 14, ox + 18, oy + 9, Hex(0x5794CDU), 1);
    DrawThickLine(c, ox + 10, oy + 15, ox + 11, oy + 19, kSilver, 1);
}

void DrawMail(Rgb565Canvas& c, std::int32_t ox, std::int32_t oy) noexcept
{
    IconTile(c, ox, oy, 2, 5, 24, 17, kWhite, Hex(0x8BA4D7U));
    for (const std::int32_t i : {1, -1})
    {
        DrawThickLine(c, ox + 14, oy + 14, ox + 14 + 11 * i, oy + 21, kWhite, 1);
        DrawThickLine(c, ox + 13, oy + 14, ox + 13 + 11 * i, oy + 6, Hex(0x616E96U), 2);
        DrawThickLine(c, ox + 14, oy + 13, ox + 14 + 11 * i, oy + 5, kWhite, 1);
    }
}

void DrawMaps(Rgb565Canvas& c, std::int32_t ox, std::int32_t oy) noexcept
{
    IconTile(c, ox, oy, 2, 6, 24, 17, Hex(0xDDFFB4U), Hex(0x62BC64U));
    FillRect(c, ox + 9, oy + 7, 2, 16, kWhite);
    FillRect(c, ox + 18, oy + 7, 2, 16, kWhite);
    DrawThickLine(c, ox + 2, oy + 20, ox + 24, oy + 9, Hex(0xFFF9B7U), 2);
    for (std::int32_t i = 0; i < 9; ++i)
    {
        FillRect(c, ox + 11 + i / 2, oy + 8 + i, 9 - 2 * (i / 2), 1, Hex(0xDB294EU));
    }
    DrawDisk(c, ox + 15, oy + 7, 6, Hex(0xFF4855U));
    DrawDisk(c, ox + 15, oy + 7, 3, kWhite);
}

void DrawTerminal(Rgb565Canvas& c, std::int32_t ox, std::int32_t oy) noexcept
{
    IconTile(c, ox, oy, 1, 4, 26, 19, kWhite, kSilver);
    FillGradV(c, ox + 3, oy + 6, 22, 15, Hex(0x2C3953U), Hex(0x070E1CU));
    DrawThickLine(c, ox + 6, oy + 9, ox + 10, oy + 13, kLime, 2);
    DrawThickLine(c, ox + 10, oy + 13, ox + 6, oy + 17, kLime, 2);
    FillRect(c, ox + 13, oy + 17, 7, 2, kLime);
}

void DrawFiles(Rgb565Canvas& c, std::int32_t ox, std::int32_t oy) noexcept
{
    IconTile(c, ox, oy, 2, 4, 10, 6, Hex(0xFFEF9DU), kGold);
    IconTile(c, ox, oy, 2, 7, 23, 15, kGold, Hex(0xCA6E0DU));
    FillRect(c, ox + 4, oy + 9, 20, 8, kWhite);
    IconTile(c, ox, oy, 3, 11, 24, 12, Hex(0xFFEA81U), Hex(0xED9413U));
}

void DrawNotes(Rgb565Canvas& c, std::int32_t ox, std::int32_t oy) noexcept
{
    IconTile(c, ox, oy, 4, 3, 18, 21, Hex(0xFFFCA4U), Hex(0xFFCB5BU));
    for (std::int32_t i = 0; i < 4; ++i)
    {
        FillRect(c, ox + 6 + 4 * i, oy + 1, 2, 5, kSilver);
        FillRect(c, ox + 6, oy + 9 + i * 4, 13, 1, Hex(0xBA8838U));
    }
    DrawThickLine(c, ox + 14, oy + 19, ox + 24, oy + 6, kDark, 4);
    DrawThickLine(c, ox + 14, oy + 18, ox + 24, oy + 5, Hex(0x3499EEU), 3);
    FillRect(c, ox + 13, oy + 20, 3, 2, kWhite);
}

void DrawReader(Rgb565Canvas& c, std::int32_t ox, std::int32_t oy) noexcept
{
    IconTile(c, ox, oy, 1, 6, 26, 17, Hex(0xE9905CU), Hex(0x993C29U));
    for (std::int32_t i = 0; i < 2; ++i)
    {
        FillGradV(c, ox + 3 + i * 11, oy + 5, 11, 16, kWhite, Hex(0xE7D6A8U));
        for (std::int32_t j = 0; j < 4; ++j)
        {
            FillRect(c, ox + 5 + i * 11, oy + 8 + j * 3, 7, 1, Hex(0xB1A489U));
        }
    }
    FillRect(c, ox + 13, oy + 5, 2, 17, Hex(0xA98C65U));
    FillRect(c, ox + 20, oy + 5, 3, 10, Hex(0xDA3844U));
}

void DrawAiChat(Rgb565Canvas& c, std::int32_t ox, std::int32_t oy) noexcept
{
    IconTile(c, ox, oy, 2, 5, 24, 17, Hex(0xDFBCFFU), Hex(0x8553D4U));
    DrawThickLine(c, ox + 6, oy + 20, ox + 6, oy + 25, Hex(0x9967EBU), 2);
    FillRect(c, ox + 5, oy + 9, 18, 9, kDark);
    FillRect(c, ox + 9, oy + 11, 2, 4, kAqua);
    FillRect(c, ox + 17, oy + 11, 2, 4, kAqua);
    FillRect(c, ox + 13, oy + 1, 2, 4, kSilver);
    DrawDisk(c, ox + 14, oy + 2, 2, kAqua);
}

void DrawSecurity(Rgb565Canvas& c, std::int32_t ox, std::int32_t oy) noexcept
{
    DrawDisk(c, ox + 14, oy + 9, 8, kSilver);
    DrawDisk(c, ox + 14, oy + 9, 5, kDark);
    IconTile(c, ox, oy, 4, 10, 20, 14, Hex(0xFFE272U), Hex(0xEE9A12U));
    DrawDisk(c, ox + 14, oy + 16, 2, kDark);
    FillRect(c, ox + 13, oy + 16, 3, 5, kDark);
}

void DrawGames(Rgb565Canvas& c, std::int32_t ox, std::int32_t oy) noexcept
{
    DrawDisk(c, ox + 6, oy + 17, 6, kSilver);
    DrawDisk(c, ox + 22, oy + 17, 6, kSilver);
    DrawBevelBox(c, ox + 2, oy + 6, 25, 13, Hex(0xECEDFFU));
    FillRect(c, ox + 5, oy + 11, 8, 3, kDark);
    FillRect(c, ox + 8, oy + 8, 3, 9, kDark);
    DrawDisk(c, ox + 18, oy + 14, 2, Hex(0xE72D56U));
    DrawDisk(c, ox + 23, oy + 10, 2, Hex(0x3873ECU));
    DrawThickLine(c, ox + 14, oy + 5, ox + 17, oy + 2, kSilver, 2);
}

} // namespace

void DrawDeckIcon(Rgb565Canvas& canvas, DeckIconId id, std::int32_t centerX,
                  std::int32_t topY) noexcept
{
    const std::int32_t ox = centerX - 14;
    const std::int32_t oy = topY;
    switch (id)
    {
    case DeckIconId::Mesh:
        DrawMesh(canvas, ox, oy);
        break;
    case DeckIconId::Telegram:
        DrawTelegram(canvas, ox, oy);
        break;
    case DeckIconId::Mail:
        DrawMail(canvas, ox, oy);
        break;
    case DeckIconId::Maps:
        DrawMaps(canvas, ox, oy);
        break;
    case DeckIconId::Terminal:
        DrawTerminal(canvas, ox, oy);
        break;
    case DeckIconId::Files:
        DrawFiles(canvas, ox, oy);
        break;
    case DeckIconId::Notes:
        DrawNotes(canvas, ox, oy);
        break;
    case DeckIconId::Reader:
        DrawReader(canvas, ox, oy);
        break;
    case DeckIconId::AiChat:
        DrawAiChat(canvas, ox, oy);
        break;
    case DeckIconId::Security:
        DrawSecurity(canvas, ox, oy);
        break;
    case DeckIconId::Games:
        DrawGames(canvas, ox, oy);
        break;
    }
}

} // namespace gbx::apps::desktop_shell::art
