#include <array>
#include <cstdio>
#include <cstring>
#include <string_view>

#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootCrypto.hpp"
#include "gbx/Bootloader/BootDecisionEngine.hpp"
#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/FastbootProtocol.hpp"
#include "gbx/Bootloader/LockdownPolicy.hpp"
#include "gbx/Bootloader/RecoveryAssets.hpp"
#include "gbx/Bootloader/RecoveryMenuModel.hpp"
#include "gbx/Bootloader/RecoveryRenderer.hpp"

using namespace gbx::bootloader;

namespace
{

int g_failures = 0;

void CheckImpl(bool condition, const char* expr, int line) noexcept
{
    if (!condition)
    {
        (void)std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr); // NOLINT(cert-err33-c)
        ++g_failures;
    }
}

#define CHECK(cond) CheckImpl((cond), #cond, __LINE__)

// Sparse sector-backed 16 MB virtual flash kept in BSS so tests stay stack-light under ASan.
class VirtualFlashStorage final : public IBootFlashStorage
{
public:
    static constexpr usize kSectorBytes = 4096;
    static constexpr usize kMaxMappedSectors = 256;

    void Reset() noexcept
    {
        for (SectorSlot& slot : m_slots)
        {
            slot.used = false;
            slot.baseOffset = 0;
            slot.data.fill(0xFF);
        }
        m_eraseCount = 0;
        m_writeCount = 0;
        m_failNextErase = false;
    }

    void CorruptByte(u32 offset) noexcept
    {
        const u32 base = offset & ~(static_cast<u32>(kSectorBytes) - 1);
        if (SectorSlot* slot = AllocateSlot(base); slot != nullptr)
        {
            slot->data[offset - base] ^= 0x5A;
        }
    }

    u32 TotalBytes() const noexcept override { return kInternalFlashTotalBytes; }
    u32 SectorBytes() const noexcept override { return static_cast<u32>(kSectorBytes); }

    Status Read(u32 offset, u8* dst, usize len) noexcept override
    {
        if (!dst || !IsRangeInPartition(kInternalFlashTotalBytes, offset, len))
        {
            return StatusCode::OutOfRange;
        }

        usize done = 0;
        while (done < len)
        {
            const u32 cur = offset + static_cast<u32>(done);
            const u32 base = cur & ~(static_cast<u32>(kSectorBytes) - 1);
            const usize inSector = cur - base;
            const usize remain = len - done;
            const usize avail = kSectorBytes - inSector;
            const usize take = (remain < avail) ? remain : avail;

            SectorSlot* slot = FindSlot(base);
            if (!slot)
            {
                std::memset(dst + done, 0xFF, take);
            }
            else
            {
                std::memcpy(dst + done, slot->data.data() + inSector, take);
            }
            done += take;
        }

        return Status::ok();
    }

    Status EraseSector(u32 offset) noexcept override
    {
        if (m_failNextErase)
        {
            m_failNextErase = false;
            return StatusCode::InputOutputError;
        }
        if ((offset % kSectorBytes) != 0 || offset >= kInternalFlashTotalBytes)
        {
            return StatusCode::InvalidAlignment;
        }

        ++m_eraseCount;
        if (SectorSlot* slot = FindSlot(offset); slot != nullptr)
        {
            slot->data.fill(0xFF);
        }

        return Status::ok();
    }

    Status Write(u32 offset, const u8* src, usize len) noexcept override
    {
        if (!src || !IsRangeInPartition(kInternalFlashTotalBytes, offset, len))
        {
            return StatusCode::OutOfRange;
        }

        ++m_writeCount;
        usize done = 0;
        while (done < len)
        {
            const u32 cur = offset + static_cast<u32>(done);
            const u32 base = cur & ~(static_cast<u32>(kSectorBytes) - 1);
            const usize inSector = cur - base;
            const usize remain = len - done;
            const usize avail = kSectorBytes - inSector;
            const usize take = (remain < avail) ? remain : avail;

            SectorSlot* slot = AllocateSlot(base);
            if (!slot)
            {
                return StatusCode::OutOfMemory;
            }

            for (usize i = 0; i < take; ++i)
            {
                slot->data[inSector + i] &= src[done + i];
            }
            done += take;
        }

        return Status::ok();
    }

private:
    struct SectorSlot
    {
        bool used{false};
        u32 baseOffset{0};
        std::array<u8, kSectorBytes> data{};
    };

    SectorSlot* FindSlot(u32 base) noexcept
    {
        for (SectorSlot& slot : m_slots)
        {
            if (slot.used && slot.baseOffset == base)
            {
                return &slot;
            }
        }
        return nullptr;
    }

    SectorSlot* AllocateSlot(u32 base) noexcept
    {
        if (SectorSlot* existing = FindSlot(base); existing != nullptr)
        {
            return existing;
        }
        for (SectorSlot& slot : m_slots)
        {
            if (!slot.used)
            {
                slot.used = true;
                slot.baseOffset = base;
                slot.data.fill(0xFF);
                return &slot;
            }
        }
        return nullptr;
    }

    std::array<SectorSlot, kMaxMappedSectors> m_slots{};
    u32 m_eraseCount{0};
    u32 m_writeCount{0};
    bool m_failNextErase{false};
};

class LoopbackTransport final : public IBootTransport
{
public:
    static constexpr usize kCap = 32768;

    void Reset() noexcept
    {
        m_rxHead = 0;
        m_rxTail = 0;
        m_txLen = 0;
        m_txLog[0] = '\0';
        m_connected = true;
    }

    void PushRx(const void* data, usize len) noexcept
    {
        const auto* bytes = static_cast<const u8*>(data);
        for (usize i = 0; i < len && m_rxTail < kCap; ++i)
        {
            m_rx[m_rxTail++] = bytes[i];
        }
    }

    void PushCommand(const char* cmd) noexcept { PushRx(cmd, std::strlen(cmd)); }

    bool TxContains(const char* needle) const noexcept
    {
        return std::strstr(m_txLog, needle) != nullptr;
    }

    void ClearTx() noexcept
    {
        m_txLen = 0;
        m_txLog[0] = '\0';
    }

    usize AvailableBytes() noexcept override { return m_rxTail - m_rxHead; }

    usize Read(u8* dst, usize maxLen) noexcept override
    {
        const usize avail = AvailableBytes();
        const usize take = (avail < maxLen) ? avail : maxLen;
        if (take > 0)
        {
            std::memcpy(dst, m_rx.data() + m_rxHead, take);
            m_rxHead += take;
            if (m_rxHead == m_rxTail)
            {
                m_rxHead = 0;
                m_rxTail = 0;
            }
        }
        return take;
    }

    usize Write(const u8* src, usize len) noexcept override
    {
        if (m_txLen + len + 1 < sizeof(m_txLog))
        {
            std::memcpy(m_txLog + m_txLen, src, len);
            m_txLen += len;
            m_txLog[m_txLen++] = '\n';
            m_txLog[m_txLen] = '\0';
        }
        return len;
    }

    bool IsConnected() noexcept override { return m_connected; }
    u32 LinkSpeedMbps() const noexcept override { return 12; }

private:
    std::array<u8, kCap> m_rx{};
    usize m_rxHead{0};
    usize m_rxTail{0};
    char m_txLog[8192]{};
    usize m_txLen{0};
    bool m_connected{true};
};

struct FakeSecurityHardware final : public ISecurityHardware
{
    HardwareSecuritySnapshot snap{};

    HardwareSecuritySnapshot ReadSnapshot() const noexcept override { return snap; }
};

struct FakeSystemActions final : public IBootSystemActions
{
    u32 nowMs{1000};
    usize psramBytes{8 * 1024 * 1024};
    bool bootRamCalled{false};
    usize bootRamSize{0};

    void Reboot() noexcept override {}
    void PowerOff() noexcept override {}

    Status BootFromRam(const u8*, usize size) noexcept override
    {
        bootRamCalled = true;
        bootRamSize = size;
        return Status::ok();
    }

    void LogLine(std::string_view) noexcept override {}
    u32 MonotonicMs() const noexcept override { return nowMs; }
    usize AvailablePsramBytes() const noexcept override { return psramBytes; }
    std::string_view DeviceSerial() const noexcept override { return "GBX-F09E9E00AD18"; }
};

bool DummyEd25519Verify(const u8 pubkey[32], const u8* msg, usize len, const u8 sig[64]) noexcept
{
    if (len != 32)
    {
        return false;
    }

    for (usize i = 0; i < 32; ++i)
    {
        if (sig[i] != static_cast<u8>(msg[i] ^ pubkey[i]))
        {
            return false;
        }
    }

    return true;
}

VirtualFlashStorage g_flash;
LoopbackTransport g_transport;
FakeSecurityHardware g_security;
FakeSystemActions g_actions;
std::array<u8, 65536> g_staging;
std::array<u16, kFramebufferPixels> g_framebuffer;

void TestControlBlockEventLog()
{
    g_flash.Reset();
    BootMetadataStore store(g_flash);

    BootControlBlock bcb = BootMetadataStore::DefaultControlBlock();
    CHECK(sizeof(BootControlBlock) == 128);
    CHECK(bcb.VerifyIntegrity());
    CHECK(store.CommitControlBlock(bcb).is_ok());

    BootControlBlock loaded{};
    CHECK(store.LoadControlBlock(loaded));
    CHECK(loaded.sequence_number == 2);
    CHECK(loaded.lock_state == BootloaderLockState::DevUnlocked);

    // Corrupt primary copy -> must recover from backup.
    g_flash.CorruptByte(kControlBlockPrimaryOffset + 12);
    BootControlBlock recovered{};
    CHECK(store.LoadControlBlock(recovered));
    CHECK(recovered.sequence_number == 2);

    // Commit newer sequence -> highest valid sequence wins.
    recovered.request_mode = BootRequestMode::Fastboot;
    CHECK(store.CommitControlBlock(recovered).is_ok());
    BootControlBlock latest{};
    CHECK(store.LoadControlBlock(latest));
    CHECK(latest.sequence_number == 3);
    CHECK(latest.request_mode == BootRequestMode::Fastboot);

    // Event log ring wrap (> 64 entries).
    BootEventLog log = BootMetadataStore::EmptyEventLog();
    for (u32 i = 0; i < 70; ++i)
    {
        BootEventRecord rec{};
        rec.sequence_number = i + 1;
        rec.slot = static_cast<u8>(i & 1);
        rec.to_state = static_cast<u8>(BootSlotHealthState::PendingVerify);
        CHECK(store.AppendEvent(log, rec).is_ok());
    }

    BootEventLog loadedLog{};
    CHECK(store.LoadEventLog(loadedLog));
    CHECK(loadedLog.entry_count == kBootEventLogCapacity);

    const BootEventRecord* newest = store.GetEventFromNewest(loadedLog, 0);
    const BootEventRecord* oldest = store.GetEventFromNewest(loadedLog, kBootEventLogCapacity - 1);
    CHECK(newest != nullptr && newest->sequence_number == 70);
    CHECK(oldest != nullptr && oldest->sequence_number == 7);
}

void TestBootDecisionRollback()
{
    g_flash.Reset();
    BootMetadataStore store(g_flash);
    BootSelector selector(g_flash);

    BootOtaMetadata meta = BootMetadataStore::DefaultOta();
    meta.slots[0].health_state = BootSlotHealthState::ConfirmedHealthy;
    meta.slots[0].image_size_bytes = 65536;
    meta.slots[1].health_state = BootSlotHealthState::PendingVerify;
    meta.slots[1].remaining_boot_attempts = 3;
    meta.slots[1].image_size_bytes = 65536;
    meta.active_slot = BootSlotId::SlotB;
    meta.last_known_good_slot = BootSlotId::SlotA;
    CHECK(store.CommitOta(meta).is_ok());

    BootTrackballState idleTb{};
    BootDecision d1 = selector.SelectTarget(idleTb, 1);
    BootDecision d2 = selector.SelectTarget(idleTb, 1);
    BootDecision d3 = selector.SelectTarget(idleTb, 1);
    BootDecision d4 = selector.SelectTarget(idleTb, 1);
    CHECK(d1.target == BootSlotId::SlotB && d1.reason == BootDecisionReason::PendingTrialSlot);
    CHECK(d2.target == BootSlotId::SlotB);
    CHECK(d3.target == BootSlotId::SlotB);
    CHECK(d4.target == BootSlotId::SlotA && d4.rolled_back &&
          d4.reason == BootDecisionReason::RollbackFallback);

    // One-shot Fastboot request in BCB consumed once.
    BootControlBlock bcb = BootMetadataStore::DefaultControlBlock();
    bcb.request_mode = BootRequestMode::Fastboot;
    CHECK(store.CommitControlBlock(bcb).is_ok());
    BootDecision df = selector.SelectTarget(idleTb, 2);
    CHECK(df.start_in_fastboot && df.reason == BootDecisionReason::OneShotFastboot);
    BootDecision da = selector.SelectTarget(idleTb, 2);
    CHECK(!da.start_in_fastboot && da.target == BootSlotId::SlotA);

    // Direct Trackball GPIOs.
    BootTrackballState clickTb{};
    clickTb.click = true;
    BootDecision dc = selector.SelectTarget(clickTb, 0);
    CHECK(dc.target == BootSlotId::Recovery && dc.reason == BootDecisionReason::TrackballRecovery);

    BootTrackballState downTb{};
    downTb.down = true;
    BootDecision dd = selector.SelectTarget(downTb, 0);
    CHECK(dd.start_in_fastboot && dd.reason == BootDecisionReason::TrackballFastboot);

    // No bootable slots -> Recovery.
    g_flash.Reset();
    BootOtaMetadata emptyMeta = BootMetadataStore::DefaultOta();
    CHECK(store.CommitOta(emptyMeta).is_ok());
    BootDecision dr = selector.SelectTarget(idleTb, 0);
    CHECK(dr.target == BootSlotId::Recovery && dr.reason == BootDecisionReason::NoBootableSlot);
}

void TestSha256Vectors()
{
    Sha256Digest digest{};
    char hex[65]{};

    Sha256::Compute(nullptr, 0, digest);
    (void)FormatHexBytes(digest.data(), digest.size(), hex, sizeof(hex), false);
    CHECK(std::strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") ==
          0);

    const char* abc = "abc";
    Sha256::Compute(reinterpret_cast<const u8*>(abc), 3, digest);
    (void)FormatHexBytes(digest.data(), digest.size(), hex, sizeof(hex), false);
    CHECK(std::strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") ==
          0);

    const char* multi = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    Sha256::Compute(reinterpret_cast<const u8*>(multi), std::strlen(multi), digest);
    (void)FormatHexBytes(digest.data(), digest.size(), hex, sizeof(hex), false);
    CHECK(std::strcmp(hex, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1") ==
          0);
}

void TestLockdownPolicy()
{
    BootControlBlock bcb = BootMetadataStore::DefaultControlBlock();
    HardwareSecuritySnapshot hw{};
    hw.owner_ed25519_key_set = true;

    LockdownEvaluation eval = LockdownGuard::Evaluate(hw, bcb);
    CHECK(!eval.effective_locked_status);
    CHECK(std::strcmp(LockdownGuard::StatusLabel(eval), "DEV UNLOCKED") == 0);

    const char* reason = nullptr;
    CHECK(!LockdownGuard::RequestLock(bcb, hw, reason));
    CHECK(reason != nullptr);

    // Missing even 1 hardware requirement must NEVER report LOCKED.
    bcb.lock_state = BootloaderLockState::ProductionLockdown;
    hw.secure_boot_v2_enabled = true;
    hw.flash_encryption_xts_aes256 = true;
    hw.efuse_anti_rollback_version = 1;
    hw.efuse_hmac_slot_present = false;
    eval = LockdownGuard::Evaluate(hw, bcb);
    CHECK(eval.met_count == 4);
    CHECK(!eval.effective_locked_status);
    CHECK(std::strcmp(LockdownGuard::StatusLabel(eval), "DEV UNLOCKED") == 0);

    // All 5 present -> LOCKED.
    hw.efuse_hmac_slot_present = true;
    eval = LockdownGuard::Evaluate(hw, bcb);
    CHECK(eval.all_production_requirements_met && eval.effective_locked_status);
    CHECK(std::strcmp(LockdownGuard::StatusLabel(eval), "LOCKED") == 0);

    // Partition policy checks.
    CHECK(!LockdownGuard::CanFlash(BootPartitionId::Bootloader, BootloaderLockState::DevUnlocked,
                                   true));
    CHECK(!LockdownGuard::CanFlash(BootPartitionId::PartitionTableMeta,
                                   BootloaderLockState::ProductionLockdown, true));
    CHECK(!LockdownGuard::CanFlash(BootPartitionId::KernelSlotB,
                                   BootloaderLockState::ProductionLockdown, false));
    CHECK(LockdownGuard::CanFlash(BootPartitionId::KernelSlotB,
                                  BootloaderLockState::ProductionLockdown, true));
    CHECK(!LockdownGuard::CanErase(BootPartitionId::Recovery, BootloaderLockState::DevUnlocked));
    CHECK(!LockdownGuard::CanErase(BootPartitionId::Bootloader, BootloaderLockState::DevUnlocked));
    CHECK(!LockdownGuard::CanErase(BootPartitionId::PartitionTableMeta,
                                   BootloaderLockState::DevUnlocked));
    CHECK(LockdownGuard::CanErase(BootPartitionId::FlashXipCache,
                                  BootloaderLockState::ProductionLockdown));
    CHECK(!LockdownGuard::CanErase(BootPartitionId::KernelSlotA,
                                   BootloaderLockState::ProductionLockdown));
}

void TestFastbootProtocol()
{
    g_flash.Reset();
    g_transport.Reset();
    g_security.snap = HardwareSecuritySnapshot{};
    g_actions = FakeSystemActions{};

    BootMetadataStore store(g_flash);
    BootOtaMetadata meta = BootMetadataStore::DefaultOta();
    meta.slots[0].health_state = BootSlotHealthState::ConfirmedHealthy;
    meta.slots[0].image_size_bytes = 4096;
    CHECK(store.CommitOta(meta).is_ok());

    BootControlBlock bcb = BootMetadataStore::DefaultControlBlock();
    for (usize i = 0; i < 32; ++i)
    {
        bcb.ed25519_owner_pubkey[i] = static_cast<u8>(0xA0 + i);
    }
    bcb.owner_key_present = 1;
    CHECK(store.CommitControlBlock(bcb).is_ok());

    FastbootServer server(g_flash, g_transport, g_security, g_actions, g_staging.data(),
                          g_staging.size());
    server.SetEd25519Verifier(DummyEd25519Verify);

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

    // Enable ProductionLockdown and verify unsigned flash is rejected.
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

    // oem unlock requires physical confirmation.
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

void TestRecoveryMenu()
{
    RecoveryMenu menu;
    menu.Enter(RecoveryScreenId::RecoveryMain, true);

    // Swallow initial held press until release.
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Down, true, false, 100});
    CHECK(menu.SelectedRow() == 0);
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Down, false, false, 120});

    // First Down moves to 1; auto-repeat fires after 350 ms, then every 85 ms.
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Down, true, false, 200});
    CHECK(menu.SelectedRow() == 1);
    menu.Tick(549);
    CHECK(menu.SelectedRow() == 1);
    menu.Tick(550);
    CHECK(menu.SelectedRow() == 2);
    menu.Tick(635);
    CHECK(menu.SelectedRow() == 3);
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Down, false, false, 640});

    // Move to row 5 (Wipe data / Factory reset) and open WipeConfirm via Right.
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Down, true, false, 700});
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Down, false, false, 710});
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Down, true, false, 720});
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Down, false, false, 730});
    CHECK(menu.SelectedRow() == 5);

    (void)menu.HandleInput(BootInputEvent{BootInputKey::Right, true, false, 740});
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Right, false, false, 745});
    CHECK(menu.CurrentScreen() == RecoveryScreenId::WipeConfirm);
    CHECK(menu.SelectedRow() == 1);
    CHECK(!menu.ScrubSd());

    // Toggle scrub SD, then cancel -> scrub resets and cursor restores to row 5.
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Up, true, false, 750});
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Up, false, false, 755});
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Enter, true, false, 760});
    CHECK(menu.ScrubSd());
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Back, true, false, 770});
    CHECK(menu.CurrentScreen() == RecoveryScreenId::RecoveryMain);
    CHECK(menu.SelectedRow() == 5);
    CHECK(!menu.ScrubSd());

    // Wipe progress locks out Back until FinishWipe.
    menu.BeginWipe(true, 10);
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Back, true, false, 800});
    CHECK(menu.CurrentScreen() == RecoveryScreenId::WipeProgress);
    menu.FinishWipe(true, "DONE");
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Back, true, false, 900});
    CHECK(menu.CurrentScreen() == RecoveryScreenId::RecoveryMain);

    // Slot manager safety: unbootable inactive slot blocks SwitchSlot & MarkActiveBad.
    BootOtaMetadata ota = BootMetadataStore::DefaultOta();
    ota.active_slot = BootSlotId::SlotA;
    ota.slots[0].health_state = BootSlotHealthState::ConfirmedHealthy;
    ota.slots[0].image_size_bytes = 65536;
    ota.slots[1].health_state = BootSlotHealthState::Empty;
    BootControlBlock bcb = BootMetadataStore::DefaultControlBlock();
    HardwareSecuritySnapshot hw{};
    SdUpdateInfo sd{};
    menu.SetContext(ota, true, bcb, true, hw, sd);
    menu.ShowScreen(RecoveryScreenId::SlotManager);
    CHECK(menu.SelectedRow() == 3);

    // Move to row 0 (Switch) and press Enter -> blocked (None).
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Up, true, false, 910});
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Up, true, false, 920});
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Up, true, false, 930});
    CHECK(menu.SelectedRow() == 0);
    RecoveryActionRequest blockedReq =
        menu.HandleInput(BootInputEvent{BootInputKey::Enter, true, false, 940});
    CHECK(blockedReq.kind == RecoveryActionKind::None);
}

void TestRecoveryRenderer()
{
    RecoveryRenderState state{};
    state.ota = BootMetadataStore::DefaultOta();
    state.ota.slots[0].health_state = BootSlotHealthState::ConfirmedHealthy;
    state.ota.slots[0].image_size_bytes = 65536;
    state.ota.slots[1].health_state = BootSlotHealthState::RolledBack;
    state.ota.slots[1].rollback_counter = 1;
    state.ota.sequence_number = 1042;
    state.otaValid = true;
    state.bcb = BootMetadataStore::DefaultControlBlock();
    state.bcbValid = true;
    state.eventLog = BootMetadataStore::EmptyEventLog();
    state.eventLogValid = true;
    state.crashDump.present = true;
    state.crashDump.slot = 1;
    state.crashDump.fault_pc = 0x42018C34;
    CopyString(state.crashDump.process_name, sizeof(state.crashDump.process_name), "DisplayServer");
    CopyString(state.crashDump.exception_name, sizeof(state.crashDump.exception_name),
               "LoadProhibited");
    CopyString(state.crashDump.reset_name, sizeof(state.crashDump.reset_name), "Panic");
    state.security.owner_ed25519_key_set = true;

    const RecoveryScreenId allScreens[9] = {
        RecoveryScreenId::FastbootIdle,     RecoveryScreenId::FastbootFlashing,
        RecoveryScreenId::RecoveryMain,     RecoveryScreenId::WipeConfirm,
        RecoveryScreenId::WipeProgress,     RecoveryScreenId::ApplyUpdateSd,
        RecoveryScreenId::SlotManager,      RecoveryScreenId::CrashLogs,
        RecoveryScreenId::SecurityLockdown,
    };

    RecoveryRenderer renderer(g_framebuffer.data());

    for (RecoveryScreenId scr : allScreens)
    {
        state.screen = scr;
        state.selectedRow = (scr == RecoveryScreenId::WipeConfirm) ? 1 : 0;
        renderer.Render(state);

        if (scr == RecoveryScreenId::FastbootIdle)
        {
            bool foundNonBlack = false;
            for (i32 y = 0; y < static_cast<i32>(assets::kMascotHeight); ++y)
            {
                for (i32 x = 0; x < static_cast<i32>(assets::kMascotWidth); ++x)
                {
                    const u16 src = assets::kFastbootMascotRgb565[y * assets::kMascotWidth + x];
                    CHECK(g_framebuffer[(1 + y) * 320 + (96 + x)] == src);
                    if (src != 0)
                    {
                        foundNonBlack = true;
                    }
                }
            }
            CHECK(foundNonBlack);
            CHECK(g_framebuffer[116 * 320 + 83] == palette::kBlue);
        }
        else if (scr == RecoveryScreenId::RecoveryMain)
        {
            CHECK(g_framebuffer[46 * 320 + 0] == palette::kBlue);
            CHECK(g_framebuffer[46 * 320 + 4] == palette::kFocus);
        }
        else if (scr == RecoveryScreenId::WipeConfirm)
        {
            CHECK(g_framebuffer[51 * 320 + 8] == palette::kRed);
        }
        else if (scr == RecoveryScreenId::SecurityLockdown)
        {
            CHECK(g_framebuffer[7 * 320 + 221] == palette::kWarn);
        }
    }

    // All 5 flags + ProductionLockdown -> header switches to green LOCKED dot.
    state.screen = RecoveryScreenId::SecurityLockdown;
    state.bcb.lock_state = BootloaderLockState::ProductionLockdown;
    state.security.secure_boot_v2_enabled = true;
    state.security.flash_encryption_xts_aes256 = true;
    state.security.efuse_anti_rollback_version = 1;
    state.security.efuse_hmac_slot_present = true;
    state.security.owner_ed25519_key_set = true;
    renderer.Render(state);
    CHECK(g_framebuffer[7 * 320 + 263] == palette::kOk);
}

} // namespace

int main()
{
    TestControlBlockEventLog();
    TestBootDecisionRollback();
    TestSha256Vectors();
    TestLockdownPolicy();
    TestFastbootProtocol();
    TestRecoveryMenu();
    TestRecoveryRenderer();

    if (g_failures != 0)
    {
        (void)std::fprintf(stderr,
                           "TestBootloaderRecovery FAILED (%d failures)\n", // NOLINT(cert-err33-c)
                           g_failures);
        return 1;
    }

    std::printf("TestBootloaderRecovery PASSED (all 7 suites)\n");
    return 0;
}
