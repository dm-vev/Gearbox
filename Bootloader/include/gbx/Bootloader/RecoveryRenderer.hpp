/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   RecoveryRenderer.hpp
 *
 * RGB565 software canvas and screen renderer for the Gearbox6 Recovery and
 * Fastboot UI. Operates exclusively on a caller-supplied 320x240 framebuffer
 * with zero dynamic allocation and bounds-clipped drawing primitives.
 */
#pragma once

#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/FastbootProtocol.hpp"
#include "gbx/Bootloader/RecoveryMenuModel.hpp"

namespace gbx::bootloader
{

namespace assets
{
struct BitmapFont;
struct BitmapGlyph;
struct BitmapIcon;
} // namespace assets

namespace palette
{
inline constexpr u16 kBlack = 0x0000;
inline constexpr u16 kBar = 0x10A4;
inline constexpr u16 kInk = 0xEF7D;
inline constexpr u16 kMeta = 0xAE1B;
inline constexpr u16 kLine = 0x320B;
inline constexpr u16 kBlue = 0x867F;
inline constexpr u16 kOk = 0x66F3;
inline constexpr u16 kWarn = 0xFDEC;
inline constexpr u16 kFocus = 0x2316;
inline constexpr u16 kRed = 0xE149;
inline constexpr u16 kWhite = 0xFFFF;
} // namespace palette

inline constexpr usize kFramebufferPixels =
    static_cast<usize>(kRecoveryDisplayWidth) * static_cast<usize>(kRecoveryDisplayHeight);

/// Immutable snapshot of all state rendered by a single Recovery frame.
struct RecoveryRenderState
{
    RecoveryScreenId screen{RecoveryScreenId::FastbootIdle};
    u8 selectedRow{0};
    bool scrubSd{false};
    u16 logScroll{0};
    bool pendingUnlockConfirm{false};

    BootOtaMetadata ota{};
    bool otaValid{false};
    BootControlBlock bcb{};
    bool bcbValid{false};
    BootEventLog eventLog{};
    bool eventLogValid{false};
    CrashDumpSummary crashDump{};
    HardwareSecuritySnapshot security{};
    FastbootUiState fastboot{};
    SdUpdateInfo sdUpdate{};
    WipeProgressState wipe{};

    const char* productName{"T-Deck Plus"};
};

/// Clipped RGB565 framebuffer drawing primitives with UTF-8 bitmap text support.
class Canvas
{
public:
    explicit Canvas(u16* pixels) noexcept;

    void Clear(u16 color) noexcept;
    void FillRect(i32 x, i32 y, i32 w, i32 h, u16 color) noexcept;
    void DrawRule(i32 y) noexcept;
    void DrawIcon(i32 x, i32 y, const assets::BitmapIcon& icon, u16 color, i32 scale = 1) noexcept;
    void DrawText(i32 x, i32 y, const char* text, u16 color = palette::kInk, i32 fontIdx = 2,
                  float align = 0.0F) noexcept;
    void DrawRightText(i32 y, const char* text, u16 color = palette::kMeta,
                       i32 fontIdx = 2) noexcept;
    void BlitMascot(i32 dstX, i32 dstY) noexcept;

private:
    static u32 DecodeUtf8(const char*& p) noexcept;
    static const assets::BitmapGlyph* FindGlyph(const assets::BitmapFont& font,
                                                u32 codepoint) noexcept;
    i32 MeasureText(const char* text, i32 fontIdx) const noexcept;

    u16* m_pixels{nullptr};
};

/// Renders Recovery and Fastboot UI screens into a caller-owned framebuffer.
class RecoveryRenderer
{
public:
    explicit RecoveryRenderer(u16* framebuffer) noexcept;

    void Render(const RecoveryRenderState& state) noexcept;

private:
    void DrawHeader(const RecoveryRenderState& state, const char* title, const char* tag,
                    bool fastbootMode) noexcept;
    void DrawFooter(const char* label, u16 color = palette::kMeta, i32 fontIdx = 2) noexcept;
    void DrawPair(i32 y, const char* key, const char* value, u16 color = palette::kInk) noexcept;
    void DrawSelected(i32 y, i32 h) noexcept;
    void DrawAction(i32 y, const char* label, bool selected, u16 color = palette::kInk) noexcept;
    void DrawWarning(i32 y, const char* label) noexcept;
    void DrawProgress(i32 y, const char* label, i32 percent) noexcept;
    void DrawFastbootBanner() noexcept;

    void RenderFastbootIdle(const RecoveryRenderState& state) noexcept;
    void RenderFastbootFlashing(const RecoveryRenderState& state) noexcept;
    void RenderMainMenu(const RecoveryRenderState& state) noexcept;
    void RenderWipeConfirm(const RecoveryRenderState& state) noexcept;
    void RenderWipeProgress(const RecoveryRenderState& state) noexcept;
    void RenderApplyUpdateSd(const RecoveryRenderState& state) noexcept;
    void RenderSlotManager(const RecoveryRenderState& state) noexcept;
    void RenderCrashLogs(const RecoveryRenderState& state) noexcept;
    void RenderSecurityLockdown(const RecoveryRenderState& state) noexcept;

    Canvas m_canvas;
    bool m_hasBuffer{false};
};

} // namespace gbx::bootloader
