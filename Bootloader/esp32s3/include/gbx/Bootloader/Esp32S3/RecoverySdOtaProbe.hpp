/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   RecoverySdOtaProbe.hpp
 *
 * Standalone microSD FAT32 pre-flight verifier for Recovery ApplyUpdateSd and
 * USB Mass Storage rescue banner rendering. Streams payload SHA-256 and
 * validates the Ed25519 signature trailer before enabling installation.
 * Zero heap allocation; reuses caller-supplied scratch buffer.
 */

#pragma once

#include <array>
#include <span>

#include "gbx/Bootloader/BootCrypto.hpp"
#include "gbx/Bootloader/BootEd25519.hpp"
#include "gbx/Bootloader/BootImage.hpp"
#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/RecoverySdSpi.hpp"
#include "gbx/Bootloader/RecoveryRenderer.hpp"
#include "gbx/Bootloader/RecoverySdFatReader.hpp"

namespace gbx::bootloader::esp32s3::diagnostics
{

inline constexpr u32 kMaxSdOtaBytes = 2U * 1024U * 1024U;
inline constexpr const char* kSdOtaPrimaryPath = "/sd/update/gearbox_ota.bin";

inline void VerifySdOtaTrailer(RecoverySdFatReader& fat, RecoverySdFatReader::FileHandle& file,
                               u32 fileSize, const BootControlBlock& bcb, HardwareBringup& hw,
                               std::span<u8> chunkBuf, SdUpdateInfo& out) noexcept
{
    if (fileSize < kMinImageBytes + kBootSignatureEnvelopeBytes)
    {
        CopyString(out.reason, sizeof(out.reason), "OTA trailer missing");
        return;
    }
    const u32 payloadLen = fileSize - static_cast<u32>(kBootSignatureEnvelopeBytes);
    Sha256 sha{};
    for (u32 rem = payloadLen; rem > 0U;)
    {
        hw.FeedWatchdog();
        const usize want = (rem < chunkBuf.size()) ? static_cast<usize>(rem) : chunkBuf.size();
        const usize got = fat.ReadFile(file, chunkBuf.data(), want);
        if (got == 0U || got > want)
        {
            CopyString(out.reason, sizeof(out.reason), "SD read error");
            return;
        }
        if (rem == payloadLen && FirmwareVersion(chunkBuf.first(got)) == 0)
        {
            CopyString(out.reason, sizeof(out.reason), "Invalid image or version");
            return;
        }
        sha.Update(chunkBuf.data(), got);
        rem -= static_cast<u32>(got);
    }
    std::array<u8, kBootSignatureEnvelopeBytes> rawEnv{};
    for (usize readOff = 0U; readOff < rawEnv.size();)
    {
        const usize got = fat.ReadFile(file, rawEnv.data() + readOff, rawEnv.size() - readOff);
        if (got == 0U)
        {
            CopyString(out.reason, sizeof(out.reason), "OTA trailer truncated");
            return;
        }
        readOff += got;
    }
    BootImageSignatureEnvelope env{};
    if (!ParseSignatureEnvelopeTrailer(rawEnv.data(), rawEnv.size(), env) || !env.VerifyCrc32() ||
        env.payload_size_bytes != payloadLen)
    {
        CopyString(out.reason, sizeof(out.reason), "Invalid OTA signature trailer");
        return;
    }
    Sha256Digest actualSha{};
    sha.Finalize(actualSha);
    if (!DigestEquals(actualSha, env.payload_sha256))
    {
        CopyString(out.reason, sizeof(out.reason), "SHA-256 mismatch");
        return;
    }
    out.sha256_match = true;
    if (bcb.owner_key_present == 0U)
    {
        CopyString(out.reason, sizeof(out.reason), "Owner key missing");
        return;
    }
    if (!BootEd25519Verify(bcb.ed25519_owner_pubkey.data(), actualSha.data(), actualSha.size(),
                           env.ed25519_signature.data()))
    {
        CopyString(out.reason, sizeof(out.reason), "Ed25519 signature invalid");
        return;
    }
    out.signature_verified = true;
    CopyString(out.reason, sizeof(out.reason), "Verified");
}

inline void ProbeSdOtaPackage(HardwareBringup& hw, RecoveryRenderState& state,
                              std::span<u8> scratch) noexcept
{
    SdUpdateInfo info{};
    CopyString(info.path, sizeof(info.path), kSdOtaPrimaryPath);
    if (scratch.size() < kMscSectorBytes + 512U)
    {
        CopyString(info.reason, sizeof(info.reason), "Scratch buffer too small");
        state.sdUpdate = info;
        return;
    }
    RecoverySdSpi sd{};
    if (!sd.Init().is_ok())
    {
        CopyString(info.reason, sizeof(info.reason), "microSD card not found");
        state.sdUpdate = info;
        return;
    }
    std::span<u8, kMscSectorBytes> fatBuf{scratch.data(), kMscSectorBytes};
    RecoverySdFatReader fat{sd, fatBuf};
    if (!fat.Mount().is_ok())
    {
        CopyString(info.reason, sizeof(info.reason), "FAT32 mount failed");
        state.sdUpdate = info;
        return;
    }
    info.sd_mounted = true;
    RecoverySdFatReader::FileHandle file{};
    if (!fat.OpenFile(kSdOtaPrimaryPath, file).is_ok())
    {
        CopyString(info.reason, sizeof(info.reason), "gearbox_ota.bin not found");
        state.sdUpdate = info;
        return;
    }
    info.package_present = true;
    info.package_size_bytes = file.fileSizeBytes;
    if (file.fileSizeBytes == 0U || file.fileSizeBytes > kMaxSdOtaBytes)
    {
        CopyString(info.reason, sizeof(info.reason), "Package size out of range");
        state.sdUpdate = info;
        return;
    }
    VerifySdOtaTrailer(fat, file, file.fileSizeBytes, state.bcb, hw,
                       scratch.subspan(kMscSectorBytes, 512U), info);
    state.sdUpdate = info;
}

inline void DrawRescueMscBanner(u16* framebuffer, IBootDisplay& display) noexcept
{
    Canvas canvas{framebuffer};
    canvas.Clear(palette::kBlack);
    canvas.FillRect(0, 0, kRecoveryDisplayWidth, 34, palette::kBar);
    canvas.DrawText(8, 10, "USB Mass Storage Active", palette::kBlue, 2);
    canvas.DrawRule(34);
    canvas.DrawText(8, 72, "microSD exposed via USB BOT", palette::kInk, 2);
    canvas.DrawText(8, 96, "Unmount safely on host before exit.", palette::kMeta, 2);
    canvas.DrawRule(210);
    canvas.DrawText(8, 218, "Back / Trackball Click: Stop MSC", palette::kWarn, 2);
    display.BlitRgb565(framebuffer);
}

} // namespace gbx::bootloader::esp32s3::diagnostics
