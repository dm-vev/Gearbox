/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestAppsVaultMediaWave2B.cpp
 *
 * Unit tests for Wave 2B Vault, Authenticator, and MediaPlayer models.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string_view>

#include "gbx/Applications/MediaPlayer/MediaDeckModel.hpp"
#include "gbx/Applications/SecurityVault/TotpVaultModel.hpp"
#include "gbx/Foundation/Status.hpp"

namespace
{

int g_failures = 0;

void ExpectTrue(bool cond, const char* expr, int line) noexcept
{
    if (!cond)
    {
        static_cast<void>(std::fprintf(stderr, "FAIL line %d: %s\n", line, expr));
        ++g_failures;
    }
}

#define CHECK(expr) ExpectTrue((expr), #expr, __LINE__)

void TestTotpBase32()
{
    using gbx::apps::security_vault::TotpVaultModel;

    // RFC 4648 Base32 decode of "GEZDGNBVGY3TQOJQ" -> "1234567890"
    std::array<std::uint8_t, 32U> out{};
    const auto len = TotpVaultModel::DecodeBase32("GEZDGNBVGY3TQOJQ", out);
    CHECK(len.has_value() && len.value() == 10U);
    const std::string_view decodedView{reinterpret_cast<const char*>(out.data()), len.value()};
    CHECK(decodedView == "1234567890");
    CHECK(!TotpVaultModel::DecodeBase32("BAD!BASE32", out).has_value());

    // RFC 6238 SHA-256 test vector: secret = ASCII "12345678901234567890123456789012" (32 B),
    // T = 59s -> 46119246 (8 digits).
    const std::string_view rfcKey = "12345678901234567890123456789012";
    const auto code = TotpVaultModel::GenerateTotpSha256(
        std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(rfcKey.data()),
                                      rfcKey.size()},
        59ULL, 30U, 8U);
    CHECK(code.has_value() && code.value() == 46119246U);
}

void TestVaultLifecycleCheckpoint()
{
    using namespace gbx::apps::security_vault;

    const std::array<std::uint8_t, 16U> salt{1U, 2U,  3U,  4U,  5U,  6U,  7U,  8U,
                                             9U, 10U, 11U, 12U, 13U, 14U, 15U, 16U};
    const std::array<std::uint8_t, 16U> dSalt{16U, 15U, 14U, 13U, 12U, 11U, 10U, 9U,
                                              8U,  7U,  6U,  5U,  4U,  3U,  2U,  1U};
    const std::string_view master = "correct-horse";
    const std::string_view decoy = "decoy-pass";
    const auto masterBytes = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(master.data()), master.size()};
    const auto decoyBytes = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(decoy.data()), decoy.size()};
    const std::string_view totpKey = "12345678901234567890123456789012";

    TotpVaultModel vault{};
    CHECK(vault.Initialize(masterBytes, salt, 2U, 5000ULL, 1000ULL).is_ok());
    CHECK(vault.ConfigureDecoyPassphrase(decoyBytes, dSalt, 2U).is_ok());

    CredentialInput in{};
    in.label = "GitHub";
    in.username = "ops";
    in.secret = "s3cr3t";
    in.totpSecret = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(totpKey.data()), totpKey.size()};
    in.totpPeriodSeconds = 30U;
    in.totpDigits = 8U;
    const auto slot = vault.AddEntry(in, 1200ULL);
    CHECK(slot.has_value());

    const auto totp = vault.ComputeEntryTotp(slot.value(), 59ULL, 1300ULL);
    CHECK(totp.has_value() && totp.value() == 46119246U);

    // Auto-lock & decoy hide entries.
    CHECK(vault.Tick(7000ULL));
    CHECK(vault.State() == VaultState::Locked);
    CHECK(vault.Unlock(decoyBytes, 7100ULL).is_ok());
    CHECK(vault.State() == VaultState::DecoyUnlocked);
    CHECK(vault.VisibleEntryCount() == 0U);

    // Checkpoint round-trip & corruption check.
    std::array<std::uint8_t, TotpVaultModel::kCheckpointBufferBytes + 64U> env{};
    const auto bytes = vault.SaveCheckpoint(env);
    CHECK(bytes.has_value());

    TotpVaultModel restored{};
    CHECK(restored.RestoreCheckpoint(std::span<const std::uint8_t>{env.data(), bytes.value()})
              .is_ok());
    CHECK(restored.State() == VaultState::Locked);
    CHECK(restored.Unlock(masterBytes, 8000ULL).is_ok());
    CredentialRecord rec{};
    CHECK(restored.ReadEntry(slot.value(), rec, 8100ULL).is_ok());
    CHECK(rec.label.view() == "GitHub");
    rec.Clear();

    env[bytes.value() - 1U] ^= 0xFFU;
    CHECK(!restored.RestoreCheckpoint(std::span<const std::uint8_t>{env.data(), bytes.value()})
               .is_ok());
    CHECK(restored.State() == VaultState::Unlocked);
}

void TestMediaDeckRecorder()
{
    using namespace gbx::apps::media_player;

    MediaDeckModel deck{};
    CHECK(deck.EnqueueTrack("Intro", "/sd/music/intro.wav", 5000U).is_ok());
    CHECK(deck.EnqueueTrack("Track Two", "/sd/music/two.wav", 8000U).is_ok());
    CHECK(deck.Play().is_ok());
    deck.SetVolume(120U);
    CHECK(deck.VolumePercent() == 100U);
    deck.AdvanceMs(6000U);
    CHECK(deck.CurrentTrackIndex() == 1U);
    CHECK(deck.Pause().is_ok());

    CHECK(!deck.StartRecording("memo1", 512ULL * 1024ULL).is_ok());
    CHECK(deck.StartRecording("memo1", 2ULL * 1024ULL * 1024ULL).is_ok());
    CHECK(deck.FeedAudioLevel(1200U, 250U, 2ULL * 1024ULL * 1024ULL).is_ok());
    CHECK(deck.PeakLevel() == 1200U);
    CHECK(deck.StopRecording().is_ok());

    std::array<std::uint8_t, MediaDeckModel::kCheckpointBufferBytes + 64U> env{};
    const auto saved = deck.SaveCheckpoint(env);
    CHECK(saved.has_value());

    MediaDeckModel restored{};
    CHECK(restored.RestoreCheckpoint(std::span<const std::uint8_t>{env.data(), saved.value()})
              .is_ok());
    CHECK(restored.TrackCount() == 2U);
    CHECK(restored.CurrentTrackIndex() == 1U);
    CHECK(restored.PeakLevel() == 1200U);

    env[saved.value() - 1U] ^= 0x77U;
    CHECK(!restored.RestoreCheckpoint(std::span<const std::uint8_t>{env.data(), saved.value()})
               .is_ok());
    CHECK(restored.TrackCount() == 2U);
}

} // namespace

int main()
{
    TestTotpBase32();
    TestVaultLifecycleCheckpoint();
    TestMediaDeckRecorder();
    if (g_failures != 0)
    {
        static_cast<void>(
            std::fprintf(stderr, "TestAppsVaultMediaWave2B FAILED (%d)\n", g_failures));
        return 1;
    }
    static_cast<void>(std::printf("TestAppsVaultMediaWave2B PASSED\n"));
    return 0;
}
