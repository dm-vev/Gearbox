/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   RecoveryRendererFont.cpp
 *
 * Shared UI formatting helpers and clipped RGB565 Canvas primitives including
 * rectangle fills, icons, mascot blitting, UTF-8 decoding, and bitmap text.
 */
#include "RecoveryRendererInternal.hpp"
#include "gbx/Bootloader/RecoveryAssets.hpp"

namespace gbx::bootloader::internal
{

const char* SlotLetter(BootSlotId slot) noexcept
{
    if (slot == BootSlotId::SlotB)
    {
        return "B";
    }
    if (slot == BootSlotId::Recovery)
    {
        return "R";
    }
    return "A";
}

const char* SlotTag(const RecoveryRenderState& state) noexcept
{
    if (!state.otaValid)
    {
        return "NO META";
    }
    return (state.ota.active_slot == BootSlotId::SlotB) ? "Slot B" : "Slot A";
}

const char* HealthName(BootSlotHealthState health) noexcept
{
    switch (health)
    {
    case BootSlotHealthState::Empty:
        return "Empty";
    case BootSlotHealthState::PendingVerify:
        return "PendingVerify";
    case BootSlotHealthState::ConfirmedHealthy:
        return "ConfirmedHealthy";
    case BootSlotHealthState::RolledBack:
        return "RolledBack";
    case BootSlotHealthState::Corrupt:
        return "Corrupt";
    }
    return "Unknown";
}

const char* StepLabel(FastbootStepState step) noexcept
{
    switch (step)
    {
    case FastbootStepState::Pending:
        return "WAIT";
    case FastbootStepState::Active:
        return "BUSY";
    case FastbootStepState::Okay:
        return "OKAY";
    case FastbootStepState::Fail:
        return "FAIL";
    case FastbootStepState::Skipped:
        return "SKIP";
    }
    return "WAIT";
}

u16 StepColor(FastbootStepState step) noexcept
{
    switch (step)
    {
    case FastbootStepState::Active:
        return palette::kWarn;
    case FastbootStepState::Okay:
        return palette::kOk;
    case FastbootStepState::Fail:
        return palette::kRed;
    case FastbootStepState::Pending:
    case FastbootStepState::Skipped:
    default:
        return palette::kMeta;
    }
}

const BootEventRecord* EventFromNewest(const BootEventLog& log, usize reverseIdx) noexcept
{
    if (reverseIdx >= log.entry_count || log.write_index >= kBootEventLogCapacity)
    {
        return nullptr;
    }

    const usize offset =
        (static_cast<usize>(log.write_index) + kBootEventLogCapacity - 1 - reverseIdx) %
        kBootEventLogCapacity;
    return &log.entries[offset];
}

void AppendMegabytes(TextBuffer<40>& out, u32 bytes) noexcept
{
    const u32 whole = bytes / (1024 * 1024);
    const u32 frac = ((bytes % (1024 * 1024)) * 100) / (1024 * 1024);
    out.AppendUint(whole);
    out.Append('.');
    if (frac < 10)
    {
        out.Append('0');
    }
    out.AppendUint(frac);
    out.Append(" MB");
}

} // namespace gbx::bootloader::internal

namespace gbx::bootloader
{

namespace
{

constexpr i32 kWidth = static_cast<i32>(kRecoveryDisplayWidth);
constexpr i32 kHeight = static_cast<i32>(kRecoveryDisplayHeight);

} // namespace

Canvas::Canvas(u16* pixels) noexcept
    : m_pixels(pixels)
{
}

void Canvas::Clear(u16 color) noexcept
{
    FillRect(0, 0, kWidth, kHeight, color);
}

void Canvas::FillRect(i32 x, i32 y, i32 w, i32 h, u16 color) noexcept
{
    if (!m_pixels || w <= 0 || h <= 0)
    {
        return;
    }

    const i32 x0 = (x < 0) ? 0 : x;
    const i32 y0 = (y < 0) ? 0 : y;
    const i32 x1 = (x + w > kWidth) ? kWidth : (x + w);
    const i32 y1 = (y + h > kHeight) ? kHeight : (y + h);

    for (i32 py = y0; py < y1; ++py)
    {
        u16* row = m_pixels + (py * kWidth);
        for (i32 px = x0; px < x1; ++px)
        {
            row[px] = color;
        }
    }
}

void Canvas::DrawRule(i32 y) noexcept
{
    FillRect(8, y, 304, 1, palette::kLine);
}

void Canvas::DrawIcon(i32 x, i32 y, const assets::BitmapIcon& icon, u16 color, i32 scale) noexcept
{
    if (!icon.rows)
    {
        return;
    }

    for (i32 j = 0; j < icon.row_count; ++j)
    {
        u16 bits = icon.rows[j];
        for (i32 i = 0; bits != 0; ++i, bits >>= 1)
        {
            if (bits & 1)
            {
                FillRect(x + i * scale, y + j * scale, scale, scale, color);
            }
        }
    }
}

void Canvas::BlitMascot(i32 dstX, i32 dstY) noexcept
{
    if (!m_pixels)
    {
        return;
    }

    const i32 mw = static_cast<i32>(assets::kMascotWidth);
    const i32 mh = static_cast<i32>(assets::kMascotHeight);

    for (i32 y = 0; y < mh; ++y)
    {
        const i32 py = dstY + y;
        if (py < 0 || py >= kHeight)
        {
            continue;
        }

        for (i32 x = 0; x < mw; ++x)
        {
            const i32 px = dstX + x;
            if (px < 0 || px >= kWidth)
            {
                continue;
            }

            m_pixels[py * kWidth + px] = assets::kFastbootMascotRgb565[y * mw + x];
        }
    }
}

u32 Canvas::DecodeUtf8(const char*& p) noexcept
{
    const u8 c0 = static_cast<u8>(*p);
    if (c0 == 0)
    {
        return 0;
    }

    ++p;
    if (c0 < 0x80)
    {
        return c0;
    }

    if ((c0 & 0xE0) == 0xC0 && *p != '\0')
    {
        const u8 c1 = static_cast<u8>(*p++);
        return (u32(c0 & 0x1F) << 6) | u32(c1 & 0x3F);
    }

    if ((c0 & 0xF0) == 0xE0 && p[0] != '\0' && p[1] != '\0')
    {
        const u8 c1 = static_cast<u8>(*p++);
        const u8 c2 = static_cast<u8>(*p++);
        return (u32(c0 & 0x0F) << 12) | (u32(c1 & 0x3F) << 6) | u32(c2 & 0x3F);
    }

    if ((c0 & 0xF8) == 0xF0 && p[0] != '\0' && p[1] != '\0' && p[2] != '\0')
    {
        const u8 c1 = static_cast<u8>(*p++);
        const u8 c2 = static_cast<u8>(*p++);
        const u8 c3 = static_cast<u8>(*p++);
        return (u32(c0 & 0x07) << 18) | (u32(c1 & 0x3F) << 12) | (u32(c2 & 0x3F) << 6) |
               u32(c3 & 0x3F);
    }

    return '?';
}

const assets::BitmapGlyph* Canvas::FindGlyph(const assets::BitmapFont& font, u32 codepoint) noexcept
{
    // Fast-path ASCII lookups; linear-scan extra glyphs only for non-ASCII codepoints.
    if (codepoint >= 32 && codepoint <= 126)
    {
        return &font.ascii[codepoint - 32];
    }

    for (usize i = 0; i < font.extra_count; ++i)
    {
        if (font.extra[i].codepoint == codepoint)
        {
            return &font.extra[i].glyph;
        }
    }

    return &font.ascii['?' - 32];
}

i32 Canvas::MeasureText(const char* text, i32 fontIdx) const noexcept
{
    if (!text)
    {
        return 0;
    }

    const assets::BitmapFont& font = assets::kRecoveryFonts[fontIdx];
    i32 width = 0;
    const char* p = text;

    while (*p != '\0')
    {
        const u32 cp = DecodeUtf8(p);
        width += FindGlyph(font, cp)->advance;
    }

    return width;
}

void Canvas::DrawText(i32 x, i32 y, const char* text, u16 color, i32 fontIdx, float align) noexcept
{
    if (!m_pixels || !text)
    {
        return;
    }

    const assets::BitmapFont& font = assets::kRecoveryFonts[fontIdx];
    if (align != 0.0F)
    {
        x -= static_cast<i32>(align * static_cast<float>(MeasureText(text, fontIdx)));
    }

    const char* p = text;
    while (*p != '\0')
    {
        const u32 cp = DecodeUtf8(p);
        const assets::BitmapGlyph* g = FindGlyph(font, cp);

        for (i32 j = 0; j < g->row_count; ++j)
        {
            u16 bits = font.rows[g->row_offset + j];
            const i32 py = y + g->dy + j;
            if (py < 0 || py >= kHeight)
            {
                continue;
            }

            for (i32 i = 0; bits != 0; ++i, bits >>= 1)
            {
                if (bits & 1)
                {
                    const i32 px = x + g->dx + i;
                    if (px >= 0 && px < kWidth)
                    {
                        m_pixels[py * kWidth + px] = color;
                    }
                }
            }
        }

        x += g->advance;
    }
}

void Canvas::DrawRightText(i32 y, const char* text, u16 color, i32 fontIdx) noexcept
{
    DrawText(312, y, text, color, fontIdx, 1.0F);
}

} // namespace gbx::bootloader
