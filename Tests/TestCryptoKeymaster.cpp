/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestCryptoKeymaster.cpp
 * Unit tests for keymaster key derivation, sealing, and zeroisation paths.
 */
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Api/Security/Aes256Cipher.hpp"
#include "gbx/Api/Security/CryptoBackendHook.hpp"
#include "gbx/Api/Security/EntropyMonitor.hpp"
#include "gbx/Api/Security/HmacEngine.hpp"
#include "gbx/Api/Security/Sha256Engine.hpp"
#include "gbx/Environment/SecurityVaultService/KeymasterStore.hpp"
#include "gbx/Foundation/Status.hpp"

namespace
{

using namespace gbx::api::security;
using namespace gbx::environment::security_vault_service;
using gbx::foundation::StatusCode;

int g_failures = 0;

void Check(bool cond, const char* expr, int line)
{
    if (!cond)
    {
        std::printf("FAIL line %d: %s\n", line, expr);
        g_failures += 1;
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

[[nodiscard]] std::uint8_t HexNibble(char c) noexcept
{
    if (c >= '0' && c <= '9')
    {
        return static_cast<std::uint8_t>(c - '0');
    }
    if (c >= 'a' && c <= 'f')
    {
        return static_cast<std::uint8_t>(c - 'a' + 10);
    }
    return static_cast<std::uint8_t>(c - 'A' + 10);
}

template <std::size_t N>
void DecodeHex(std::string_view hex, std::array<std::uint8_t, N>& out) noexcept
{
    for (std::size_t i = 0U; i < N && (i * 2U + 1U) < hex.size(); ++i)
    {
        out[i] =
            static_cast<std::uint8_t>((HexNibble(hex[i * 2U]) << 4U) | HexNibble(hex[i * 2U + 1U]));
    }
}

[[nodiscard]] std::span<const std::uint8_t> TextBytes(std::string_view s) noexcept
{
    return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};
}

[[nodiscard]] bool AllZero(std::span<const std::uint8_t> bytes) noexcept
{
    for (const std::uint8_t b : bytes)
    {
        if (b != 0U)
        {
            return false;
        }
    }
    return true;
}

void SeedHealthyEntropy(EntropyMonitor& mon, std::uint8_t seedBase = 0x13U) noexcept
{
    std::array<std::uint8_t, 64U> sample{};
    for (std::size_t i = 0U; i < sample.size(); ++i)
    {
        sample[i] = static_cast<std::uint8_t>((i * 37U + seedBase) & 0xFFU);
    }
    CHECK(mon.FeedEntropy(sample).is_ok());
    CHECK(mon.IsHealthy());
}

void TestSha256Vectors()
{
    std::array<std::uint8_t, 32U> expected{};

    // FIPS 180-4: ""
    DecodeHex("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", expected);
    const auto dEmpty = Sha256Engine::Compute({});
    CHECK(dEmpty == expected);

    // FIPS 180-4: "abc"
    DecodeHex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", expected);
    CHECK(Sha256Engine::Compute(TextBytes("abc")) == expected);

    // FIPS 180-4: 448-bit (56-byte) multi-block padding boundary
    const std::string_view msg56 = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    DecodeHex("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", expected);
    CHECK(Sha256Engine::Compute(TextBytes(msg56)) == expected);

    // Streaming chunked update matches one-shot
    Sha256Engine engine{};
    engine.Update(TextBytes(msg56.substr(0U, 13U)));
    engine.Update(TextBytes(msg56.substr(13U, 20U)));
    engine.Update(TextBytes(msg56.substr(33U)));
    CHECK(engine.Finalize() == expected);

    std::array<std::uint8_t, 16U> tiny{};
    CHECK(Sha256Engine::ComputeInto(TextBytes("abc"), tiny).code() == StatusCode::BufferTooSmall);
}

void TestHmacHkdfPbkdf2Vectors()
{
    // RFC 4231 Test Case 2 (Jefe)
    std::array<std::uint8_t, 32U> expMac{};
    DecodeHex("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843", expMac);
    const auto mac =
        HmacEngine::Compute(TextBytes("Jefe"), TextBytes("what do ya want for nothing?"));
    CHECK(mac.has_value() && mac.value() == expMac);
    CHECK(HmacEngine::VerifyConstantTime(TextBytes("Jefe"),
                                         TextBytes("what do ya want for nothing?"), expMac));
    expMac[0U] ^= 0x01U;
    CHECK(!HmacEngine::VerifyConstantTime(TextBytes("Jefe"),
                                          TextBytes("what do ya want for nothing?"), expMac));

    // RFC 4231 Test Case 6 (key > block size 131 bytes of 0xAA)
    std::array<std::uint8_t, 131U> longKey{};
    longKey.fill(0xAAU);
    DecodeHex("60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54", expMac);
    CHECK(HmacEngine::VerifyConstantTime(
        longKey, TextBytes("Test Using Larger Than Block-Size Key - Hash Key First"), expMac));

    // RFC 5869 HKDF-SHA256 Test Case 1
    std::array<std::uint8_t, 22U> ikm{};
    ikm.fill(0x0BU);
    std::array<std::uint8_t, 13U> salt{};
    std::array<std::uint8_t, 10U> info{};
    DecodeHex("000102030405060708090a0b0c", salt);
    DecodeHex("f0f1f2f3f4f5f6f7f8f9", info);
    std::array<std::uint8_t, 42U> okm{}, expOkm{};
    DecodeHex(
        "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865",
        expOkm);
    CHECK(HmacEngine::HkdfDerive(salt, ikm, info, okm).is_ok());
    CHECK(okm == expOkm);

    // PBKDF2-HMAC-SHA256 (RFC 7914 style vector: "password", "salt", c=1)
    std::array<std::uint8_t, 32U> dk{}, expDk{};
    DecodeHex("120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b", expDk);
    CHECK(HmacEngine::Pbkdf2Derive(TextBytes("password"), TextBytes("salt"), 1U, dk).is_ok());
    CHECK(dk == expDk);
    // RFC 7914 / PKCS#5: "password", "salt", c=2
    DecodeHex("ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43", expDk);
    CHECK(HmacEngine::Pbkdf2Derive(TextBytes("password"), TextBytes("salt"), 2U, dk).is_ok());
    CHECK(dk == expDk);
    CHECK(HmacEngine::Pbkdf2Derive(TextBytes("password"), TextBytes("salt"), 0U, dk).code() ==
          StatusCode::InvalidArgument);
}

void TestAes256Vectors()
{
    Aes256Cipher cipher{};
    std::array<std::uint8_t, 32U> key{};
    std::array<std::uint8_t, 16U> pt{}, ct{}, expCt{};

    // FIPS 197 Appendix C.3 AES-256 block vector
    DecodeHex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", key);
    DecodeHex("00112233445566778899aabbccddeeff", pt);
    DecodeHex("8ea2b7ca516745bfeafc49904b496089", expCt);
    CHECK(cipher.SetKey(key).is_ok());
    CHECK(cipher.EncryptBlock(pt, ct).is_ok());
    CHECK(ct == expCt);

    // NIST SP 800-38A F.5.5 AES-256-CTR (first 32 bytes)
    std::array<std::uint8_t, 16U> iv{};
    std::array<std::uint8_t, 32U> ctrPt{}, ctrCt{}, ctrExp{};
    DecodeHex("603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4", key);
    DecodeHex("f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff", iv);
    DecodeHex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51", ctrPt);
    DecodeHex("601ec313775789a5b7a7f504bbf3d228f443e3ca4d62b59aca84e990cacaf5c5", ctrExp);
    CHECK(cipher.SetKey(key).is_ok());
    CHECK(cipher.ApplyCtr(iv, ctrPt, ctrCt).is_ok());
    CHECK(ctrCt == ctrExp);

    // NIST SP 800-38D GCM Test Case 15 (AES-256, empty AAD, 64B PT)
    std::array<std::uint8_t, 12U> nonce{};
    std::array<std::uint8_t, 16U> tag{}, expTag{};
    std::array<std::uint8_t, 64U> gcmPt{}, gcmCt{}, gcmExpCt{}, gcmDec{};
    DecodeHex("feffe9928665731c6d6a8f9467308308feffe9928665731c6d6a8f9467308308", key);
    DecodeHex("cafebabefacedbaddecaf888", nonce);
    DecodeHex("d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a72"
              "1c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b391aafd255",
              gcmPt);
    DecodeHex("522dc1f099567d07f47f37a32a84427d643a8cdcbfe5c0c97598a2bd2555d1aa"
              "8cb08e48590dbb3da7b08b1056828838c5f61e6393ba7a0abcc9f662898015ad",
              gcmExpCt);
    DecodeHex("b094dac5d93471bdec1a502270e3cc6c", expTag);
    CHECK(cipher.SetKey(key).is_ok());
    CHECK(cipher.SealGcm(nonce, {}, gcmPt, gcmCt, tag).is_ok());
    CHECK(gcmCt == gcmExpCt && tag == expTag);
    CHECK(cipher.OpenGcm(nonce, {}, gcmCt, tag, gcmDec).is_ok());
    CHECK(gcmDec == gcmPt);

    // Tamper tag -> fail-closed zeroization
    tag[3U] ^= 0x80U;
    gcmDec.fill(0x5AU);
    CHECK(cipher.OpenGcm(nonce, {}, gcmCt, tag, gcmDec).code() == StatusCode::AuthenticationFailed);
    CHECK(AllZero(gcmDec));

    // Tamper AAD -> fail-closed
    tag[3U] ^= 0x80U;
    CHECK(cipher.OpenGcm(nonce, TextBytes("bad-aad"), gcmCt, tag, gcmDec).code() ==
          StatusCode::AuthenticationFailed);
    CHECK(AllZero(gcmDec));
}

void TestEntropyMonitorHealth()
{
    EntropyMonitorConfig cfg{};
    cfg.startupSamples = 16U;
    cfg.rctCutoff = 4U;
    cfg.aptWindowSize = 16U;
    cfg.aptCutoff = 5U;

    EntropyMonitor mon{cfg};
    std::array<std::uint8_t, 32U> outA{}, outB{};
    outA.fill(0xAAU);
    CHECK(mon.HealthStatus() == EntropyHealthStatus::StartupTesting);
    CHECK(mon.Generate(outA).code() == StatusCode::InvalidState);
    CHECK(AllZero(outA));

    std::array<std::uint8_t, 16U> startup{};
    for (std::size_t i = 0U; i < startup.size(); ++i)
    {
        startup[i] = static_cast<std::uint8_t>(i * 11U + 3U);
    }
    CHECK(mon.FeedEntropy(startup).is_ok());
    CHECK(mon.IsHealthy());
    CHECK(mon.Generate(outA).is_ok());
    CHECK(mon.Generate(outB).is_ok());
    CHECK(outA != outB);

    // RCT fault (4 identical samples in a row)
    CHECK(mon.FeedSample(0x42U).is_ok());
    CHECK(mon.FeedSample(0x42U).is_ok());
    CHECK(mon.FeedSample(0x42U).is_ok());
    CHECK(mon.FeedSample(0x42U).code() == StatusCode::HardwareFault);
    CHECK(mon.HealthStatus() == EntropyHealthStatus::Faulted);
    CHECK(mon.RctFailureCount() == 1U);
    outA.fill(0xFFU);
    CHECK(mon.Generate(outA).code() == StatusCode::HardwareFault);
    CHECK(AllZero(outA));

    // APT fault (5 occurrences of anchor in window of 16, never 4 consecutive)
    mon.Reset();
    CHECK(mon.FeedEntropy(startup).is_ok());
    const std::array<std::uint8_t, 9U> biased = {9, 1, 9, 2, 9, 3, 9, 4, 9};
    CHECK(mon.FeedEntropy(biased).code() == StatusCode::HardwareFault);
    CHECK(mon.AptFailureCount() == 1U);
}

struct WipeLog
{
    int normalCount{0};
    int panicCount{0};
};

void OnWipe(void* ctx, KeyDomain, bool isPanic) noexcept
{
    auto* log = static_cast<WipeLog*>(ctx);
    if (isPanic)
    {
        ++log->panicCount;
    }
    else
    {
        ++log->normalCount;
    }
}

void TestKeymasterLifecycle()
{
    EntropyMonitor entropy{};
    SeedHealthyEntropy(entropy, 0x55U);

    WipeLog log{};
    KeymasterConfig cfg{};
    cfg.pbkdf2Iterations = 25U;
    cfg.freeAttemptsBeforeCooldown = 2U;
    cfg.baseCooldownMs = 500ULL;
    cfg.maxCooldownMs = 2000ULL;

    KeymasterStore km{cfg};
    CHECK(km.RegisterWipeCallback(&OnWipe, &log).is_ok());
    CHECK(km.ProvisionPins("1111", "2222", "9999", entropy).is_ok());
    CHECK(km.Mode() == KeymasterMode::Locked);

    // Invalid attempts trigger exponential cooldown
    CHECK(km.SubmitPin("0000", 100ULL).value() == PinOutcome::Invalid);
    CHECK(km.SubmitPin("0000", 200ULL).value() == PinOutcome::Invalid);
    CHECK(km.CooldownUntilMs() == 700ULL);
    CHECK(km.SubmitPin("1111", 300ULL).value() == PinOutcome::CooldownActive);
    CHECK(km.SubmitPin("1111", 700ULL).value() == PinOutcome::PrimaryUnlocked);
    CHECK(km.Mode() == KeymasterMode::PrimaryActive);

    // Generate Vault key slot and encrypt/decrypt/sign without exporting key
    const auto slot = km.GenerateSlotKey(KeyDomain::Vault, "  master  ", entropy);
    CHECK(slot.has_value());
    CHECK(km.GenerateSlotKey(KeyDomain::Vault, "MASTER", entropy).error().code() ==
          StatusCode::AlreadyExists);

    std::array<std::uint8_t, 12U> nonce{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    std::array<std::uint8_t, 16U> tag{};
    std::array<std::uint8_t, 11U> ct{}, dec{};
    std::array<std::uint8_t, 32U> mac{};
    CHECK(km.EncryptWithSlot(slot.value(), KeyDomain::Vault, nonce, TextBytes("aad"),
                             TextBytes("secret-data"), ct, tag)
              .is_ok());
    // Cross-domain access denied
    CHECK(km.DecryptWithSlot(slot.value(), KeyDomain::Ssh, nonce, TextBytes("aad"), ct, tag, dec)
              .code() == StatusCode::AccessDenied);
    CHECK(km.DecryptWithSlot(slot.value(), KeyDomain::Vault, nonce, TextBytes("aad"), ct, tag, dec)
              .is_ok());
    CHECK(std::memcmp(dec.data(), "secret-data", 11U) == 0);
    CHECK(km.SignWithSlot(slot.value(), KeyDomain::Vault, TextBytes("msg"), mac).is_ok());

    // Checkpoint round-trip + corruption reject
    std::array<std::uint8_t, KeymasterStore::kMaxCheckpointBytes> env{};
    std::array<std::uint8_t, KeymasterStore::kCheckpointPayloadBytes> scratch{};
    const auto saved = km.SaveVerifierCheckpoint(env, scratch);
    CHECK(saved.has_value());
    KeymasterStore restored{cfg};
    CHECK(restored.LoadVerifierCheckpoint(std::span<const std::uint8_t>{env.data(), saved.value()})
              .is_ok());
    CHECK(restored.SubmitPin("1111", 1000ULL).value() == PinOutcome::PrimaryUnlocked);
    env[20U] ^= 0xFFU;
    CHECK(!restored.LoadVerifierCheckpoint(std::span<const std::uint8_t>{env.data(), saved.value()})
               .is_ok());

    // Decoy PIN wipes volatile Primary slots and denies access to Primary handle
    CHECK(km.SubmitPin("2222", 1200ULL).value() == PinOutcome::DecoyUnlocked);
    CHECK(km.ActiveSlotCount() == 0U);
    CHECK(log.normalCount >= 1);
    CHECK(km.SignWithSlot(slot.value(), KeyDomain::Vault, TextBytes("msg"), mac).code() ==
          StatusCode::AccessDenied);

    // Panic PIN wipes everything permanently
    CHECK(km.SubmitPin("9999", 1500ULL).value() == PinOutcome::PanicWiped);
    CHECK(km.Mode() == KeymasterMode::PanicWiped);
    CHECK(log.panicCount == 1);
    CHECK(!km.SubmitPin("1111", 2000ULL).has_value());
}

struct HookCounters
{
    std::uint32_t shaCalls{0U};
    std::uint32_t aesCalls{0U};
    bool accept{false};
};

bool MockShaBlock(void* ctx, std::uint32_t state[8], const std::uint8_t block[64]) noexcept
{
    auto* c = static_cast<HookCounters*>(ctx);
    ++c->shaCalls;
    if (!c->accept)
    {
        return false;
    }
    state[0] ^= static_cast<std::uint32_t>(block[0]) | 0xA5000000U;
    return true;
}

bool MockAesBlock(void* ctx, const std::uint8_t key[32], const std::uint8_t pt[16],
                  std::uint8_t ct[16]) noexcept
{
    auto* c = static_cast<HookCounters*>(ctx);
    ++c->aesCalls;
    if (!c->accept)
    {
        return false;
    }
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        ct[i] = static_cast<std::uint8_t>(pt[i] ^ key[i]);
    }
    return true;
}

void TestCryptoBackendHook()
{
    CHECK(ActiveCryptoBackend() == nullptr);
    HookCounters cnt{};
    const CryptoHardwareBackend hook{MockShaBlock, MockAesBlock, nullptr, &cnt};
    RegisterCryptoBackend(&hook);
    CHECK(ActiveCryptoBackend() == &hook);

    std::array<std::uint8_t, 32U> expSha{}, key{};
    std::array<std::uint8_t, 16U> pt{}, ct{}, expCt{};
    DecodeHex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", expSha);
    DecodeHex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", key);
    DecodeHex("00112233445566778899aabbccddeeff", pt);
    DecodeHex("8ea2b7ca516745bfeafc49904b496089", expCt);
    CHECK(Sha256Engine::Compute(TextBytes("abc")) == expSha && cnt.shaCalls == 1U);
    Aes256Cipher cipher{};
    CHECK(cipher.SetKey(key).is_ok() && cipher.EncryptBlock(pt, ct).is_ok());
    CHECK(ct == expCt && cnt.aesCalls == 1U);

    cnt.accept = true;
    CHECK(Sha256Engine::Compute(TextBytes("abc")) != expSha && cipher.EncryptBlock(pt, ct).is_ok());
    CHECK(ct[0] == (pt[0] ^ key[0]) && cnt.shaCalls == 2U && cnt.aesCalls == 2U);

    cnt.accept = false;
    cnt.shaCalls = cnt.aesCalls = 0U;
    TestKeymasterLifecycle();
    CHECK(cnt.shaCalls > 0U && cnt.aesCalls > 0U);
    RegisterCryptoBackend(nullptr);
    CHECK(ActiveCryptoBackend() == nullptr);
}

} // namespace

int main()
{
    TestSha256Vectors();
    TestHmacHkdfPbkdf2Vectors();
    TestAes256Vectors();
    TestEntropyMonitorHealth();
    TestCryptoBackendHook();
    if (g_failures != 0)
    {
        std::printf("TEST_CRYPTO_KEYMASTER FAILED (%d failure(s))\n", g_failures);
        return 1;
    }
    std::printf("TEST_CRYPTO_KEYMASTER PASS\n");
    return 0;
}
