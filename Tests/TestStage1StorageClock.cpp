/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests (Host ASan/UBSan Integration Suite)
 * Module: TestStage1StorageClock
 * File:   TestStage1StorageClock.cpp
 *
 * End-to-end verification of Stage 1 Persistence, SPI2 Bus Arbiter, microSD
 * SPI + FAT32 (UTF-8 LFN + hot-eject), Internal Flash wear-leveling LittleFS
 * (A/B superblocks + mid-write power-loss recovery), VFS/MountTable wiring,
 * Settings/Storage services, and Real RTC + Wall Clock + Alarms/Reminders.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>

#include "Stage1StorageHarness.hpp"
#include "Stage1VfsHarness.hpp"
#include "gbx/Environment/SettingsBrokerService/PersistentSettingsRepository.hpp"
#include "gbx/Environment/SettingsBrokerService/WallClockManager.hpp"
#include "gbx/Environment/StorageMountService/StoragePersistenceCoordinator.hpp"
#include "gbx/Hardware/Realizations/Esp32S3FlashBlockDevice.hpp"
#include "gbx/Hardware/Realizations/Esp32S3RtcClock.hpp"
#include "gbx/Hardware/Realizations/Esp32S3SdSpiDevice.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Spi2BusArbiter.hpp"
#include "gbx/Kernel/MemoryManagement/PsramPoolManager.hpp"
#include "gbx/Kernel/VirtualFileSystem/Fat32FileSystem.hpp"
#include "gbx/Kernel/VirtualFileSystem/LittleFsVolume.hpp"
#include "gbx/Kernel/VirtualFileSystem/MountTable.hpp"
#include "gbx/Kernel/VirtualFileSystem/VfsRouter.hpp"

namespace
{

using namespace gbx::foundation;
using namespace gbx::hardware::realizations;
using namespace gbx::kernel::messaging;
using namespace gbx::kernel::virtual_file_system;
using namespace gbx::environment::storage_mount_service;
using namespace gbx::environment::settings_broker_service;
using namespace gbx::stage1_test;

int g_failures = 0;

void Check(bool cond, const char* expr, int line) noexcept
{
    if (!cond)
    {
        std::printf("FAIL TestStage1StorageClock:%d: %s\n", line, expr);
        ++g_failures;
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

bool ReadCardDetectFromPort(void* ctx) noexcept
{
    return static_cast<const VirtualSdhcSpiPort*>(ctx)->m_cardInserted;
}

#include "Stage1MediaChecks.hpp"

void VerifyRebootPersistence(Esp32S3FlashBlockDevice& flashDev, Esp32S3SdSpiDevice& sdDev,
                             MockRtcPort& rtcPort, RtcBridgeAdapter& rtcBridge,
                             std::int64_t tBase) noexcept
{
    rtcPort.m_rtcUs += 180ULL * 1000000ULL;
    LittleFsVolume flashReboot{};
    Fat32FileSystem sdReboot{};
    CHECK(flashReboot.Mount(flashDev).is_ok());
    CHECK(sdReboot.Mount(sdDev).is_ok());
    MountTable mt2{};
    CHECK(mt2.Mount("/flash", &flashReboot, MountOptions{GBX_MOUNT_FLAG_NONE}).has_value());
    CHECK(mt2.Mount("/sd", &sdReboot, MountOptions{GBX_MOUNT_FLAG_NONE}).has_value());
    VfsRouter vfs2{mt2};
    VfsFileAdapter adapter2{vfs2, MakeSystemVfsCaller()};
    StoragePersistenceCoordinator storage2{adapter2};
    CHECK(storage2.InitializeFlashTier().is_ok());
    CHECK(storage2.MountSdCard(false).is_ok());

    PersistentSettingsRepository repo2{};
    CHECK(repo2.LoadFlashState(storage2).is_ok());
    CHECK(repo2.Theme().value() == "amber_e72" && repo2.Language().value() == "ru");
    CHECK(repo2.PinHashHex().value() == "a1b2c3d4e5f6");
    CHECK(repo2.FindWifiProfile("FieldMeshAP") != nullptr);
    CHECK(repo2.LoadContactsFromSd(storage2).is_ok() && repo2.FindContact("Alice") != nullptr);
    std::array<std::uint8_t, 64U> noteBuf{};
    const auto noteRd = repo2.LoadNote(storage2, "field.txt", noteBuf);
    const std::string_view noteText{reinterpret_cast<const char*>(noteBuf.data()),
                                    noteRd.has_value() ? noteRd.value() : 0U};
    CHECK(noteRd.has_value() && noteText == "Meet at 07:30 UTC+3");
    std::array<std::uint8_t, 8U> fileBuf{};
    const auto fileRd = repo2.LoadUserFile(storage2, "track.bin", fileBuf);
    CHECK(fileRd.has_value() && fileRd.value() == 4U && fileBuf[0] == 0xDEU && fileBuf[3] == 0xEFU);

    WallClockManager clock2{};
    CHECK(clock2.BootRestore(storage2, &rtcBridge).is_ok());
    CHECK(clock2.NowUtc(&rtcBridge).unix_seconds == tBase + 190LL);
    std::array<DueClockEvent, 4U> due{};
    CHECK(clock2.PollDueEvents(&rtcBridge, due) == 1U);
    CHECK(due[0].kind == DueClockEventKind::CalendarReminder && due[0].title == "Radio Net Check");

    rtcPort.m_rtcUs += 120ULL * 1000000ULL;
    CHECK(clock2.PollDueEvents(&rtcBridge, due) == 1U);
    CHECK(due[0].kind == DueClockEventKind::Alarm && due[0].title == "Standup");
    CHECK(clock2.SnoozeAlarm(due[0].itemId, 5U, &rtcBridge).is_ok());
    rtcPort.m_rtcUs += 300ULL * 1000000ULL;
    CHECK(clock2.PollDueEvents(&rtcBridge, due) == 1U);
    CHECK(due[0].kind == DueClockEventKind::Alarm && due[0].title == "Standup");

    // Cold boot WITHOUT SD card and with wiped RTC slow RAM -> OS boots cleanly on /flash!
    rtcPort.ClearSlowMemoryColdBoot();
    MountTable mtNoSd{};
    CHECK(mtNoSd.Mount("/flash", &flashReboot, MountOptions{GBX_MOUNT_FLAG_NONE}).has_value());
    VfsRouter vfsNoSd{mtNoSd};
    VfsFileAdapter adapterNoSd{vfsNoSd, MakeSystemVfsCaller()};
    StoragePersistenceCoordinator storageNoSd{adapterNoSd};
    CHECK(storageNoSd.InitializeFlashTier().is_ok());
    CHECK(!storageNoSd.IsSdMounted());
    CHECK(storageNoSd.ReadSd("notes/field.txt", noteBuf).error().code() ==
          StatusCode::MediaRemoved);

    PersistentSettingsRepository repoNoSd{};
    CHECK(repoNoSd.LoadFlashState(storageNoSd).is_ok());
    CHECK(repoNoSd.Theme().value() == "amber_e72" && repoNoSd.WifiProfileCount() == 1U);

    WallClockManager clockCold{};
    CHECK(clockCold.BootRestore(storageNoSd, &rtcBridge).is_ok());
    CHECK(clockCold.NowUtc(&rtcBridge).unix_seconds == tBase + 10LL);
    CHECK(clockCold.AlarmCount() == 1U && clockCold.ReminderCount() == 1U);
}

void SeedSettingsClockState(StoragePersistenceCoordinator& storage, MemoryNorFlashPort& norPort,
                            MockRtcPort& rtcPort, RtcBridgeAdapter& rtcBridge,
                            std::int64_t tBase) noexcept
{
    PersistentSettingsRepository repo{};
    CHECK(repo.SetTheme("amber_e72").is_ok() && repo.SetLanguage("ru").is_ok());
    CHECK(repo.SetTimeZoneName("Europe/Moscow").is_ok() &&
          repo.SetPinHashHex("a1b2c3d4e5f6").is_ok());
    WifiProfileRecord wifi{};
    CHECK(wifi.ssid.assign("FieldMeshAP") && wifi.secret.assign("s3cr3tPsk!"));
    CHECK(repo.UpsertWifiProfile(wifi).is_ok() && repo.SaveFlashState(storage).is_ok());
    CHECK(repo.AppendSystemLog(storage, "boot: stage1 mounted").is_ok());

    ContactRecord contact{};
    CHECK(contact.displayName.assign("Alice") && contact.handleOrPhone.assign("@alice_mesh"));
    CHECK(repo.UpsertContact(contact).is_ok() && repo.SaveContactsToSd(storage).is_ok());
    CHECK(repo.SaveNote(storage, "field.txt", "Meet at 07:30 UTC+3").is_ok());
    const std::array<std::uint8_t, 4U> binPayload{0xDE, 0xAD, 0xBE, 0xEF};
    CHECK(repo.SaveUserFile(storage, "track.bin", binPayload).is_ok());

    WallClockManager clockMgr{};
    CHECK(clockMgr
              .SetTimeZoneOffset(gbx::api::system::TimeZoneOffset::from_hours_minutes(3, 0),
                                 &rtcBridge)
              .is_ok());
    CHECK(clockMgr.ApplyNtpSync(tBase, 0U, 24U, &rtcBridge).is_ok());
    CHECK(clockMgr.SyncSource() == gbx::api::system::TimeSyncSource::Network);
    CHECK(clockMgr
              .ApplyGnssSync(gbx::api::system::UtcTimestamp::from_unix_seconds(tBase + 10LL), true,
                             &rtcBridge)
              .is_ok());
    CHECK(clockMgr.SyncSource() == gbx::api::system::TimeSyncSource::GnssPps);
    CHECK(clockMgr.AddAlarm(11U, 5U, 0x7FU, "Standup").has_value());
    CHECK(clockMgr.AddCalendarReminder(tBase + 180LL, "Radio Net Check").has_value());
    CHECK(clockMgr.SyncWakeTimer(&rtcBridge, rtcBridge).is_ok());
    CHECK(rtcPort.m_wakeArmed && rtcPort.m_armedDeltaUs == 170ULL * 1000000ULL);
    CHECK(clockMgr.PersistState(storage, &rtcBridge).is_ok());

    // Power cut mid-save of settings update: previous amber_e72 must survive!
    CHECK(repo.SetTheme("broken_half_write").is_ok());
    norPort.ArmPowerCutAfterBytes(96U);
    CHECK(!repo.SaveFlashState(storage).is_ok());
    norPort.ClearPowerCut();
}

void TestPoolUsage() noexcept
{
    using namespace gbx::kernel::memory;
    constexpr auto page = PsramPoolManager::kPageSizeBytes;
    alignas(32) static std::array<std::uint8_t, 4U * page> backing{};
    ArenaManager arenas{};
    PsramPoolManager pool{arenas};
    CHECK(pool.Initialize(backing.data(), backing.size()).is_ok());
    CHECK(pool.Stats().totalPages == 4U && pool.Stats().usedPages == 0U);
    CHECK(pool.AllocateProcessArena(3U, page * 2U, 0U).has_value());
    const auto allocated = pool.Stats();
    CHECK(allocated.usedPages * page == 2U * page);
    CHECK(allocated.totalPages * page == backing.size());
    CHECK(pool.ReleaseProcessArena(3U).is_ok());
    CHECK(pool.Stats().freePages == 4U);
}

void CheckCapacity(VfsRouter& vfs, std::string_view root, std::uint64_t expectedTotal) noexcept
{
    const auto caller = MakeSystemVfsCaller();
    const auto before = vfs.StatFs(root, caller);
    CHECK(before && before->totalBytes == expectedTotal && before->freeBytes > 0U);
    const auto path = root == "/flash" ? "/flash/size.bin" : "/sd/size.bin";
    const std::array<std::uint8_t, 600> bytes{};
    CHECK(vfs.WriteFileAtomic(path, bytes, caller).is_ok());
    const auto after = vfs.StatFs(root, caller);
    CHECK(after && before && after->totalBytes == before->totalBytes &&
          after->freeBytes < before->freeBytes && after->freeBytes <= after->totalBytes);
    CHECK(vfs.Unlink(path, caller).is_ok());
    const auto freed = vfs.StatFs(root, caller);
    CHECK(freed && before && freed->freeBytes == before->freeBytes);
}

void CheckExclusiveTemps(MountTable& mounts, std::string_view collision, std::string_view target)
{
    const auto caller = MakeSystemVfsCaller();
    VfsRouter router{mounts};
    const auto existing = router.Open(collision, GBX_OPEN_WRITE | GBX_OPEN_CREATE, caller);
    CHECK(existing.has_value());
    const std::array<std::uint8_t, 2U> original{13U, 42U};
    CHECK(router.Write(*existing, caller.processId, 0U, original).has_value());
    CHECK(router.Close(*existing, caller.processId).is_ok());
    const std::array<std::uint8_t, 1U> replacement{7U};
    CHECK(router.WriteFileAtomic(target, replacement, caller).is_ok());
    const auto saved = router.Open(collision, GBX_OPEN_READ, caller);
    CHECK(saved.has_value());
    std::array<std::uint8_t, 2U> readback{};
    CHECK(router.Read(*saved, caller.processId, 0U, readback).has_value());
    CHECK(original == readback);
    CHECK(router.Close(*saved, caller.processId).is_ok());
    CHECK(router.Unlink(collision, caller).is_ok());
    CHECK(router.Unlink(target, caller).is_ok());
}

void CheckFlashSafety()
{
    std::array<std::uint8_t, 4096U * 8U> image{};
    image.fill(0xFFU);
    image.back() = 0U;
    MemoryNorFlashPort port{image};
    Esp32S3FlashBlockDevice device{&port};
    LittleFsVolume volume{};
    CHECK(device.initialize().is_ok());
    CHECK(volume.FormatIfErased(device) == StatusCode::CheckpointCorrupt);
    CHECK(port.TotalEraseOps() == 0U);
    image.back() = 0xFFU;
    CHECK(volume.FormatIfErased(device).is_ok());
    volume.Unmount();
    unsigned calls = 0U;
    device.SetCoreParkHooks({[](void* context) noexcept -> Status {
                                 return ++*static_cast<unsigned*>(context) == 2U
                                            ? Status{StatusCode::TimedOut}
                                            : Status::ok();
                             },
                             [](void*) noexcept {}, &calls});
    CHECK(volume.Mount(device) == StatusCode::TimedOut);
    CHECK(!volume.IsMounted());
}

void TestEndToEndVfsPersistenceClock() noexcept
{
    static std::array<std::uint8_t, 4096U * 32U> flashImg{};
    static std::array<std::uint8_t, 512U * 1024U> sdImg{};
    flashImg.fill(0xFFU);
    sdImg.fill(0U);

    MemoryNorFlashPort norPort{flashImg};
    norPort.ResetErased();
    Esp32S3FlashBlockDevice flashDev{&norPort};
    CHECK(flashDev.initialize().is_ok());

    VirtualSdhcSpiPort spiPort{sdImg, 0xBEEF2026U};
    Esp32S3Spi2BusArbiter arbiter{spiPort};
    CHECK(arbiter.InitializeBus().is_ok());
    const auto slots = arbiter.RegisterDefaultDevices();
    CHECK(slots.has_value());
    Esp32S3SdSpiDevice sdDev{arbiter, slots.value().storageSlot, SdSpiDriverConfig{},
                             ReadCardDetectFromPort, &spiPort};
    CHECK(sdDev.initialize().is_ok());
    CHECK(Fat32FileSystem::FormatVolume(sdDev, "GBXDATA", 1U).is_ok());

    LittleFsVolume flashFs{};
    Fat32FileSystem sdFs{};
    CHECK(flashFs.Format(flashDev).is_ok() && sdFs.Mount(sdDev).is_ok());

    MountTable mountTable{};
    CHECK(mountTable.Mount("/flash", &flashFs, MountOptions{GBX_MOUNT_FLAG_NONE}).has_value());
    CHECK(mountTable.Mount("/sd", &sdFs, MountOptions{GBX_MOUNT_FLAG_NONE}).has_value());
    CheckExclusiveTemps(mountTable, "/sd/.tmp_1", "/sd/test.bin");
    CheckExclusiveTemps(mountTable, "/flash/.tmp_1", "/flash/test.bin");
    VfsRouter vfs{mountTable};
    VfsFileAdapter fileAdapter{vfs, MakeSystemVfsCaller()};
    StoragePersistenceCoordinator storage{fileAdapter};
    CHECK(storage.InitializeFlashTier().is_ok() && storage.MountSdCard(false).is_ok());
    CheckCapacity(vfs, "/flash", flashImg.size() - 2U * LittleFsVolume::kBlockSizeBytes);
    CheckCapacity(vfs, "/sd", sdFs.StatFs().value().totalBytes);

    MockRtcPort rtcPort{};
    Esp32S3RtcClock hwRtc{&rtcPort};
    RtcBridgeAdapter rtcBridge{hwRtc};
    const std::int64_t tBase = 1766736000LL;
    SeedSettingsClockState(storage, norPort, rtcPort, rtcBridge, tBase);
    VerifyRebootPersistence(flashDev, sdDev, rtcPort, rtcBridge, tBase);
}

} // namespace

int main()
{
    CheckFlashSafety();
    TestPoolUsage();
    TestSpi2BusArbiter();
    TestSdSpiFat32LfnEject();
    TestLittleFsPowerLossWearLeveling();
    TestEndToEndVfsPersistenceClock();

    if (g_failures != 0)
    {
        std::printf("TestStage1StorageClock: FAILED (%d failure(s))\n", g_failures);
        return 1;
    }
    (void)std::puts("TestStage1StorageClock: PASS");
    return 0;
}
