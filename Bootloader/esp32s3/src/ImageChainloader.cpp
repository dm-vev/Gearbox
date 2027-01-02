/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   ImageChainloader.cpp
 *
 * Validates ESP32-S3 ROM flash images (header, segment bounds avoiding Stage2
 * IRAM/DRAM overlap, XOR checksum, and lockdown Ed25519 signature), programs
 * MMU XIP mappings, loads RAM segments, and jumps to the kernel entry point.
 */

#include "gbx/Bootloader/Esp32S3/ImageChainloader.hpp"

#include <cstring>

#include "gbx/Bootloader/BootEd25519.hpp"
#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"
#include "gbx/Bootloader/Esp32S3/RomApi.hpp"
#include "gbx/Bootloader/OtaUpdateManager.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::bootloader::esp32s3
{
Status ImageChainloader::ReadXorSegment(u32 flashOffset, u32 len, u8& xorAcc, u32 copyTargetAddr,
                                        bool doCopy) noexcept
{
    alignas(4) u8 chunk[256];
    u32 done = 0;

    while (done < len)
    {
        const u32 remaining = len - done;
        const u32 step = (remaining > sizeof(chunk)) ? sizeof(chunk) : remaining;
        const Status st = m_flash.Read(flashOffset + done, chunk, step);
        if (!st.is_ok())
        {
            return st;
        }

        for (u32 i = 0; i < step; ++i)
        {
            xorAcc ^= chunk[i];
        }

#if defined(__XTENSA__)
        if (doCopy)
        {
            const uintptr_t dstAddr = static_cast<uintptr_t>(copyTargetAddr + done);
            if ((dstAddr & 3) == 0 && (step & 3) == 0)
            {
                // Word-wise store is always safe on Xtensa IRAM and DRAM.
                auto* dstWords = reinterpret_cast<volatile u32*>(dstAddr);
                const auto* srcWords = reinterpret_cast<const u32*>(chunk);
                const u32 words = step / 4;
                for (u32 w = 0; w < words; ++w)
                {
                    dstWords[w] = srcWords[w];
                }
            }
            else
            {
                std::memcpy(reinterpret_cast<u8*>(dstAddr), chunk, step);
            }
        }
#else
        (void)copyTargetAddr;
        (void)doCopy;
#endif

        done += step;
    }

    return Status::ok();
}

#if defined(__XTENSA__)
namespace
{
[[nodiscard]] Status MapFlashMmuWindow(bool isIbus, u32 loadAddr, u32 absOff, u32 dataLen) noexcept
{
    const u32 vaddrStart = loadAddr & ~(kFlashMmuPageBytes - 1);
    const u32 vaddrEnd = (loadAddr + dataLen + kFlashMmuPageBytes - 1) & ~(kFlashMmuPageBytes - 1);
    const u32 pages = (vaddrEnd - vaddrStart) / kFlashMmuPageBytes;
    const u32 paddrStart = absOff & ~(kFlashMmuPageBytes - 1);
    const int rc =
        isIbus ? Cache_Ibus_MMU_Set(kSocMmuAccessFlash, vaddrStart, paddrStart, 64, pages, 0)
               : Cache_Dbus_MMU_Set(kSocMmuAccessFlash, vaddrStart, paddrStart, 64, pages, 0);
    return (rc == 0) ? Status::ok() : StatusCode::InputOutputError;
}

void EnableCachesAfterMap() noexcept
{
    Cache_Owner_Init();
    Cache_Occupy_ICache_MEMORY(1u << 0, 0);
    regs::ClearBits(regs::kExtmemIcacheCtrl1Reg,
                    regs::kExtmemIcacheShutCore0Bus | regs::kExtmemIcacheShutCore1Bus);
    regs::ClearBits(regs::kExtmemDcacheCtrl1Reg,
                    regs::kExtmemDcacheShutCore0Bus | regs::kExtmemDcacheShutCore1Bus);
    Cache_Set_Default_Mode();
    Cache_Enable_Defalut_ICache_Mode();
    Cache_Invalidate_ICache_All();
    Cache_Invalidate_DCache_All();
    Cache_Enable_ICache(0);
    Cache_Enable_DCache(0);
    asm volatile("memw; isync" ::: "memory");
}
} // namespace
#endif

Status ImageChainloader::Validate(u32 partitionOffset, u32 partitionSize,
                                  ChainloadValidation& out) noexcept
{
    return InspectImage(m_flash, partitionOffset, partitionSize, out);
}

Status ImageChainloader::ValidateLockdownSignature(u32 partitionOffset, u32 partitionSize,
                                                   u32 payloadBytes,
                                                   const BootControlBlock& bcb) noexcept
{
    if (bcb.lock_state != BootloaderLockState::ProductionLockdown)
    {
        return Status::ok();
    }
    if (payloadBytes > partitionSize ||
        (partitionSize - payloadBytes) < static_cast<u32>(kBootSignatureEnvelopeBytes))
    {
        return StatusCode::SignatureVerificationFailed;
    }

    usize verifiedPayloadLen = 0U;
    Sha256Digest sha{};
    const u32 totalWithTrailer = payloadBytes + static_cast<u32>(kBootSignatureEnvelopeBytes);
    const Ed25519VerifyFn activeVerifier =
        (m_verifier != nullptr) ? m_verifier : &BootEd25519Verify;
    const SignatureCheckResult res = OtaUpdateManager::VerifyFlashedTrailer(
        m_flash, partitionOffset, totalWithTrailer, bcb, activeVerifier, verifiedPayloadLen, sha);
    return (res == SignatureCheckResult::Verified) ? Status::ok()
                                                   : StatusCode::SignatureVerificationFailed;
}

Status ImageChainloader::ValidateSlot(u32 partitionOffset, u32 partitionSize,
                                      const ChainloadValidation& info) noexcept
{
    BootMetadataStore store(m_flash);
    const auto* recovery = find_partition(BootPartitionId::Recovery);
    if (partitionOffset != recovery->offset_bytes)
    {
        BootOtaMetadata meta{};
        if (!store.LoadOta(meta))
            return StatusCode::CheckpointCorrupt;
        const auto idx = static_cast<usize>(meta.active_slot);
        const auto& rec = meta.slots[idx];
        const bool factorySeed = rec.health_state == BootSlotHealthState::ConfirmedHealthy &&
                                 rec.image_crc32 == 0 && rec.image_sha256 == Sha256Digest{};
        if ((rec.health_state != BootSlotHealthState::ConfirmedHealthy &&
             rec.health_state != BootSlotHealthState::PendingVerify) ||
            partitionOffset != kDefaultFlashPartitionTable[2 + idx].offset_bytes ||
            rec.image_size_bytes != info.totalImageBytes ||
            (!factorySeed && rec.image_crc32 != info.crc32))
        {
            return StatusCode::ChecksumMismatch;
        }
    }
    BootControlBlock bcb{};
    if (!store.LoadControlBlock(bcb))
    {
        return partitionOffset == recovery->offset_bytes ? Status::ok()
                                                         : Status{StatusCode::CheckpointCorrupt};
    }
    if (bcb.lock_state == BootloaderLockState::ProductionLockdown)
    {
        const Status st =
            ValidateLockdownSignature(partitionOffset, partitionSize, info.totalImageBytes, bcb);
        if (!st.is_ok())
        {
            return st;
        }
    }
    return Status::ok();
}

Status ImageChainloader::Chainload(u32 partitionOffset, u32 partitionSize) noexcept
{
    ChainloadValidation info{};
    Status st = Validate(partitionOffset, partitionSize, info);
    if (!st.is_ok())
    {
        return st;
    }

    st = ValidateSlot(partitionOffset, partitionSize, info);
    if (!st.is_ok())
        return st;
#if defined(__XTENSA__)
    Cache_Disable_ICache();
    Cache_Disable_DCache();
    Cache_MMU_Init();
    u32 relOff = kEspImageHeaderBytes;
    u8 xorAcc = 0U;
    for (u8 s = 0; s < info.segmentCount; ++s)
    {
        u8 segHdr[kEspSegmentHeaderBytes]{};
        st = m_flash.Read(partitionOffset + relOff, segHdr, sizeof(segHdr));
        if (!st.is_ok())
        {
            return st;
        }
        const u32 loadAddr = foundation::read_little_endian_u32(segHdr + 0);
        const u32 dataLen = foundation::read_little_endian_u32(segHdr + 4);
        relOff += kEspSegmentHeaderBytes;
        const u32 absOff = partitionOffset + relOff;
        if (IsIromAddr(loadAddr, dataLen) || IsDromAddr(loadAddr, dataLen))
        {
            st = MapFlashMmuWindow(IsIromAddr(loadAddr, dataLen), loadAddr, absOff, dataLen);
        }
        else if (loadAddr != 0)
        {
            st = ReadXorSegment(absOff, dataLen, xorAcc, loadAddr, true);
        }
        if (!st.is_ok())
        {
            return st;
        }
        relOff += dataLen;
    }
    EnableCachesAfterMap();
    HardwareBringup& hw = HardwareBringup::Instance();
    hw.Log("[Stage2] Jumping to entry ");
    hw.LogHex(info.entryAddr);
    hw.LogLine("");
    hw.DelayUs(2000);
    using EntryFn = void (*)();
    reinterpret_cast<EntryFn>(static_cast<uintptr_t>(info.entryAddr))();
    for (;;)
    {
    }
#else
    return Status::ok();
#endif
}

} // namespace gbx::bootloader::esp32s3
