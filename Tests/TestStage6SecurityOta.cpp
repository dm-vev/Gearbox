/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Test Suite (Host ASan + UBSan)
 * Module: TestStage6SecurityOta
 * File:   TestStage6SecurityOta.cpp
 *
 * Verification of Stage 6 Security (ESP32-S3 eFuse HMAC, SHA-1, RFC 6238
 * SHA-1/256/512 TOTP vectors, `/sd/sys/vault.enc`, KDBX4, Keymaster Flash
 * persistence + panic wipe), A/B OTA streaming + anti-rollback + 3-boot
 * rollback, Chainloader Ed25519 lockdown, and Recovery FAT32/MSC BOT.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string_view>

#include "BootloaderTestHarness.hpp"
#include "gbx/Api/Security/Sha1Engine.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellLiveContext.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/SecurityVault/KdbxCodec.hpp"
#include "gbx/Applications/SecurityVault/TotpVaultPersistence.hpp"
#include "gbx/Bootloader/BootCrypto.hpp"
#include "gbx/Bootloader/BootDecisionEngine.hpp"
#include "gbx/Bootloader/Esp32S3/ImageChainloader.hpp"
#include "gbx/Bootloader/OtaUpdateManager.hpp"
#include "gbx/Bootloader/RecoverySdFatReader.hpp"
#include "gbx/Bootloader/UsbMscBotProtocol.hpp"
#include "gbx/Environment/SecurityVaultService/KeymasterStore.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Hardware/Realizations/Esp32S3HmacEfuse.hpp"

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

[[nodiscard]] std::span<const std::uint8_t> AsBytes(std::string_view s) noexcept
{
    return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};
}

[[nodiscard]] bool MockEd25519Verify(const std::uint8_t pub[32], const std::uint8_t* msg,
                                     std::size_t len, const std::uint8_t sig[64]) noexcept
{
    for (std::size_t i = 0U; len > 0U && i < 64U; ++i)
    {
        if (sig[i] != static_cast<std::uint8_t>(msg[i % len] ^ pub[i % 32U]))
        {
            return false;
        }
    }
    return len > 0U;
}

void MockEd25519Sign(const std::uint8_t pub[32], const std::uint8_t* msg, std::size_t len,
                     std::uint8_t sig[64]) noexcept
{
    for (std::size_t i = 0U; i < 64U; ++i)
    {
        sig[i] = static_cast<std::uint8_t>(msg[i % len] ^ pub[i % 32U]);
    }
}

struct MemoryFlash final : gbx::bootloader::IBootFlashStorage
{
    static constexpr std::uint32_t kSector = 4096U, kMaxSize = 0x500000U;
    std::array<std::uint8_t, kMaxSize>* buf{};
    MemoryFlash()
        : buf(new std::array<std::uint8_t, kMaxSize>{})
    {
        buf->fill(0xFFU);
    }
    ~MemoryFlash() override { delete buf; }
    std::uint32_t TotalBytes() const noexcept override { return kMaxSize; }
    std::uint32_t SectorBytes() const noexcept override { return kSector; }
    gbx::foundation::Status Read(std::uint32_t o, std::uint8_t* d, std::size_t n) noexcept override
    {
        return (o <= kMaxSize && n <= kMaxSize - o)
                   ? (std::memcpy(d, buf->data() + o, n), gbx::foundation::Status::ok())
                   : gbx::foundation::Status{gbx::foundation::StatusCode::OutOfRange};
    }
    gbx::foundation::Status EraseSector(std::uint32_t o) noexcept override
    {
        return ((o % kSector) == 0U && o + kSector <= kMaxSize)
                   ? (std::memset(buf->data() + o, 0xFF, kSector), gbx::foundation::Status::ok())
                   : gbx::foundation::Status{gbx::foundation::StatusCode::OutOfRange};
    }
    gbx::foundation::Status Write(std::uint32_t o, const std::uint8_t* s,
                                  std::size_t n) noexcept override
    {
        return (o <= kMaxSize && n <= kMaxSize - o)
                   ? (std::memcpy(buf->data() + o, s, n), gbx::foundation::Status::ok())
                   : gbx::foundation::Status{gbx::foundation::StatusCode::OutOfRange};
    }
};

struct MemoryBlockDev final : gbx::bootloader::IMassStorageBlockDevice
{
    static constexpr std::uint32_t kSectors = 64U;
    std::array<std::uint8_t, kSectors * 512U> mem{};
    bool IsReady() const noexcept override { return true; }
    std::uint32_t SectorCount() const noexcept override { return kSectors; }
    gbx::foundation::Status Copy(std::uint32_t lba, std::uint32_t cnt, bool wr, std::uint8_t* dst,
                                 const std::uint8_t* src) noexcept
    {
        if (lba >= kSectors || cnt > kSectors - lba)
        {
            return gbx::foundation::StatusCode::OutOfRange;
        }
        auto* p = mem.data() + (lba * 512U);
        wr ? std::memcpy(p, src, cnt * 512U) : std::memcpy(dst, p, cnt * 512U);
        return gbx::foundation::Status::ok();
    }
    gbx::foundation::Status ReadSectors(std::uint32_t l, std::uint32_t c,
                                        std::uint8_t* d) noexcept override
    {
        return Copy(l, c, false, d, nullptr);
    }
    gbx::foundation::Status WriteSectors(std::uint32_t l, std::uint32_t c,
                                         const std::uint8_t* s) noexcept override
    {
        return Copy(l, c, true, nullptr, s);
    }
};

#include "Stage6VaultChecks.hpp"

void CheckRollback(MemoryFlash& flash)
{
    using namespace gbx::bootloader;
    BootMetadataStore store{flash};
    BootOtaMetadata meta{};
    BootControlBlock bcb{};
    Check(store.LoadOta(meta) && meta.active_slot == BootSlotId::SlotB &&
              meta.slots[1].health_state == BootSlotHealthState::PendingVerify,
          "fresh OTA selects pending B");
    BootSelector sel{flash};
    const BootTrackballState none{};
    Check(sel.SelectTarget(none, 1U).target == BootSlotId::SlotB &&
              sel.SelectTarget(none, 1U).target == BootSlotId::SlotB &&
              sel.SelectTarget(none, 1U).target == BootSlotId::SlotB &&
              sel.SelectTarget(none, 1U).target == BootSlotId::SlotA,
          "3-boot rollback to SlotA");
    Check(store.LoadOta(meta) && meta.active_slot == BootSlotId::SlotA &&
              meta.slots[0].health_state == BootSlotHealthState::ConfirmedHealthy &&
              meta.slots[0].rollback_counter == 7U && meta.slots[1].rollback_counter == 1U,
          "failed B increments only B, active A retains its own counter");
    (*flash.buf)[kOtaMetaPrimaryOffset] ^= 1U;
    Check(store.LoadOta(meta) && meta.slots[0].rollback_counter == 7U, "backup OTA metadata");
    (*flash.buf)[kOtaMetaBackupOffset] ^= 1U;
    Check(!store.LoadOta(meta) && store.LoadControlBlock(bcb) &&
              bcb.lock_state == BootloaderLockState::ProductionLockdown,
          "independent BCB integrity");
}

auto SignedImage(const gbx::bootloader::BootControlBlock& bcb)
{
    using namespace gbx::bootloader;
    std::array<std::uint8_t, 64U + kBootSignatureEnvelopeBytes> img{};
    img[0] = esp32s3::kEspImageMagic;
    img[12] = 9U;
    img[1] = 2U;
    auto word = [&](usize pos, u32 value)
    { gbx::foundation::write_little_endian_u32(img.data() + pos, value); };
    word(4, 0x40378000U);
    word(24, 0x3C180020U);
    word(28, 8);
    word(32, esp32s3::kVersionMagic);
    word(36, 11);
    word(40, 0x40378000U);
    word(44, 12);
    std::uint8_t x = 0xEF;
    for (usize i = 32; i < 40; ++i)
        x ^= img[i];
    img[63U] = x;
    Sha256Digest sha{};
    Sha256::Compute(img.data(), 64U, sha);
    BootImageSignatureEnvelope env{};
    env.payload_size_bytes = 64U;
    env.payload_sha256 = sha;
    MockEd25519Sign(bcb.ed25519_owner_pubkey.data(), sha.data(), 32U, env.ed25519_signature.data());
    env.UpdateCrc32();
    std::array<std::uint8_t, kBootSignatureEnvelopeBytes> rawEnv{};
    (void)SerializeSignatureEnvelope(env, rawEnv);
    std::memcpy(img.data() + 64U, rawEnv.data(), rawEnv.size());

    return img;
}

void TestOtaChainloader()
{
    using namespace gbx::bootloader;
    MemoryFlash flash{};
    BootMetadataStore store{flash};
    BootOtaMetadata meta = BootMetadataStore::DefaultOta();
    meta.slots[0].health_state = BootSlotHealthState::ConfirmedHealthy;
    meta.slots[0].rollback_counter = 7U;
    meta.slots[0].image_size_bytes = 512U;
    meta.slots[0].image_version_code = 10U;
    BootControlBlock bcb = BootMetadataStore::DefaultControlBlock();
    bcb.lock_state = BootloaderLockState::ProductionLockdown;
    bcb.owner_key_present = 1U;
    bcb.ed25519_owner_pubkey.fill(0x42U);
    Check(store.CommitOta(meta).is_ok() && store.CommitControlBlock(bcb).is_ok(), "seed meta/bcb");

    const auto img = SignedImage(bcb);
    std::array<std::uint8_t, OtaUpdateManager::kChunkBytes> sbuf{};
    int wdt = 0;
    OtaUpdateManager ota{
        flash, sbuf, {&wdt, [](void* p) noexcept { ++(*static_cast<int*>(p)); }, nullptr, true}};
    OtaCommitResult res{};
    Check(!ota.Begin(9U, static_cast<u32>(img.size()), 10U).is_ok(), "anti-rollback downgrade");
    Check(ota.Begin(12U, img.size()).is_ok() && ota.WriteChunk(img).is_ok() &&
              !ota.Finalize(bcb, &MockEd25519Verify, true, res).is_ok(),
          "reject relabeled version");
    Check(ota.Begin(11U, static_cast<u32>(img.size()), 10U).is_ok() &&
              ota.WriteChunk(img).is_ok() && !ota.Finalize(bcb, nullptr, true, res).is_ok(),
          "null verifier fails closed");
    Check(ota.Begin(11U, static_cast<u32>(img.size()), 10U).is_ok() &&
              ota.WriteChunk(img).is_ok() &&
              ota.Finalize(bcb, &MockEd25519Verify, true, res).is_ok() &&
              res.targetSlot == BootSlotId::SlotB && res.bootAttempts == 3U && wdt > 0,
          "signed ota finalize");

    const BootPartitionEntry* slotB = BootSelector::PartitionForSlot(BootSlotId::SlotB);
    esp32s3::ImageChainloader lBad{flash, nullptr}, lOk{flash, &MockEd25519Verify};
    Check(
        !lBad.ValidateLockdownSignature(slotB->offset_bytes, slotB->size_bytes, 64U, bcb).is_ok() &&
            lOk.ValidateLockdownSignature(slotB->offset_bytes, slotB->size_bytes, 64U, bcb).is_ok(),
        "chainloader lockdown check");

    Check(res.payloadCrc32 == gbx::foundation::crc32_ieee(img.data(), 64U),
          "signed CRC excludes trailer");
    Check(!ota.Begin(12U, img.size()).is_ok(), "preserve rollback peer during trial");
    Check(lOk.Chainload(slotB->offset_bytes, slotB->size_bytes).is_ok(),
          "boot signed pending image");
    Check(store.LoadOta(meta), "read slot");
    meta.slots[1].image_crc32 ^= 1;
    Check(store.CommitOta(meta).is_ok() &&
              !lOk.Chainload(slotB->offset_bytes, slotB->size_bytes).is_ok(),
          "boot must match recorded CRC");
    meta.slots[1].image_crc32 ^= 1;
    Check(store.CommitOta(meta).is_ok(), "restore slot CRC");
    CheckRollback(flash);
}

void TestRejectedUpdates()
{
    using namespace gbx::bootloader;
    static test_harness::VirtualFlashStorage flash;
    flash.Reset();
    std::array<u8, 4096> buf{};
    OtaUpdateManager ota(flash, buf);
    BootMetadataStore store(flash);
    auto meta = BootMetadataStore::DefaultOta();
    meta.slots[0].health_state = BootSlotHealthState::ConfirmedHealthy;
    meta.slots[0].image_size_bytes = 64;
    Check(!ota.Begin(1, 64).is_ok(), "no inferred slot on metadata failure");
    Check(store.CommitOta(meta).is_ok(), "seed update slot");
    Check(!ota.Begin(1, 0).is_ok() && !ota.Begin(1, 47).is_ok() && !ota.Begin(1, 0x200001).is_ok(),
          "size limits");
    std::array<u8, 64> img{};
    OtaCommitResult res{};
    const auto apply = [&]()
    {
        return ota.Begin(1, img.size()).is_ok() && ota.WriteChunk(img).is_ok() &&
               ota.Finalize(BootControlBlock{}, nullptr, false, res).is_ok();
    };
    const auto before = flash.EraseCount();
    Check(!apply() && flash.EraseCount() == before, "invalid header before erase");
    img[0] = esp32s3::kEspImageMagic;
    img[12] = 9U;
    img[1] = 1;
    img[12] = 0U;
    Check(!apply() && flash.EraseCount() == before, "reject wrong chip");
    img[12] = 9U;
    gbx::foundation::write_little_endian_u32(img.data() + 4, 0x40378000U);
    gbx::foundation::write_little_endian_u32(img.data() + 24, 0x40378000U);
    gbx::foundation::write_little_endian_u32(img.data() + 28, UINT32_MAX);
    Check(!apply(), "overlong segment");
    gbx::foundation::write_little_endian_u32(img.data() + 28, 16);
    Check(!apply(), "bad image XOR");
    img.back() = 0xEF;
    Check(ota.Begin(1, 65).is_ok() && ota.WriteChunk(img).is_ok() &&
              !ota.Finalize(BootControlBlock{}, nullptr, false, res).is_ok(),
          "truncated stream");
    flash.FailNextErase();
    Check(!apply(), "failed sector erase");
    flash.FailNextWrite();
    Check(!apply(), "failed sector write");
    flash.CorruptNextWrite();
    Check(!apply() && store.LoadOta(meta) && meta.active_slot == BootSlotId::SlotA,
          "corrupt readback leaves A active");
    Check(apply() && res.payloadCrc32 == gbx::foundation::crc32_ieee(img.data(), img.size()),
          "good unsigned readback");
}

void TestTelemetryViews()
{
    using namespace gbx::apps::desktop_shell;
    using namespace gbx::api::user_interface::tree;
    DesktopShellLiveContext ctx{};
    DesktopShell shell{};
    UiTree tree{};
    UiBuilder builder{tree, {}};
    auto read = [&](std::string_view key) -> std::string_view
    {
        for (NodeId i = 0; i < tree.NodeCount(); ++i)
        {
            if (tree.TextOf(tree.Node(i).text0) == key)
            {
                return tree.TextOf(tree.Node(i).text1);
            }
        }
        return {};
    };
    shell.SetActiveSubTab(3);
    views::BuildProfilesNodes(shell, builder, builder.BeginScreen());
    Check(read("Active slot") == "Unavailable", "no default boot slot");
    shell.BindLiveContext(&ctx);
    ctx.telemetry.boot = {'B', 39U, false, true, "Locked"};
    tree.Reset();
    views::BuildProfilesNodes(shell, builder, builder.BeginScreen());
    Check(read("Active slot") == "Slot B" && read("Slot rollbacks") == "39" &&
              read("Boot status") == "Pending verification" && read("Bootloader") == "Locked",
          "pending slot B readout");
    ctx.telemetry.boot = {'A', 0U, true, false, "Unlocked (dev)"};
    tree.Reset();
    views::BuildProfilesNodes(shell, builder, builder.BeginScreen());
    Check(read("Active slot") == "Slot A" && read("Slot rollbacks") == "0" &&
              read("Boot status") == "Verified",
          "confirmed A with zero rollbacks");
    ctx.telemetry.psram = {196608U, 524288U};
    ctx.telemetry.dram = {98304U, 229376U};
    ctx.telemetry.stackFreeBytes = 16384U;
    ctx.telemetry.sd = {8ULL << 30, 16ULL << 30};
    shell.SetActiveSubTab(2);
    tree.Reset();
    views::BuildProfilesNodes(shell, builder, builder.BeginScreen());
    Check(read("Static SRAM") == "96 KiB / 224 KiB" && read("Core 0 stack free") == "16384 B",
          "static SRAM and stack headroom");
    Check(read("App PSRAM") == "192 KiB / 512 KiB" && read("/flash") == "Unavailable" &&
              read("/sd") == "8 GiB / 16 GiB",
          "system telemetry with 64-bit SD capacity");
    tree.Reset();
    views::InitFilesView(shell, 0U);
    views::BuildFilesNodes(shell, builder, builder.BeginScreen());
    Check(read("microSD Card") == "8 GiB / 16 GiB" && read("Internal Flash") == "Unavailable",
          "Roots uses the same capacities");
    const auto& bar = tree.Node(static_cast<NodeId>(tree.NodeCount() - 1U));
    Check(bar.kind == UiNodeKind::ProgressBar && bar.i0 == 50 && bar.i1 == 100,
          "Roots bar uses bytes, independent of item count");
}

void TestMscFat32()
{
    using namespace gbx::bootloader;
    MemoryBlockDev blk{};
    std::array<u8, 512U> mbuf{};
    UsbMscBotEngine msc{blk, mbuf};
    std::array<u8, kMscCbwBytes> cbw{};
    gbx::foundation::write_little_endian_u32(cbw.data(), kMscCbwSignature);
    gbx::foundation::write_little_endian_u32(cbw.data() + 8U, 36U);
    cbw[15] = 0x12U;
    cbw[19] = 36U;
    std::array<u8, 64U> resp{};
    Check(msc.HandleCbw(cbw) && msc.ReadDataIn({resp.data(), 36U}) == 36U &&
              std::memcmp(resp.data() + 8U, "Gearbox6", 8U) == 0 &&
              msc.ReadDataIn({resp.data(), kMscCswBytes}) == kMscCswBytes && resp[12] == 0U,
          "MSC INQUIRY/CSW");
    cbw[15] = 0x2AU;
    cbw[14] = 10U;
    cbw[23] = 1;
    Check(msc.HandleCbw(cbw) && msc.ReadDataIn({resp.data(), kMscCswBytes}) == kMscCswBytes &&
              resp[12] != 0U,
          "MSC rejects partial WRITE10 request");
    blk.mem[12] = 2U;
    blk.mem[13] = blk.mem[14] = blk.mem[16] = blk.mem[36] = 1U;
    blk.mem[44] = 2U;
    gbx::foundation::write_little_endian_u32(blk.mem.data() + 32U, blk.SectorCount());
    blk.mem[510] = 0x55U;
    blk.mem[511] = 0xAAU;
    gbx::foundation::write_little_endian_u32(blk.mem.data() + 520U, 0x0FFFFFFFU);
    gbx::foundation::write_little_endian_u32(blk.mem.data() + 524U, 0x0FFFFFFFU);
    std::memcpy(blk.mem.data() + 1024U, "UPDATE  BIN", 11U);
    blk.mem[1035U] = 0x20U;
    gbx::foundation::write_little_endian_u16(blk.mem.data() + 1050U, 3U);
    gbx::foundation::write_little_endian_u32(blk.mem.data() + 1052U, 11U);
    std::memcpy(blk.mem.data() + 1536U, "OTA_PAYLOAD", 11U);
    RecoverySdFatReader fat{blk, mbuf};
    RecoverySdFatReader::FileHandle fh{};
    std::array<u8, 16U> fdata{};
    Check(fat.Mount().is_ok() && fat.OpenFile("/sd/UPDATE.BIN", fh).is_ok() &&
              fat.ReadFile(fh, fdata.data(), 16U) == 11U &&
              std::memcmp(fdata.data(), "OTA_PAYLOAD", 11U) == 0,
          "FAT32 read");
}

} // namespace

int main()
{
    TestEfuseHmacSha1();
    TestRfc6238Vectors();
    TestVaultKdbx();
    TestKeymasterPanicWipe();
    TestOtaChainloader();
    TestRejectedUpdates();
    TestTelemetryViews();
    TestMscFat32();
    (void)std::printf("TestStage6SecurityOta PASSED (%d checks)\n", g_checks);
    return 0;
}
