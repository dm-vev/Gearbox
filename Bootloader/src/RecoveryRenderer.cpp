/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   RecoveryRenderer.cpp
 *
 * RecoveryRenderer dispatch, shared chrome widgets, Fastboot screens,
 * main menu, and factory-reset confirmation screen rendering.
 */
#include "gbx/Bootloader/RecoveryRenderer.hpp"

#include "RecoveryRendererInternal.hpp"
#include "gbx/Bootloader/LockdownPolicy.hpp"
#include "gbx/Bootloader/RecoveryAssets.hpp"

namespace gbx::bootloader
{

namespace
{

constexpr i32 kWidth = static_cast<i32>(kRecoveryDisplayWidth);

} // namespace

RecoveryRenderer::RecoveryRenderer(u16* framebuffer) noexcept
    : m_canvas(framebuffer)
    , m_hasBuffer(framebuffer != nullptr)
{
}

void RecoveryRenderer::Render(const RecoveryRenderState& state) noexcept
{
    if (!m_hasBuffer)
    {
        return;
    }

    m_canvas.Clear(palette::kBlack);

    switch (state.screen)
    {
    case RecoveryScreenId::FastbootIdle:
        RenderFastbootIdle(state);
        break;
    case RecoveryScreenId::FastbootFlashing:
        RenderFastbootFlashing(state);
        break;
    case RecoveryScreenId::RecoveryMain:
        RenderMainMenu(state);
        break;
    case RecoveryScreenId::WipeConfirm:
        RenderWipeConfirm(state);
        break;
    case RecoveryScreenId::WipeProgress:
        RenderWipeProgress(state);
        break;
    case RecoveryScreenId::ApplyUpdateSd:
        RenderApplyUpdateSd(state);
        break;
    case RecoveryScreenId::SlotManager:
        RenderSlotManager(state);
        break;
    case RecoveryScreenId::CrashLogs:
        RenderCrashLogs(state);
        break;
    case RecoveryScreenId::SecurityLockdown:
        RenderSecurityLockdown(state);
        break;
    }
}

void RecoveryRenderer::DrawHeader(const RecoveryRenderState& state, const char* title,
                                  const char* tag, bool fastbootMode) noexcept
{
    m_canvas.FillRect(0, 0, kWidth, 44, palette::kBar);
    m_canvas.DrawIcon(8, 2, fastbootMode ? assets::kIconUsb : assets::kIconGear, palette::kBlue);
    m_canvas.DrawText(28, 1, fastbootMode ? "Gearbox6 Fastboot" : "Gearbox6 Recovery v1.0",
                      palette::kMeta);

    const LockdownEvaluation eval = LockdownGuard::Evaluate(state.security, state.bcb);
    const bool locked = eval.effective_locked_status;
    const u16 lockColor = locked ? palette::kOk : palette::kWarn;
    const char* lockText = LockdownGuard::StatusLabel(eval);

    m_canvas.FillRect(locked ? 263 : 221, 7, 5, 5, lockColor);
    m_canvas.DrawRightText(1, lockText, lockColor);

    m_canvas.FillRect(0, 18, kWidth, 1, palette::kLine);
    m_canvas.DrawText(8, 23, title, palette::kWhite, 1);
    m_canvas.DrawRightText(24, tag, palette::kBlue);
    m_canvas.FillRect(0, 43, kWidth, 1, palette::kLine);
}

void RecoveryRenderer::DrawFooter(const char* label, u16 color, i32 fontIdx) noexcept
{
    m_canvas.FillRect(0, 218, kWidth, 22, palette::kBar);
    m_canvas.FillRect(0, 218, kWidth, 1, palette::kLine);
    m_canvas.DrawText(160, 221, label, color, fontIdx, 0.5F);
}

void RecoveryRenderer::DrawPair(i32 y, const char* key, const char* value, u16 color) noexcept
{
    m_canvas.DrawText(8, y, key, palette::kMeta);
    m_canvas.DrawRightText(y, value, color);
}

void RecoveryRenderer::DrawSelected(i32 y, i32 h) noexcept
{
    m_canvas.FillRect(0, y, kWidth, h, palette::kFocus);
    m_canvas.FillRect(0, y, 3, h, palette::kBlue);
}

void RecoveryRenderer::DrawAction(i32 y, const char* label, bool selected, u16 color) noexcept
{
    if (selected)
    {
        DrawSelected(y, 20);
        m_canvas.DrawIcon(8, y + 6, assets::kIconArrow, palette::kWhite);
    }

    m_canvas.DrawText(24, y + 2, label, selected ? palette::kWhite : color);
}

void RecoveryRenderer::DrawWarning(i32 y, const char* label) noexcept
{
    m_canvas.FillRect(8, y + 1, 13, 13, palette::kRed);
    m_canvas.DrawText(15, y, "!", palette::kWhite, 1, 0.5F);
    m_canvas.DrawText(28, y, label, palette::kWarn);
}

void RecoveryRenderer::DrawProgress(i32 y, const char* label, i32 percent) noexcept
{
    if (percent < 0)
    {
        percent = 0;
    }
    else if (percent > 100)
    {
        percent = 100;
    }

    TextBuffer<8> pct;
    pct.AppendUint(static_cast<u64>(percent));
    pct.Append('%');

    m_canvas.DrawText(8, y, label, palette::kInk, 1);
    m_canvas.DrawRightText(y, pct.CStr(), palette::kBlue, 1);

    m_canvas.FillRect(8, y + 21, 304, 10, palette::kLine);
    m_canvas.FillRect(8, y + 21, (304 * percent) / 100, 10, palette::kBlue);

    // Draw tick dividers every 5% for quick visual progress estimation.
    for (i32 i = 1; i < 20; ++i)
    {
        m_canvas.FillRect(8 + (i * 304) / 20, y + 21, 1, 10, palette::kBlack);
    }
}

void RecoveryRenderer::DrawFastbootBanner() noexcept
{
    static constexpr const char kWord[] = "FASTBOOT";

    for (i32 i = 0; i < 8; ++i)
    {
        for (const assets::BannerGlyph5x7& g : assets::kFastbootBannerGlyphs)
        {
            if (g.ch != kWord[i])
            {
                continue;
            }

            for (i32 r = 0; r < 7; ++r)
            {
                u8 bits = g.rows[r];
                for (i32 c = 0; bits != 0; ++c, bits >>= 1)
                {
                    if (bits & 1)
                    {
                        m_canvas.FillRect(83 + i * 20 + c * 3, 116 + r * 3, 3, 3, palette::kBlue);
                    }
                }
            }
            break;
        }
    }

    static constexpr i32 kChevronX[4] = {54, 63, 246, 255};
    for (i32 cx : kChevronX)
    {
        m_canvas.DrawIcon(cx, 119, assets::kIconFastbootChevron, palette::kBlue, 2);
    }
}

void RecoveryRenderer::RenderFastbootIdle(const RecoveryRenderState& state) noexcept
{
    m_canvas.BlitMascot(96, 1);
    DrawFastbootBanner();

    const LockdownEvaluation eval = LockdownGuard::Evaluate(state.security, state.bcb);

    TextBuffer<36> usbLine;
    usbLine.Set(state.fastboot.connected ? "CONNECTED / " : "WAITING / ");
    usbLine.AppendUint(state.fastboot.linkSpeedMbps);
    usbLine.Append(" Mbps");

    const char* labels[4] = {"PRODUCT:", "SLOT:", "STATE:", "USB:"};
    const char* values[4] = {
        state.productName,
        state.otaValid ? internal::SlotLetter(state.ota.active_slot) : "?",
        LockdownGuard::StatusLabel(eval),
        usbLine.CStr(),
    };
    const u16 colors[4] = {
        palette::kInk,
        palette::kInk,
        eval.effective_locked_status ? palette::kOk : palette::kWarn,
        state.fastboot.connected ? palette::kOk : palette::kWarn,
    };

    for (i32 i = 0; i < 4; ++i)
    {
        const i32 y = 147 + i * 17;
        m_canvas.DrawText(121, y, labels[i], palette::kMeta, 2, 1.0F);
        m_canvas.DrawText(133, y, values[i], colors[i]);
    }

    DrawFooter("fastboot devices | getvar | flash | boot", palette::kBlue);
}

void RecoveryRenderer::RenderFastbootFlashing(const RecoveryRenderState& state) noexcept
{
    const FastbootUiState& fb = state.fastboot;
    const char* target = (fb.targetLabel[0] != '\0') ? fb.targetLabel : "image";

    TextBuffer<36> title;
    title.Set("Flash ");
    title.Append(target);
    DrawHeader(state, title.CStr(), "USB BULK", true);

    m_canvas.DrawText(8, 51, (fb.commandText[0] != '\0') ? fb.commandText : "$ fastboot",
                      palette::kBlue);

    TextBuffer<40> dlLabel;
    dlLabel.Set("Downloading ");
    internal::AppendMegabytes(dlLabel, fb.downloadExpectedBytes);
    DrawPair(72, dlLabel.CStr(), internal::StepLabel(fb.stepDownload),
             internal::StepColor(fb.stepDownload));
    DrawPair(88, "Verify SHA-256", internal::StepLabel(fb.stepSha256),
             internal::StepColor(fb.stepSha256));
    DrawPair(104, "Verify Ed25519", internal::StepLabel(fb.stepSignature),
             internal::StepColor(fb.stepSignature));

    TextBuffer<40> wrLabel;
    wrLabel.Set("Writing at ");
    wrLabel.Append((fb.targetOffsetHex[0] != '\0') ? fb.targetOffsetHex : "0x000000");
    DrawPair(120, wrLabel.CStr(), internal::StepLabel(fb.stepWrite),
             internal::StepColor(fb.stepWrite));

    m_canvas.DrawRule(143);

    TextBuffer<36> barLabel;
    barLabel.Set("Writing ");
    barLabel.Append(target);
    DrawProgress(153, barLabel.CStr(), fb.progressPercent);

    TextBuffer<24> rate;
    rate.AppendUint(fb.throughputKbps);
    rate.Append(" KB/s");

    TextBuffer<24> eta;
    eta.Set("ETA 00:");
    if (fb.etaSeconds < 10)
    {
        eta.Append('0');
    }
    eta.AppendUint(fb.etaSeconds % 60);
    DrawPair(194, rate.CStr(), eta.CStr());

    DrawFooter("Do not disconnect USB or power off", palette::kWarn);
}

void RecoveryRenderer::RenderMainMenu(const RecoveryRenderState& state) noexcept
{
    DrawHeader(state, "Main menu", internal::SlotTag(state), false);

    for (usize i = 0; i < kMainMenuItemCount; ++i)
    {
        const i32 y = 46 + static_cast<i32>(i * 17);
        const bool selected = (i == state.selectedRow);
        const bool dangerRow = (i == 5);

        if (selected)
        {
            DrawSelected(y, 17);
        }

        const u16 iconColor =
            selected ? palette::kWhite : (dangerRow ? palette::kWarn : palette::kBlue);
        const u16 textColor =
            selected ? palette::kWhite : (dangerRow ? palette::kWarn : palette::kInk);

        m_canvas.DrawIcon(9, y + 2, assets::kMenuIcons[i], iconColor);
        m_canvas.DrawText(30, y + 1, MainMenuLabel(i), textColor);

        if (selected)
        {
            m_canvas.DrawIcon(299, y + 4, assets::kIconArrow, palette::kWhite);
        }
    }

    DrawFooter("Trackball: Move · Click/Enter: Select · Backspace: Back", palette::kMeta, 0);
}

void RecoveryRenderer::RenderWipeConfirm(const RecoveryRenderState& state) noexcept
{
    DrawHeader(state, "Wipe data / Factory reset", internal::SlotTag(state), false);
    DrawWarning(50, "User data will be permanently erased.");
    DrawPair(72, "littlefs_cfg", "2 MB");
    DrawPair(88, "flash_xip", "8.875 MB");

    if (state.selectedRow == 0)
    {
        DrawSelected(106, 18);
    }

    m_canvas.DrawText(
        8, 107, state.scrubSd ? "[x] Scrub SD Vault / profiles" : "[ ] Scrub SD Vault / profiles",
        (state.selectedRow == 0) ? palette::kWhite : palette::kBlue);

    m_canvas.DrawRule(129);
    m_canvas.DrawText(8, 135, "Kept: kernel_a, kernel_b, recovery", palette::kOk);

    DrawAction(164, "NO -- Cancel", state.selectedRow == 1, palette::kInk);
    DrawAction(186, "YES -- Wipe user data", state.selectedRow == 2, palette::kWarn);
    DrawFooter("Enter: Select / Toggle · Backspace: Back");
}

} // namespace gbx::bootloader
