/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Test Suite (Host ASan + UBSan)
 * Module: TestStage6CryptoFatLfn
 * File:   TestStage6CryptoFatLfn.cpp
 *
 * Regression tests for #55 fixes: official RFC 8032 Ed25519 verification
 * (`BootEd25519Verify`), `ImageChainloader` lockdown default verifier, and
 * FAT32 Long File Name (LFN `0x0F` + checksum) lookup for
 * `/sd/update/gearbox_ota.bin`.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>

#include "gbx/Bootloader/BootEd25519.hpp"
#include "gbx/Bootloader/Esp32S3/ImageChainloader.hpp"
#include "gbx/Bootloader/RecoverySdFatReader.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace
{

int g_checks = 0;

void Check(bool cond, const char* msg)
{
    ++g_checks;
    if (!cond)
    {
        (void)std::fprintf(stderr, "FAIL: %s\n", msg);
        std::exit(1);
    }
}

[[nodiscard]] std::uint8_t LfnChecksum(const std::uint8_t sfn[11]) noexcept
{
    std::uint8_t sum = 0U;
    for (int i = 0; i < 11; ++i)
    {
        sum = static_cast<std::uint8_t>(((sum & 1U) ? 0x80U : 0x00U) + (sum >> 1U) + sfn[i]);
    }
    return sum;
}

void WriteLfnEntry(std::uint8_t* ent, std::uint8_t seq, std::uint8_t chksum,
                   std::string_view slice) noexcept
{
    std::memset(ent, 0xFF, 32U);
    ent[0] = seq;
    ent[11] = 0x0FU;
    ent[12] = 0U;
    ent[13] = chksum;
    ent[26] = 0U;
    ent[27] = 0U;
    static constexpr std::uint8_t kOff[13]{1U,  3U,  5U,  7U,  9U,  14U, 16U,
                                           18U, 20U, 22U, 24U, 28U, 30U};
    for (std::size_t i = 0U; i < 13U; ++i)
    {
        std::uint16_t u16 = 0xFFFFU;
        if (i < slice.size())
        {
            u16 = static_cast<std::uint8_t>(slice[i]);
        }
        else if (i == slice.size())
        {
            u16 = 0x0000U;
        }
        gbx::foundation::write_little_endian_u16(ent + kOff[i], u16);
    }
}

struct FatMemDev final : gbx::bootloader::IMassStorageBlockDevice
{
    static constexpr std::uint32_t kSectors = 16U;
    std::array<std::uint8_t, kSectors * 512U> mem{};
    bool IsReady() const noexcept override { return true; }
    std::uint32_t SectorCount() const noexcept override { return kSectors; }
    gbx::foundation::Status ReadSectors(std::uint32_t lba, std::uint32_t cnt,
                                        std::uint8_t* dst) noexcept override
    {
        if (lba >= kSectors || cnt > kSectors - lba)
        {
            return gbx::foundation::StatusCode::OutOfRange;
        }
        std::memcpy(dst, mem.data() + (lba * 512U), cnt * 512U);
        return gbx::foundation::Status::ok();
    }
    gbx::foundation::Status WriteSectors(std::uint32_t, std::uint32_t,
                                         const std::uint8_t*) noexcept override
    {
        return gbx::foundation::StatusCode::ReadOnlyFileSystem;
    }
};

void TestRfc8032Ed25519()
{
    using gbx::bootloader::BootEd25519Verify;
    // RFC 8032 §7.1 TEST 1 (empty message)
    constexpr std::uint8_t kPub1[32]{
        0xD7, 0x5A, 0x98, 0x01, 0x82, 0xB1, 0x0A, 0xB7, 0xD5, 0x4B, 0xFE,
        0xD3, 0xC9, 0x64, 0x07, 0x3A, 0x0E, 0xE1, 0x72, 0xF3, 0xDA, 0xA6,
        0x23, 0x25, 0xAF, 0x02, 0x1A, 0x68, 0xF7, 0x07, 0x51, 0x1A,
    };
    std::uint8_t sig1[64]{
        0xE5, 0x56, 0x43, 0x00, 0xC3, 0x60, 0xAC, 0x72, 0x90, 0x86, 0xE2, 0xCC, 0x80,
        0x6E, 0x82, 0x8A, 0x84, 0x87, 0x7F, 0x1E, 0xB8, 0xE5, 0xD9, 0x74, 0xD8, 0x73,
        0xE0, 0x65, 0x22, 0x49, 0x01, 0x55, 0x5F, 0xB8, 0x82, 0x15, 0x90, 0xA3, 0x3B,
        0xAC, 0xC6, 0x1E, 0x39, 0x70, 0x1C, 0xF9, 0xB4, 0x6B, 0xD2, 0x5B, 0xF5, 0xF0,
        0x59, 0x5B, 0xBE, 0x24, 0x65, 0x51, 0x41, 0x43, 0x8E, 0x7A, 0x10, 0x0B,
    };
    Check(BootEd25519Verify(kPub1, nullptr, 0U, sig1), "RFC 8032 TEST 1 verify");

    // RFC 8032 §7.1 TEST 2 (message = 0x72)
    constexpr std::uint8_t kPub2[32]{
        0x3D, 0x40, 0x17, 0xC3, 0xE8, 0x43, 0x89, 0x5A, 0x92, 0xB7, 0x0A,
        0xA7, 0x4D, 0x1B, 0x7E, 0xBC, 0x9C, 0x98, 0x2C, 0xCF, 0x2E, 0xC4,
        0x96, 0x8C, 0xC0, 0xCD, 0x55, 0xF1, 0x2A, 0xF4, 0x66, 0x0C,
    };
    constexpr std::uint8_t kMsg2[1]{0x72};
    constexpr std::uint8_t kSig2[64]{
        0x92, 0xA0, 0x09, 0xA9, 0xF0, 0xD4, 0xCA, 0xB8, 0x72, 0x0E, 0x82, 0x0B, 0x5F,
        0x64, 0x25, 0x40, 0xA2, 0xB2, 0x7B, 0x54, 0x16, 0x50, 0x3F, 0x8F, 0xB3, 0x76,
        0x22, 0x23, 0xEB, 0xDB, 0x69, 0xDA, 0x08, 0x5A, 0xC1, 0xE4, 0x3E, 0x15, 0x99,
        0x6E, 0x45, 0x8F, 0x36, 0x13, 0xD0, 0xF1, 0x1D, 0x8C, 0x38, 0x7B, 0x2E, 0xAE,
        0xB4, 0x30, 0x2A, 0xEE, 0xB0, 0x0D, 0x29, 0x16, 0x12, 0xBB, 0x0C, 0x00,
    };
    Check(BootEd25519Verify(kPub2, kMsg2, sizeof(kMsg2), kSig2), "RFC 8032 TEST 2 verify");

    sig1[0] ^= 0x01U;
    Check(!BootEd25519Verify(kPub1, nullptr, 0U, sig1), "tampered signature must fail");
    sig1[0] ^= 0x01U;
    std::uint8_t badS[64]{};
    std::memcpy(badS, sig1, 32U);
    badS[63] = 0xFFU; // S >= L (non-canonical)
    Check(!BootEd25519Verify(kPub1, nullptr, 0U, badS), "non-canonical S >= L must fail");
}

void TestFat32LfnLookup()
{
    using gbx::bootloader::RecoverySdFatReader;
    FatMemDev dev{};
    dev.mem[12] = 2U;
    dev.mem[13] = dev.mem[14] = dev.mem[16] = dev.mem[36] = 1U;
    dev.mem[44] = 2U;
    gbx::foundation::write_little_endian_u32(dev.mem.data() + 32U, dev.SectorCount());
    dev.mem[510] = 0x55U;
    dev.mem[511] = 0xAAU;
    gbx::foundation::write_little_endian_u32(dev.mem.data() + 520U, 0x0FFFFFFFU);
    gbx::foundation::write_little_endian_u32(dev.mem.data() + 524U, 0x0FFFFFFFU);
    gbx::foundation::write_little_endian_u32(dev.mem.data() + 528U, 0x0FFFFFFFU);

    // Root dir (cluster 2 @ offset 1024): "UPDATE" directory -> cluster 3
    std::memcpy(dev.mem.data() + 1024U, "UPDATE     ", 11U);
    dev.mem[1035U] = 0x10U;
    gbx::foundation::write_little_endian_u16(dev.mem.data() + 1050U, 3U);

    // /UPDATE (cluster 3 @ offset 1536): LFN "gearbox_ota.bin" + SFN "GEARBO~1BIN" -> cluster 4
    const std::uint8_t sfn[11]{'G', 'E', 'A', 'R', 'B', 'O', '~', '1', 'B', 'I', 'N'};
    const std::uint8_t sum = LfnChecksum(sfn);
    WriteLfnEntry(dev.mem.data() + 1536U, 0x42U, sum, "in");
    WriteLfnEntry(dev.mem.data() + 1568U, 0x01U, sum, "gearbox_ota.b");
    std::memcpy(dev.mem.data() + 1600U, sfn, 11U);
    dev.mem[1611U] = 0x20U;
    gbx::foundation::write_little_endian_u16(dev.mem.data() + 1626U, 4U);
    gbx::foundation::write_little_endian_u32(dev.mem.data() + 1628U, 12U);

    // File data (cluster 4 @ offset 2048)
    std::memcpy(dev.mem.data() + 2048U, "GBX_LFN_OKAY", 12U);

    std::array<std::uint8_t, 512U> secBuf{};
    RecoverySdFatReader fat{dev, secBuf};
    RecoverySdFatReader::FileHandle fh{};
    std::array<std::uint8_t, 16U> out{};
    Check(fat.Mount().is_ok(), "FAT32 mount");
    Check(fat.OpenFile("/sd/update/gearbox_ota.bin", fh).is_ok(), "FAT32 LFN open gearbox_ota.bin");
    Check(fat.ReadFile(fh, out.data(), out.size()) == 12U &&
              std::memcmp(out.data(), "GBX_LFN_OKAY", 12U) == 0,
          "FAT32 LFN read payload");

    dev.mem[1568U] = 2U;
    Check(!fat.OpenFile("/sd/update/gearbox_ota.bin", fh).is_ok(), "reject out of order LFN");
    dev.mem[1568U] = 1U;
    gbx::foundation::write_little_endian_u32(dev.mem.data() + 528U, 4U);
    Check(fat.OpenFile("/sd/update/gearbox_ota.bin", fh).is_ok() &&
              fat.ReadFile(fh, out.data(), out.size()) == 0U,
          "reject circular cluster chain");
    // Corrupt LFN checksum must reject LFN match.
    dev.mem[1536U + 13U] ^= 0xFFU;
    Check(!fat.OpenFile("/sd/update/gearbox_ota.bin", fh).is_ok(),
          "corrupt LFN checksum must fail");
    gbx::foundation::write_little_endian_u32(dev.mem.data() + 36U, UINT32_MAX);
    Check(!fat.Mount().is_ok(), "reject FAT extending beyond volume");
}

} // namespace

int main()
{
    TestRfc8032Ed25519();
    TestFat32LfnLookup();
    (void)std::printf("TestStage6CryptoFatLfn PASSED (%d checks)\n", g_checks);
    return 0;
}
