/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestBootloaderFastboot.cpp
 *
 * Unit tests for bootloader USB fastboot protocol framing and flash updates.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstdio>
#include <cstring>

#include "BootloaderTestHarness.hpp"
#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootCrypto.hpp"
#include "gbx/Bootloader/FastbootProtocol.hpp"

using namespace gbx::bootloader;

namespace
{

test_harness::VirtualFlashStorage g_flash;
test_harness::LoopbackTransport g_transport;
test_harness::FakeSecurityHardware g_security;
test_harness::FakeSystemActions g_actions;
std::array<u8, 65536> g_staging;

void InitTestFixture(BootMetadataStore& store, BootControlBlock& outBcb) noexcept
{
    g_flash.Reset();
    g_transport.Reset();
    g_security.snap = HardwareSecuritySnapshot{};
    g_actions = test_harness::FakeSystemActions{};

    BootOtaMetadata meta = BootMetadataStore::DefaultOta();
    meta.slots[0].health_state = BootSlotHealthState::ConfirmedHealthy;
    meta.slots[0].image_size_bytes = 4096;
    CHECK(store.CommitOta(meta).is_ok());

    outBcb = BootMetadataStore::DefaultControlBlock();
    for (usize i = 0; i < 32; ++i)
    {
        outBcb.ed25519_owner_pubkey[i] = static_cast<u8>(0xA0 + i);
    }
    outBcb.owner_key_present = 1;
    CHECK(store.CommitControlBlock(outBcb).is_ok());
}

void TestFastbootGetVarFlash(FastbootServer& server, BootMetadataStore& store)
{
    // getvar:all
    g_transport.PushCommand("getvar:all");
    server.Poll();
    CHECK(g_transport.TxContains("INFOversion: 0.4"));
    CHECK(g_transport.TxContains("INFOproduct: tdeck-plus"));
    CHECK(g_transport.TxContains("INFOunlocked: yes"));
    CHECK(g_transport.TxContains("OKAY"));

    // download + flash kernel_b in DEV UNLOCKED mode.
    std::array<u8, 5000> image{};
    for (usize i = 0; i < image.size(); ++i)
    {
        image[i] = static_cast<u8>((i * 37 + 13) & 0xFF);
    }

    g_transport.ClearTx();
    g_transport.PushCommand("download:00001388");
    server.Poll();
    CHECK(g_transport.TxContains("DATA00001388"));

    g_transport.ClearTx();
    g_transport.PushRx(image.data(), image.size());
    server.Poll();
    CHECK(g_transport.TxContains("OKAY"));

    g_transport.ClearTx();
    g_transport.PushCommand("flash:kernel_b");
    server.Poll();
    CHECK(g_transport.TxContains("OKAY"));

    BootOtaMetadata afterFlash{};
    CHECK(store.LoadOta(afterFlash));
    CHECK(afterFlash.slots[1].health_state == BootSlotHealthState::PendingVerify);
    CHECK(afterFlash.slots[1].remaining_boot_attempts == 3);
    CHECK(afterFlash.slots[1].image_size_bytes == image.size());

    // set_active:b
    g_transport.ClearTx();
    g_transport.PushCommand("set_active:b");
    server.Poll();
    CHECK(g_transport.TxContains("OKAY"));
    CHECK(store.LoadOta(afterFlash));
    CHECK(afterFlash.active_slot == BootSlotId::SlotB);
}

void TestFastbootProductionLockdown(FastbootServer& server, const BootControlBlock& bcb)
{
    g_security.snap.secure_boot_v2_enabled = true;
    g_security.snap.flash_encryption_xts_aes256 = true;
    g_security.snap.efuse_anti_rollback_version = 1;
    g_security.snap.efuse_hmac_slot_present = true;
    g_security.snap.owner_ed25519_key_set = true;

    g_transport.ClearTx();
    g_transport.PushCommand("oem lock");
    server.Poll();
    CHECK(g_transport.TxContains("OKAYlocked"));

    g_transport.ClearTx();
    g_transport.PushCommand("download:00000100");
    server.Poll();
    std::array<u8, 256> unsignedImg{};
    unsignedImg.fill(0x42);
    g_transport.PushRx(unsignedImg.data(), unsignedImg.size());
    server.Poll();
    g_transport.ClearTx();
    g_transport.PushCommand("flash:kernel_a");
    server.Poll();
    CHECK(g_transport.TxContains("FAIL"));

    // Signed trailer flash succeeds in ProductionLockdown.
    std::array<u8, 256 + kBootSignatureEnvelopeBytes> signedImg{};
    std::memcpy(signedImg.data(), unsignedImg.data(), unsignedImg.size());

    BootImageSignatureEnvelope env{};
    env.payload_size_bytes = 256;
    Sha256::Compute(unsignedImg.data(), unsignedImg.size(), env.payload_sha256);
    for (usize i = 0; i < 32; ++i)
    {
        env.ed25519_signature[i] =
            static_cast<u8>(env.payload_sha256[i] ^ bcb.ed25519_owner_pubkey[i]);
    }
    env.UpdateCrc32();

    std::array<u8, kBootSignatureEnvelopeBytes> envRaw{};
    CHECK(SerializeSignatureEnvelope(env, envRaw));
    std::memcpy(signedImg.data() + 256, envRaw.data(), envRaw.size());

    g_transport.ClearTx();
    g_transport.PushCommand("download:00000174");
    server.Poll();
    g_transport.PushRx(signedImg.data(), signedImg.size());
    server.Poll();
    g_transport.ClearTx();
    g_transport.PushCommand("flash:kernel_a");
    server.Poll();
    CHECK(g_transport.TxContains("OKAY"));
}

void TestFastbootPhysicalUnlock(FastbootServer& server, BootMetadataStore& store)
{
    g_transport.ClearTx();
    g_transport.PushCommand("oem unlock");
    server.Poll();
    CHECK(server.UiState().pendingUnlockConfirm);

    BootControlBlock lockedCheck{};
    CHECK(store.LoadControlBlock(lockedCheck));
    CHECK(lockedCheck.lock_state == BootloaderLockState::ProductionLockdown);

    server.ConfirmPhysicalUnlock();
    CHECK(!server.UiState().pendingUnlockConfirm);
    CHECK(store.LoadControlBlock(lockedCheck));
    CHECK(lockedCheck.lock_state == BootloaderLockState::DevUnlocked);
}

void TestFastbootProtocol()
{
    BootMetadataStore store(g_flash);
    BootControlBlock bcb{};
    InitTestFixture(store, bcb);

    FastbootServer server(g_flash, g_transport, g_security, g_actions, g_staging.data(),
                          g_staging.size());
    server.SetEd25519Verifier(test_harness::DummyEd25519Verify);

    TestFastbootGetVarFlash(server, store);
    TestFastbootProductionLockdown(server, bcb);
    TestFastbootPhysicalUnlock(server, store);
}

} // namespace

int main()
{
    TestFastbootProtocol();

    if (test_harness::g_failures != 0)
    {
        (void)std::fprintf(stderr,
                           "TestBootloaderFastboot FAILED (%d failures)\n", // NOLINT(cert-err33-c)
                           test_harness::g_failures);
        return 1;
    }

    std::printf("TestBootloaderFastboot PASSED\n");
    return 0;
}
