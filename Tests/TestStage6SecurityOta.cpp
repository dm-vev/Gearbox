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

#include "gbx/Api/Security/Sha1Engine.hpp"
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

void TestEfuseHmacSha1()
{
    using gbx::api::security::Sha1Engine;
    using gbx::hardware::realizations::Esp32S3HmacEfuse;

    constexpr std::array<std::uint8_t, 20U> kAbc{0xA9, 0x99, 0x3E, 0x36, 0x47, 0x06, 0x81,
                                                 0x6A, 0xBA, 0x3E, 0x25, 0x71, 0x78, 0x50,
                                                 0xC2, 0x6C, 0x9C, 0xD0, 0xD8, 0x9D};
    Check(Sha1Engine::Compute(AsBytes("abc")) == kAbc, "RFC 3174 SHA-1('abc')");
    constexpr std::array<std::uint8_t, 20U> kHmac1{0xEF, 0xFC, 0xDF, 0x6A, 0xE5, 0xEB, 0x2F,
                                                   0xA2, 0xD2, 0x74, 0x16, 0xD5, 0xF1, 0x84,
                                                   0xDF, 0x9C, 0x25, 0x9A, 0x7C, 0x79};
    const auto h1 =
        Sha1Engine::ComputeHmac(AsBytes("Jefe"), AsBytes("what do ya want for nothing?"));
    Check(h1.has_value() && h1.value() == kHmac1, "RFC 2202 HMAC-SHA-1");
    Check(Sha1Engine::VerifyHmacConstantTime(AsBytes("Jefe"),
                                             AsBytes("what do ya want for nothing?"), kHmac1),
          "HMAC-SHA-1 verify");

    Esp32S3HmacEfuse efuse{};
    Check(efuse.Initialize().is_ok() && !efuse.FindUpstreamKeySlot().has_value(), "efuse init");
    std::array<std::uint8_t, 32U> sk{};
    sk.fill(0x55U);
    Check(efuse.SetHostSlotKey(3U, sk).is_ok() && efuse.FindUpstreamKeySlot().value() == 3U,
          "efuse slot 3");
    std::array<std::uint8_t, 32U> kA{}, kB{};
    const std::array<std::uint8_t, 4U> salt{1, 2, 3, 4};
    Check(efuse.DeriveDeviceBoundKey(3U, "keymaster", salt, kA).is_ok() &&
              efuse.DeriveDeviceBoundKey(3U, "vault", salt, kB).is_ok() && kA != kB,
          "domain separation");
    efuse.ClearHostSlotKeys();
}

void TestRfc6238Vectors()
{
    using namespace gbx::apps::security_vault;
    const auto s20 = AsBytes("12345678901234567890");
    const auto s32 = AsBytes("12345678901234567890123456789012");
    const auto s64 = AsBytes("1234567890123456789012345678901234567890123456789012345678901234");
    Check(
        TotpVaultPersistence::GenerateTotp(s20, 59ULL, TotpHashAlgorithm::Sha1, 30U, 8U).value() ==
            94287082U,
        "RFC 6238 SHA-1 T=59");
    Check(TotpVaultPersistence::GenerateTotp(s32, 59ULL, TotpHashAlgorithm::Sha256, 30U, 8U)
                  .value() == 46119246U,
          "RFC 6238 SHA-256 T=59");
    Check(TotpVaultPersistence::GenerateTotp(s64, 59ULL, TotpHashAlgorithm::Sha512, 30U, 8U)
                  .value() == 90693936U,
          "RFC 6238 SHA-512 T=59");
    Check(TotpVaultPersistence::GenerateTotp(s20, 1234567890ULL, TotpHashAlgorithm::Sha1, 30U, 8U)
                  .value() == 89005924U,
          "RFC 6238 SHA-1 T=1234567890");
}

void TestVaultKdbx()
{
    using namespace gbx::apps::security_vault;
    struct VMem
    {
        std::array<std::uint8_t, TotpVaultPersistence::kMaxEnvelopeBytes> buf{};
        std::size_t len{0U};
    } vm{};
    VaultFileHooks hooks{
        &vm,
        [](void* c, std::string_view p, std::span<const std::uint8_t> d) noexcept
        {
            auto* m = static_cast<VMem*>(c);
            if (p != TotpVaultPersistence::kDefaultVaultPath || d.size() > m->buf.size())
            {
                return gbx::foundation::Status{gbx::foundation::StatusCode::InvalidArgument};
            }
            std::memcpy(m->buf.data(), d.data(), d.size());
            m->len = d.size();
            return gbx::foundation::Status::ok();
        },
        [](void* c, std::string_view,
           std::span<std::uint8_t> dst) noexcept -> gbx::foundation::Expected<std::size_t>
        {
            auto* m = static_cast<VMem*>(c);
            std::memcpy(dst.data(), m->buf.data(), m->len);
            return m->len;
        },
        [](void* c, std::string_view) noexcept
        {
            static_cast<VMem*>(c)->len = 0U;
            return gbx::foundation::Status::ok();
        }};
    const auto s20 = AsBytes("12345678901234567890"), pass = AsBytes("Str0ng!Pass#99");
    const std::array<std::uint8_t, 16U> salt{9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10};
    TotpVaultModel src{}, rel{}, imp{};
    Check(
        src.Initialize(pass, salt, 2U, 60000ULL, 1000ULL).is_ok() &&
            src.AddEntry({"GitHub", "alice", "s3cret", s20, 30U, 6U}, 1000ULL).has_value() &&
            TotpVaultPersistence::SaveToFile(src, TotpVaultPersistence::kDefaultVaultPath, &hooks)
                .is_ok() &&
            TotpVaultPersistence::LoadFromFile(rel, TotpVaultPersistence::kDefaultVaultPath, &hooks)
                .is_ok() &&
            rel.Unlock(pass, 2000ULL).is_ok() && rel.OccupiedCount() == 1U,
        "vault.enc save/reload");

    std::array<std::uint8_t, 32U> seed{};
    seed.fill(0x5AU);
    std::array<std::uint8_t, 12U> nonce{};
    nonce.fill(0xA5U);
    std::array<std::uint8_t, 1024U> kb{};
    const auto ex = KdbxCodec::ExportVault(src, pass, seed, nonce, kb, 3000ULL, 4U);
    Check(ex.has_value() && KdbxCodec::InspectHeader({kb.data(), ex.value()}).value().isChaCha20 &&
              imp.Initialize(pass, salt, 2U, 60000ULL, 1000ULL).is_ok(),
          "KDBX4 export/inspect");
    const auto rep = KdbxCodec::ImportVault({kb.data(), ex.value()}, pass, imp, 4000ULL);
    Check(rep.has_value() && rep.value().entriesImported == 1U &&
              rep.value().totpEntriesImported == 1U,
          "KDBX4 import");
    kb[ex.value() - 1U] ^= 1U;
    Check(!KdbxCodec::ImportVault({kb.data(), ex.value()}, pass, imp, 5000ULL).has_value(),
          "tampered KDBX4 rejected");
}

void TestKeymasterPanicWipe()
{
    using namespace gbx::environment::security_vault_service;
    gbx::hardware::realizations::Esp32S3HmacEfuse efuse{};
    std::array<std::uint8_t, 32U> k{};
    k.fill(0x7CU);
    Check(efuse.Initialize().is_ok() && efuse.SetHostSlotKey(1U, k).is_ok(), "efuse key");
    struct KmCtx
    {
        std::array<std::uint8_t, KeymasterStore::kMaxCheckpointBytes> f{};
        std::size_t n{0U};
        int wipes{0};
        bool purged{false};
    } ctx{};
    KeymasterStorageHooks hooks{
        &ctx,
        [](void* c, std::string_view p, std::span<const std::uint8_t> d) noexcept
        {
            auto* m = static_cast<KmCtx*>(c);
            if (p != KeymasterStore::kDefaultPersistPath || d.size() > m->f.size())
            {
                return gbx::foundation::Status{gbx::foundation::StatusCode::InvalidArgument};
            }
            std::memcpy(m->f.data(), d.data(), d.size());
            m->n = d.size();
            return gbx::foundation::Status::ok();
        },
        [](void* c, std::string_view,
           std::span<std::uint8_t> dst) noexcept -> gbx::foundation::Expected<std::size_t>
        {
            auto* m = static_cast<KmCtx*>(c);
            std::memcpy(dst.data(), m->f.data(), m->n);
            return m->n;
        },
        [](void* c, std::string_view) noexcept
        {
            ++static_cast<KmCtx*>(c)->wipes;
            return gbx::foundation::Status::ok();
        },
        [](void* c, std::string_view p) noexcept
        {
            static_cast<KmCtx*>(c)->purged = (p == KeymasterStore::kSdCacheDir);
            return gbx::foundation::Status::ok();
        }};
    auto bind =
        [](void* c, std::span<const std::uint8_t> msg, std::span<std::uint8_t, 32U> out) noexcept
    {
        return static_cast<gbx::hardware::realizations::Esp32S3HmacEfuse*>(c)->ComputeUpstreamHmac(
            1U, msg, out);
    };
    gbx::api::security::EntropyMonitor ent{};
    std::array<std::uint8_t, 64U> esample{};
    for (std::size_t i = 0U; i < esample.size(); ++i)
    {
        esample[i] = static_cast<std::uint8_t>((i * 37U + 0x13U) & 0xFFU);
    }
    Check(ent.FeedEntropy(esample).is_ok() && ent.IsHealthy(), "ent healthy");
    KeymasterStore km{KeymasterConfig{4U, 3U, 1000ULL, 10000ULL}};
    KeymasterStore km2{KeymasterConfig{4U, 3U, 1000ULL, 10000ULL}};
    km.BindHardwareHmac(bind, &efuse);
    km.SetStorageHooks(hooks);
    km2.BindHardwareHmac(bind, &efuse);
    km2.SetStorageHooks(hooks);
    Check(km.ProvisionPins("1234", "5678", "9999", ent).is_ok() && km.PersistToFlash().is_ok() &&
              km2.LoadFromFlash().is_ok(),
          "km persist/reload");
    Check(km2.SubmitPin("1234", 1000ULL).value() == PinOutcome::PrimaryUnlocked &&
              km2.SubmitPin("9999", 2000ULL).value() == PinOutcome::PanicWiped &&
              km2.Mode() == KeymasterMode::PanicWiped && ctx.wipes == 3 && ctx.purged,
          "km unlock/panic wipe");
}

void TestOtaChainloader()
{
    using namespace gbx::bootloader;
    MemoryFlash flash{};
    BootMetadataStore store{flash};
    BootOtaMetadata meta = BootMetadataStore::DefaultOta();
    meta.slots[0].health_state = BootSlotHealthState::ConfirmedHealthy;
    meta.slots[0].image_size_bytes = 512U;
    meta.slots[0].image_version_code = 10U;
    BootControlBlock bcb = BootMetadataStore::DefaultControlBlock();
    bcb.lock_state = BootloaderLockState::ProductionLockdown;
    bcb.owner_key_present = 1U;
    bcb.ed25519_owner_pubkey.fill(0x42U);
    Check(store.CommitOta(meta).is_ok() && store.CommitControlBlock(bcb).is_ok(), "seed meta/bcb");

    std::array<std::uint8_t, 64U + kBootSignatureEnvelopeBytes> img{};
    img[0] = esp32s3::kEspImageMagic;
    img[1] = 1U;
    gbx::foundation::write_little_endian_u32(img.data() + 4U, 0x40378000U);
    gbx::foundation::write_little_endian_u32(img.data() + 24U, 0x40378000U);
    gbx::foundation::write_little_endian_u32(img.data() + 28U, 16U);
    std::uint8_t x = 0xEFU;
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        img[32U + i] = static_cast<std::uint8_t>(i + 1U);
        x ^= img[32U + i];
    }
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

    std::array<std::uint8_t, OtaUpdateManager::kChunkBytes> sbuf{};
    int wdt = 0;
    OtaUpdateManager ota{
        flash, sbuf, {&wdt, [](void* p) noexcept { ++(*static_cast<int*>(p)); }, nullptr}};
    OtaCommitResult res{};
    Check(!ota.Begin(9U, static_cast<u32>(img.size()), 10U).is_ok(), "anti-rollback downgrade");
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

    BootSelector sel{flash};
    const BootTrackballState none{};
    Check(sel.SelectTarget(none, 1U).target == BootSlotId::SlotB &&
              sel.SelectTarget(none, 1U).target == BootSlotId::SlotB &&
              sel.SelectTarget(none, 1U).target == BootSlotId::SlotB &&
              sel.SelectTarget(none, 1U).target == BootSlotId::SlotA,
          "3-boot rollback to SlotA");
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
    blk.mem[12] = 2U;
    blk.mem[13] = blk.mem[14] = blk.mem[16] = blk.mem[36] = 1U;
    blk.mem[44] = 2U;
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
    TestMscFat32();
    (void)std::printf("TestStage6SecurityOta PASSED (%d checks)\n", g_checks);
    return 0;
}
