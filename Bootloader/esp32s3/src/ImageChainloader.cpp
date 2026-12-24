#include "gbx/Bootloader/Esp32S3/ImageChainloader.hpp"

#include <cstring>

#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"
#include "gbx/Bootloader/Esp32S3/RomApi.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

constexpr u32 kEspImageHeaderBytes = 24;
constexpr u32 kEspSegmentHeaderBytes = 8;
constexpr u8 kEspMaxSegments = 16;
constexpr u8 kEspChecksumSeed = 0xEF;
constexpr u32 kEspDramEnd = 0x3FCE0000;
constexpr u32 kEspIramEnd = 0x403DC000;

} // namespace

bool ImageChainloader::RangesOverlap(u32 aStart, u32 aEnd, u32 bStart, u32 bEnd) noexcept
{
    return aStart < bEnd && bStart < aEnd;
}

bool ImageChainloader::IsIromAddr(u32 addr, u32 len) noexcept
{
    return addr >= kEspIromBase && addr < kEspIromEnd && len <= (kEspIromEnd - addr);
}

bool ImageChainloader::IsDromAddr(u32 addr, u32 len) noexcept
{
    return addr >= kEspDromBase && addr < kEspDromEnd && len <= (kEspDromEnd - addr);
}

bool ImageChainloader::IsSafeRamSegment(u32 addr, u32 len) noexcept
{
    if (len == 0 || len > (0xFFFFFFFF - addr))
    {
        return false;
    }

    const u32 end = addr + len;
    if (addr >= kEspIramBase && end <= kEspIramEnd)
    {
        return !RangesOverlap(addr, end, kEspIramStage2Start, kEspIramStage2End);
    }

    if (addr >= kEspDramBase && end <= kEspDramEnd)
    {
        return !RangesOverlap(addr, end, kEspDramStage2Start, kEspDramStage2End);
    }

    return false;
}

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

Status ImageChainloader::Validate(u32 partitionOffset, u32 partitionSize,
                                  ChainloadValidation& out) noexcept
{
    out = {};
    if (partitionSize < kEspImageHeaderBytes + 16)
    {
        return StatusCode::InvalidArgument;
    }

    u8 hdr[kEspImageHeaderBytes]{};
    Status st = m_flash.Read(partitionOffset, hdr, sizeof(hdr));
    if (!st.is_ok())
    {
        return st;
    }

    if (hdr[0] != kEspImageMagic)
    {
        return StatusCode::InvalidElfHeader;
    }

    const u8 segCount = hdr[1];
    if (segCount == 0 || segCount > kEspMaxSegments)
    {
        return StatusCode::InvalidElfHeader;
    }

    const u32 entryAddr = foundation::read_little_endian_u32(hdr + 4);
    if (entryAddr == 0)
    {
        return StatusCode::InvalidElfHeader;
    }

    u32 relOff = kEspImageHeaderBytes;
    u8 xorAcc = kEspChecksumSeed;

    for (u8 s = 0; s < segCount; ++s)
    {
        if (relOff + kEspSegmentHeaderBytes > partitionSize)
        {
            return StatusCode::InvalidElfHeader;
        }

        u8 segHdr[kEspSegmentHeaderBytes]{};
        st = m_flash.Read(partitionOffset + relOff, segHdr, sizeof(segHdr));
        if (!st.is_ok())
        {
            return st;
        }

        const u32 loadAddr = foundation::read_little_endian_u32(segHdr + 0);
        const u32 dataLen = foundation::read_little_endian_u32(segHdr + 4);
        relOff += kEspSegmentHeaderBytes;

        if (dataLen > partitionSize - relOff)
        {
            return StatusCode::InvalidElfHeader;
        }

        if (IsIromAddr(loadAddr, dataLen) || IsDromAddr(loadAddr, dataLen))
        {
            const u32 absOff = partitionOffset + relOff;
            if ((absOff & (kFlashMmuPageBytes - 1)) != (loadAddr & (kFlashMmuPageBytes - 1)))
            {
                return StatusCode::InvalidElfHeader;
            }
        }
        else if (loadAddr != 0 && !IsSafeRamSegment(loadAddr, dataLen))
        {
            return StatusCode::InvalidElfHeader;
        }

        st = ReadXorSegment(partitionOffset + relOff, dataLen, xorAcc, 0, false);
        if (!st.is_ok())
        {
            return st;
        }

        relOff += dataLen;
    }

    const u32 checksumRelOff = relOff | 0x0F;
    if (checksumRelOff >= partitionSize)
    {
        return StatusCode::InvalidElfHeader;
    }

    u8 storedChecksum = 0;
    st = m_flash.Read(partitionOffset + checksumRelOff, &storedChecksum, 1);
    if (!st.is_ok())
    {
        return st;
    }

    if (storedChecksum != xorAcc)
    {
        return StatusCode::InvalidElfHeader;
    }

    out.entryAddr = entryAddr;
    out.segmentCount = segCount;
    out.totalImageBytes = checksumRelOff + 1;
    out.checksumValid = true;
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

#if defined(__XTENSA__)
    Cache_Disable_ICache();
    Cache_Disable_DCache();
    Cache_MMU_Init();

    u32 relOff = kEspImageHeaderBytes;
    u8 xorAcc = kEspChecksumSeed;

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
        if (IsIromAddr(loadAddr, dataLen))
        {
            const u32 vaddrStart = loadAddr & ~(kFlashMmuPageBytes - 1);
            const u32 vaddrEnd =
                (loadAddr + dataLen + kFlashMmuPageBytes - 1) & ~(kFlashMmuPageBytes - 1);
            const u32 pages = (vaddrEnd - vaddrStart) / kFlashMmuPageBytes;
            const u32 paddrStart = absOff & ~(kFlashMmuPageBytes - 1);
            if (Cache_Ibus_MMU_Set(kSocMmuAccessFlash, vaddrStart, paddrStart, 64, pages, 0) != 0)
            {
                return StatusCode::InputOutputError;
            }
        }
        else if (IsDromAddr(loadAddr, dataLen))
        {
            const u32 vaddrStart = loadAddr & ~(kFlashMmuPageBytes - 1);
            const u32 vaddrEnd =
                (loadAddr + dataLen + kFlashMmuPageBytes - 1) & ~(kFlashMmuPageBytes - 1);
            const u32 pages = (vaddrEnd - vaddrStart) / kFlashMmuPageBytes;
            const u32 paddrStart = absOff & ~(kFlashMmuPageBytes - 1);
            if (Cache_Dbus_MMU_Set(kSocMmuAccessFlash, vaddrStart, paddrStart, 64, pages, 0) != 0)
            {
                return StatusCode::InputOutputError;
            }
        }
        else if (loadAddr == 0)
        {
            // Alignment padding segment emitted by esptool elf2image.
        }
        else
        {
            st = ReadXorSegment(absOff, dataLen, xorAcc, loadAddr, true);
            if (!st.is_ok())
            {
                return st;
            }
        }

        relOff += dataLen;
    }

    // Assign ICache SRAM bank 0 (0x40370000..0x40373FFF) and un-gate IBUS/DBUS.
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

    HardwareBringup& hw = HardwareBringup::Instance();
    hw.Log("[Stage2] Jumping to entry ");
    hw.LogHex(info.entryAddr);
    hw.LogLine("");
    hw.DelayUs(2000);

    using EntryFn = void (*)();
    const auto entry = reinterpret_cast<EntryFn>(static_cast<uintptr_t>(info.entryAddr));
    entry();

    for (;;)
    {
    }
#else
    return Status::ok();
#endif
}

} // namespace gbx::bootloader::esp32s3
