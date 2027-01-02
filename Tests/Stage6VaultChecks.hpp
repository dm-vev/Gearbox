// Layer: Verification — companion checks for TestStage6SecurityOta.cpp.
#pragma once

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
