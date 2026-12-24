#include "gbx/Bootloader/RecoveryRenderer.hpp"

#include "gbx/Bootloader/LockdownPolicy.hpp"
#include "gbx/Bootloader/RecoveryAssets.hpp"

namespace gbx::bootloader
{

namespace
{

constexpr i32 kWidth = static_cast<i32>(kRecoveryDisplayWidth);
constexpr i32 kHeight = static_cast<i32>(kRecoveryDisplayHeight);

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
        state.otaValid ? SlotLetter(state.ota.active_slot) : "?",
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
    AppendMegabytes(dlLabel, fb.downloadExpectedBytes);
    DrawPair(72, dlLabel.CStr(), StepLabel(fb.stepDownload), StepColor(fb.stepDownload));
    DrawPair(88, "Verify SHA-256", StepLabel(fb.stepSha256), StepColor(fb.stepSha256));
    DrawPair(104, "Verify Ed25519", StepLabel(fb.stepSignature), StepColor(fb.stepSignature));

    TextBuffer<40> wrLabel;
    wrLabel.Set("Writing at ");
    wrLabel.Append((fb.targetOffsetHex[0] != '\0') ? fb.targetOffsetHex : "0x000000");
    DrawPair(120, wrLabel.CStr(), StepLabel(fb.stepWrite), StepColor(fb.stepWrite));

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
    DrawHeader(state, "Main menu", SlotTag(state), false);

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
    DrawHeader(state, "Wipe data / Factory reset", SlotTag(state), false);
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

void RecoveryRenderer::RenderWipeProgress(const RecoveryRenderState& state) noexcept
{
    const WipeProgressState& wipe = state.wipe;

    TextBuffer<20> stepTag;
    stepTag.Set("Step ");
    stepTag.AppendUint(wipe.stepIndex);
    stepTag.Append('/');
    stepTag.AppendUint(wipe.stepTotal);
    DrawHeader(state, "Wiping user data", stepTag.CStr(), false);

    if (wipe.isFactoryReset)
    {
        DrawPair(51, "littlefs_cfg   2 MB", wipe.lfsFormatted ? "FORMATTED" : "ERASING",
                 wipe.lfsFormatted ? palette::kOk : palette::kWarn);
    }
    else
    {
        DrawPair(51, "littlefs_cfg   2 MB", "KEPT", palette::kOk);
    }

    const char* xipStatus = wipe.done ? (wipe.hasError ? "FAIL" : "OKAY") : "ERASING";
    const u16 xipColor =
        wipe.done ? (wipe.hasError ? palette::kRed : palette::kOk) : palette::kWarn;
    DrawPair(69, "flash_xip      8.875 MB", xipStatus, xipColor);

    m_canvas.DrawRule(90);
    m_canvas.DrawText(8, 97, "SECTOR LOG", palette::kBlue);

    for (u8 i = 0; i < wipe.recentCount && i < 3; ++i)
    {
        TextBuffer<40> line;
        line.Set("Erase ");
        line.AppendHex(wipe.recentAddresses[i], true, true, 6);
        line.Append("  (4 KB)");
        DrawPair(114 + i * 16, line.CStr(), "OKAY", palette::kOk);
    }

    TextBuffer<48> barLabel;
    barLabel.Set("flash_xip   ");
    barLabel.AppendUint(wipe.doneSectors);
    barLabel.Append(" / ");
    barLabel.AppendUint(wipe.totalSectors);
    barLabel.Append(" sectors");

    i32 pct = 0;
    if (wipe.totalSectors > 0)
    {
        pct = static_cast<i32>((u64(wipe.doneSectors) * 100) / wipe.totalSectors);
    }

    DrawProgress(175, barLabel.CStr(), pct);
    DrawFooter(wipe.done ? "Enter / Backspace: Return" : "Do not power off",
               wipe.done ? palette::kOk : palette::kWarn);
}

void RecoveryRenderer::RenderApplyUpdateSd(const RecoveryRenderState& state) noexcept
{
    const SdUpdateInfo& sd = state.sdUpdate;
    DrawHeader(state, "Apply update from microSD", SlotTag(state), false);

    m_canvas.DrawText(8, 52, "PACKAGE", palette::kBlue);
    TextBuffer<40> sizeText;
    AppendMegabytes(sizeText, sd.package_size_bytes);
    m_canvas.DrawRightText(52, sd.package_present ? sizeText.CStr() : "NONE");

    const bool ready =
        sd.sd_mounted && sd.package_present && sd.sha256_match && sd.signature_verified;
    DrawAction(72, (sd.path[0] != '\0') ? sd.path : "/sd/update.gbxota", ready);

    const bool targetB = (state.ota.active_slot != BootSlotId::SlotB);
    DrawPair(102, "Target", targetB ? "Slot B (inactive)" : "Slot A (inactive)", palette::kBlue);
    DrawPair(119, "Partition", targetB ? "kernel_b @ 0x220000" : "kernel_a @ 0x020000");

    m_canvas.DrawRule(143);
    DrawPair(151, "SHA-256", sd.sha256_match ? "MATCH" : "FAIL",
             sd.sha256_match ? palette::kOk : palette::kWarn);
    DrawPair(168, "Ed25519 signature", sd.signature_verified ? "VERIFIED" : "MISSING",
             sd.signature_verified ? palette::kOk : palette::kWarn);

    if (ready)
    {
        m_canvas.DrawText(8, 195,
                          targetB ? "Ready to install on Slot B" : "Ready to install on Slot A");
        DrawFooter("Enter: Install · Backspace: Back", palette::kBlue);
    }
    else
    {
        DrawWarning(194, (sd.reason[0] != '\0') ? sd.reason : "No verified package");
        DrawFooter("Backspace: Back");
    }
}

void RecoveryRenderer::RenderSlotManager(const RecoveryRenderState& state) noexcept
{
    TextBuffer<20> tag;
    tag.Set("Active: ");
    tag.Append(state.otaValid ? SlotLetter(state.ota.active_slot) : "?");
    DrawHeader(state, "A/B Boot Slot Manager", tag.CStr(), false);

    if (!state.otaValid)
    {
        DrawWarning(60, "Invalid boot_meta");
        m_canvas.DrawText(8, 86, "Slot switching disabled until repaired.", palette::kMeta);
        DrawAction(195, "Return to Recovery", true);
        DrawFooter("Enter: Return · Backspace: Back");
        return;
    }

    for (i32 i = 0; i < 2; ++i)
    {
        const i32 baseY = (i == 0) ? 50 : 93;
        const BootSlotRecord& rec = state.ota.slots[i];
        const bool isActive = (static_cast<i32>(state.ota.active_slot) == i);
        const bool isLkg = (static_cast<i32>(state.ota.last_known_good_slot) == i);

        m_canvas.DrawText(8, baseY, (i == 0) ? "Slot A  0x020000" : "Slot B  0x220000",
                          palette::kBlue);

        if (isActive)
        {
            m_canvas.DrawRightText(baseY, isLkg ? "Active / LKG" : "Active", palette::kOk);
        }
        else
        {
            TextBuffer<28> attempts;
            attempts.Set("Attempts left: ");
            attempts.AppendUint(rec.remaining_boot_attempts);
            attempts.Append('/');
            attempts.AppendUint(state.ota.max_boot_attempts);
            m_canvas.DrawRightText(baseY, attempts.CStr(),
                                   rec.is_bootable() ? palette::kInk : palette::kWarn);
        }

        const u16 healthColor = (rec.health_state == BootSlotHealthState::ConfirmedHealthy)
                                    ? palette::kInk
                                    : palette::kWarn;
        m_canvas.DrawText(8, baseY + 17, HealthName(rec.health_state), healthColor);

        TextBuffer<24> rollbacks;
        rollbacks.Set("Rollbacks: ");
        rollbacks.AppendUint(rec.rollback_counter);
        m_canvas.DrawRightText(baseY + 17, rollbacks.CStr());
    }

    m_canvas.DrawRule(87);
    m_canvas.DrawRule(131);

    const usize inactiveIdx = (state.ota.active_slot == BootSlotId::SlotB) ? 0 : 1;
    const usize activeIdx = inactiveIdx ^ 1;
    const bool canSwitch = state.ota.slots[inactiveIdx].is_bootable();
    const bool confirmed =
        (state.ota.slots[activeIdx].health_state == BootSlotHealthState::ConfirmedHealthy);

    if (state.selectedRow == 0)
    {
        DrawSelected(138, 17);
    }
    DrawPair(139, (inactiveIdx == 1) ? "Switch to B" : "Switch to A",
             canSwitch ? "Available" : "Blocked: unbootable",
             canSwitch ? palette::kOk : palette::kInk);

    if (state.selectedRow == 1)
    {
        DrawSelected(155, 17);
    }
    DrawPair(156, (activeIdx == 0) ? "Confirm A" : "Confirm B",
             confirmed ? "Already confirmed" : "Pending self-test");

    if (state.selectedRow == 2)
    {
        DrawSelected(172, 17);
    }
    DrawPair(173, (activeIdx == 0) ? "Mark A bad" : "Mark B bad",
             canSwitch ? "Available" : "Only bootable slot");

    DrawAction(195, "Return to Recovery", state.selectedRow == 3);
    DrawFooter("Trackball: Move · Enter: Apply · Backspace: Back");
}

void RecoveryRenderer::RenderCrashLogs(const RecoveryRenderState& state) noexcept
{
    DrawHeader(state, "Crash minidump & boot log", SlotTag(state), false);
    m_canvas.DrawText(8, 49, "littlefs_cfg / minidump", palette::kBlue);

    if (state.crashDump.present)
    {
        const CrashDumpSummary& dump = state.crashDump;
        TextBuffer<16> slotLabel;
        slotLabel.Set("Slot ");
        slotLabel.Append((dump.slot == 1) ? "B" : "A");
        m_canvas.DrawRightText(49, slotLabel.CStr(), palette::kWarn);

        DrawPair(67, "Last reset", (dump.reset_name[0] != '\0') ? dump.reset_name : "Unknown");
        DrawPair(83, "Process", (dump.process_name[0] != '\0') ? dump.process_name : "Kernel");

        TextBuffer<16> pc;
        pc.AppendHex(dump.fault_pc, true, true, 8);
        DrawPair(99, "Fault PC", pc.CStr());
        DrawPair(115, "Exception", (dump.exception_name[0] != '\0') ? dump.exception_name : "Fault",
                 palette::kWarn);
    }
    else
    {
        m_canvas.DrawRightText(49, "NONE");
        m_canvas.DrawText(8, 80, "No minidump", palette::kMeta);
    }

    m_canvas.DrawRule(135);
    m_canvas.DrawText(8, 141, "boot_meta", palette::kBlue);
    m_canvas.DrawRightText(141, state.otaValid ? "CRC32 OK" : "CRC32 FAIL",
                           state.otaValid ? palette::kOk : palette::kRed);

    TextBuffer<24> seq;
    if (state.otaValid)
    {
        seq.AppendUint(state.ota.sequence_number);
    }
    else
    {
        seq.Set("INVALID");
    }
    DrawPair(157, "sequence_number", seq.CStr());

    if (state.eventLogValid && state.eventLog.entry_count > 0)
    {
        for (usize row = 0; row < 2; ++row)
        {
            const BootEventRecord* rec = EventFromNewest(state.eventLog, state.logScroll + row);
            if (!rec)
            {
                break;
            }

            TextBuffer<48> line;
            line.AppendUint(rec->sequence_number);
            line.Append((rec->slot == 1) ? "  B  " : ((rec->slot == 2) ? "  R  " : "  A  "));
            line.Append(HealthName(static_cast<BootSlotHealthState>(rec->to_state)));
            m_canvas.DrawText(8, 177 + static_cast<i32>(row * 16), line.CStr(),
                              (row == 0) ? palette::kInk : palette::kMeta);
        }
    }
    else
    {
        m_canvas.DrawText(8, 185, "No boot events recorded", palette::kMeta);
    }

    DrawFooter("Trackball: Scroll · Backspace: Back");
}

void RecoveryRenderer::RenderSecurityLockdown(const RecoveryRenderState& state) noexcept
{
    DrawHeader(state, "Security / Lockdown", "ESP32-S3", false);
    m_canvas.DrawText(8, 49, "PRODUCTION LOCKDOWN", palette::kBlue);
    m_canvas.DrawText(240, 49, "DEV", palette::kMeta, 2, 1.0F);
    m_canvas.DrawRightText(49, "REQUIRED");

    const LockdownEvaluation eval = LockdownGuard::Evaluate(state.security, state.bcb);

    struct RequirementRow
    {
        const char* name;
        bool satisfied;
        const char* okText;
        const char* missingText;
    };

    const RequirementRow rows[5] = {
        {"Secure Boot v2", eval.secure_boot_v2_enabled, "ON", "OFF"},
        {"XTS-AES-256 Flash Enc", eval.flash_encryption_xts_aes256, "ON", "OFF"},
        {"eFuse Anti-Rollback", eval.efuse_anti_rollback_set, "SET", "0"},
        {"eFuse HMAC Slot", eval.efuse_hmac_slot_present, "SET", "EMPTY"},
        {"Ed25519 Owner Key", eval.owner_ed25519_key_set, "SET", "EMPTY"},
    };

    for (i32 i = 0; i < 5; ++i)
    {
        const i32 y = 68 + i * 16;
        m_canvas.DrawText(8, y, rows[i].name);
        m_canvas.DrawText(240, y, rows[i].satisfied ? rows[i].okText : rows[i].missingText,
                          rows[i].satisfied ? palette::kOk : palette::kWarn, 2, 1.0F);
        m_canvas.DrawRightText(y, rows[i].okText);
    }

    if (state.pendingUnlockConfirm)
    {
        DrawAction(153, "Click Trackball: Confirm Unlock", true, palette::kWarn);
    }
    else if (eval.effective_locked_status)
    {
        DrawAction(153, "Lock State: LOCKED  →  Unlock", true);
    }
    else
    {
        DrawAction(153, "Lock State: UNLOCKED  →  Lock", true);
    }

    DrawWarning(179, "Unlock requires physical confirmation");
    m_canvas.DrawText(28, 195, "and forces Wipe Data.", palette::kWarn);
    DrawFooter("Enter: Review lock · Backspace: Back");
}

} // namespace gbx::bootloader
