/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   RecoveryRendererScreens.cpp
 *
 * Secondary Recovery UI screens: wipe progress, microSD OTA update,
 * A/B slot manager, crash minidump/boot log viewer, and security lockdown.
 */
#include "gbx/Bootloader/RecoveryRenderer.hpp"

#include "RecoveryRendererInternal.hpp"
#include "gbx/Bootloader/LockdownPolicy.hpp"

namespace gbx::bootloader
{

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
    // Widen numerator to u64 to prevent overflow when totalSectors is large.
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
    DrawHeader(state, "Apply update from microSD", internal::SlotTag(state), false);

    m_canvas.DrawText(8, 52, "PACKAGE", palette::kBlue);
    TextBuffer<40> sizeText;
    internal::AppendMegabytes(sizeText, sd.package_size_bytes);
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

namespace
{

void DrawSlotCard(Canvas& canvas, const BootOtaMetadata& ota, i32 idx, i32 baseY) noexcept
{
    const BootSlotRecord& rec = ota.slots[idx];
    const bool isActive = (static_cast<i32>(ota.active_slot) == idx);
    const bool isLkg = (static_cast<i32>(ota.last_known_good_slot) == idx);

    canvas.DrawText(8, baseY, (idx == 0) ? "Slot A  0x020000" : "Slot B  0x220000", palette::kBlue);

    if (isActive)
    {
        canvas.DrawRightText(baseY, isLkg ? "Active / LKG" : "Active", palette::kOk);
    }
    else
    {
        TextBuffer<28> attempts;
        attempts.Set("Attempts left: ");
        attempts.AppendUint(rec.remaining_boot_attempts);
        attempts.Append('/');
        attempts.AppendUint(ota.max_boot_attempts);
        canvas.DrawRightText(baseY, attempts.CStr(),
                             rec.is_bootable() ? palette::kInk : palette::kWarn);
    }

    const u16 healthColor = (rec.health_state == BootSlotHealthState::ConfirmedHealthy)
                                ? palette::kInk
                                : palette::kWarn;
    canvas.DrawText(8, baseY + 17, internal::HealthName(rec.health_state), healthColor);

    TextBuffer<24> rollbacks;
    rollbacks.Set("Rollbacks: ");
    rollbacks.AppendUint(rec.rollback_counter);
    canvas.DrawRightText(baseY + 17, rollbacks.CStr());
}

} // namespace

void RecoveryRenderer::RenderSlotManager(const RecoveryRenderState& state) noexcept
{
    TextBuffer<20> tag;
    tag.Set("Active: ");
    tag.Append(state.otaValid ? internal::SlotLetter(state.ota.active_slot) : "?");
    DrawHeader(state, "A/B Boot Slot Manager", tag.CStr(), false);

    if (!state.otaValid)
    {
        DrawWarning(60, "Invalid boot_meta");
        m_canvas.DrawText(8, 86, "Slot switching disabled until repaired.", palette::kMeta);
        DrawAction(195, "Return to Recovery", true);
        DrawFooter("Enter: Return · Backspace: Back");
        return;
    }

    DrawSlotCard(m_canvas, state.ota, 0, 50);
    DrawSlotCard(m_canvas, state.ota, 1, 93);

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
    DrawHeader(state, "Crash minidump & boot log", internal::SlotTag(state), false);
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
            const BootEventRecord* rec =
                internal::EventFromNewest(state.eventLog, state.logScroll + row);
            if (!rec)
            {
                break;
            }

            TextBuffer<48> line;
            line.AppendUint(rec->sequence_number);
            line.Append((rec->slot == 1) ? "  B  " : ((rec->slot == 2) ? "  R  " : "  A  "));
            line.Append(internal::HealthName(static_cast<BootSlotHealthState>(rec->to_state)));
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
