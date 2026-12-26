/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestPlatformCoreServices.cpp
 *
 * Unit tests for core platform daemons (storage, settings, notifications, power).
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string_view>

#include "gbx/Api/Ipc/Channel.hpp"
#include "gbx/Api/Ipc/PulseReceiver.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Storage/AdvisoryFileLock.hpp"
#include "gbx/Api/Storage/AtomicFileCommitter.hpp"
#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/FileSystemWatcher.hpp"
#include "gbx/Api/System/DynamicLibrary.hpp"
#include "gbx/Api/System/Event.hpp"
#include "gbx/Api/System/EventPair.hpp"
#include "gbx/Api/System/Semaphore.hpp"
#include "gbx/Api/System/Timer.hpp"
#include "gbx/Environment/InitSupervisor/InitSupervisorLoop.hpp"
#include "gbx/Environment/NotificationCenterService/NotificationRouter.hpp"
#include "gbx/Environment/PackageRegistryService/PackageRegistryIndex.hpp"
#include "gbx/Environment/PowerProfileService/PowerProfileManager.hpp"
#include "gbx/Foundation/Status.hpp"

namespace
{

using gbx::foundation::StatusCode;
namespace init_sup = gbx::environment::init_supervisor;
namespace notif = gbx::environment::notification_center_service;
namespace pkg = gbx::environment::package_registry_service;
namespace pwr = gbx::environment::power_profile_service;

int g_failures = 0;

void Check(bool cond, const char* expr, int line) noexcept
{
    if (!cond)
    {
        std::printf("FAIL TestPlatformCoreServices:%d: %s\n", line, expr);
        g_failures += 1;
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

init_sup::ServiceUnitDescriptor MakeUnit(std::string_view name, init_sup::UnitCriticality crit,
                                         bool autoStart = true) noexcept
{
    init_sup::ServiceUnitDescriptor desc{};
    CHECK(desc.name.assign(name));
    desc.criticality = crit;
    desc.autoStart = autoStart;
    return desc;
}

notif::NotificationItem MakeAlert(std::string_view appId, std::string_view key,
                                  std::string_view title, std::string_view body,
                                  notif::AlertPriority prio, std::uint64_t tsMs,
                                  bool hideLocked = false, bool cue = true) noexcept
{
    notif::NotificationItem item{};
    CHECK(item.appId.assign(appId));
    CHECK(item.collapseKey.assign(key));
    CHECK(item.title.assign(title));
    CHECK(item.body.assign(body));
    item.priority = prio;
    item.createdAtMs = tsMs;
    item.hidePreviewWhenLocked = hideLocked;
    item.requestAudibleCue = cue;
    return item;
}

pkg::PackageIndexRecord MakePkg(std::string_view appId, std::string_view title,
                                std::string_view path, std::uint64_t caps,
                                std::uint32_t quotaBytes = 512U * 1024U) noexcept
{
    pkg::PackageIndexRecord rec{};
    CHECK(rec.appId.assign(appId));
    CHECK(rec.displayTitle.assign(title));
    CHECK(rec.binaryPath.assign(path));
    rec.capabilityMask = caps;
    rec.psramQuotaBytes = quotaBytes;
    rec.signatureTrusted = true;
    return rec;
}

void TestUnattachedRuntimeContracts() noexcept
{
    namespace sys = gbx::api::system;
    namespace ipc = gbx::api::ipc;
    namespace sto = gbx::api::storage;

    // System runtime gates
    CHECK(sys::Event::create().error().code() == StatusCode::NotSupported);
    sys::Event emptyEvent{};
    CHECK(emptyEvent.signal().code() == StatusCode::InvalidHandle);
    CHECK(emptyEvent.wait().code() == StatusCode::InvalidHandle);
    CHECK(sys::EventPair::create().error().code() == StatusCode::NotSupported);
    CHECK(sys::Semaphore::create(2U, 1U).error().code() == StatusCode::InvalidArgument);
    CHECK(sys::Semaphore::create(1U, 4U).error().code() == StatusCode::NotSupported);
    sys::Timer emptyTimer{};
    CHECK(sys::Timer::create().error().code() == StatusCode::NotSupported);
    CHECK(emptyTimer.cancel().code() == StatusCode::InvalidHandle);
    CHECK(sys::DynamicLibrary::load("").error().code() == StatusCode::InvalidArgument);
    CHECK(sys::DynamicLibrary::load("libgfx.gbdl").error().code() == StatusCode::NotSupported);

    // IPC runtime gates
    ipc::ChannelOptions badOpts{};
    badOpts.set_max_queued_messages(0U);
    CHECK(ipc::Channel::create_pair(badOpts).error().code() == StatusCode::InvalidArgument);
    CHECK(ipc::Channel::create_pair().error().code() == StatusCode::NotSupported);
    ipc::Channel emptyCh{};
    CHECK(emptyCh.send(ipc::MessageHeader{}).code() == StatusCode::InvalidHandle);
    CHECK(emptyCh.query_stats().error().code() == StatusCode::InvalidHandle);
    CHECK(ipc::PulseReceiver::create(0U).error().code() == StatusCode::InvalidArgument);
    CHECK(ipc::PulseReceiver::create().error().code() == StatusCode::NotSupported);
    CHECK(ipc::ServiceDirectory::connect().error().code() == StatusCode::NotSupported);
    ipc::ServiceDirectory emptyDir{};
    CHECK(emptyDir.lookup_service("gbx.power").error().code() == StatusCode::InvalidHandle);

    // Storage runtime gates
    sto::Path emptyPath{};
    const auto validPath = sto::Path::parse_normalized("/flash/config/test.bin");
    CHECK(validPath.has_value());
    CHECK(sto::File::open(emptyPath).error().code() == StatusCode::InvalidArgument);
    CHECK(sto::File::open(validPath.value()).error().code() == StatusCode::NotSupported);
    sto::File emptyFile{};
    std::array<std::uint8_t, 8U> buf{};
    CHECK(emptyFile.read(buf).error().code() == StatusCode::InvalidHandle);
    CHECK(emptyFile.sync_all().code() == StatusCode::InvalidHandle);
    CHECK(sto::Directory::open(validPath.value()).error().code() == StatusCode::NotSupported);
    CHECK(sto::Directory::remove_file(emptyPath).code() == StatusCode::InvalidArgument);
    CHECK(
        sto::ScopedFileLock::try_acquire(sys::BorrowedHandle::invalid(), sto::LockMode::SharedRead)
            .error()
            .code() == StatusCode::InvalidHandle);
    CHECK(sto::AtomicFileCommitter::begin(validPath.value()).error().code() ==
          StatusCode::NotSupported);
    CHECK(sto::FileSystemWatcher::create().error().code() == StatusCode::NotSupported);
}

void TestInitSupervisorLoop() noexcept
{
    init_sup::BackoffScheduleConfig cfg{};
    cfg.initialBackoffMs = 100ULL;
    cfg.maxBackoffMs = 500ULL;
    cfg.healthyResetMs = 5000ULL;
    cfg.maxConsecutiveRestarts = 2U;
    CHECK(cfg.Validate().is_ok());
    CHECK(cfg.ComputeDelayMs(0U) == 100ULL);
    CHECK(cfg.ComputeDelayMs(1U) == 200ULL);
    CHECK(cfg.ComputeDelayMs(2U) == 400ULL);
    CHECK(cfg.ComputeDelayMs(3U) == 500ULL);

    init_sup::InitSupervisorLoop sup{cfg};
    CHECK(sup.RegisterUnit(MakeUnit("power", init_sup::UnitCriticality::Essential)).is_ok());
    CHECK(sup.RegisterUnit(MakeUnit("notify", init_sup::UnitCriticality::Restartable)).is_ok());
    CHECK(sup.RegisterUnit(MakeUnit("pkg", init_sup::UnitCriticality::Restartable)).is_ok());
    CHECK(sup.RegisterUnit(MakeUnit("cli", init_sup::UnitCriticality::OnDemand, false)).is_ok());
    CHECK(sup.RegisterUnit(MakeUnit("power", init_sup::UnitCriticality::Essential)).code() ==
          StatusCode::AlreadyExists);
    CHECK(sup.AddDependency("notify", "power").is_ok());
    CHECK(sup.AddDependency("pkg", "notify").is_ok());

    std::array<std::uint16_t, 4U> order{};
    const auto plan = sup.PlanBootOrder(order);
    CHECK(plan.has_value() && plan.value() == 4U);
    CHECK(sup.UnitAt(order[0])->descriptor.name == "power");
    CHECK(sup.UnitAt(order[1])->descriptor.name == "notify");
    CHECK(sup.UnitAt(order[2])->descriptor.name == "pkg");

    // Start order respects DAG dependencies.
    std::array<std::uint16_t, 4U> ready{};
    auto due = sup.PollDueStarts(1000ULL, ready);
    CHECK(due.has_value() && due.value() == 1U);
    CHECK(sup.UnitAt(ready[0])->descriptor.name == "power");
    CHECK(sup.MarkRunning("power", 1010ULL).is_ok());

    due = sup.PollDueStarts(1020ULL, ready);
    CHECK(due.has_value() && due.value() == 1U);
    CHECK(sup.UnitAt(ready[0])->descriptor.name == "notify");
    CHECK(sup.MarkRunning("notify", 1030ULL).is_ok());

    // Exponential backoff then quarantine after crash loop.
    CHECK(sup.RecordExit("notify", 1, 1100ULL).is_ok());
    CHECK(sup.FindUnit("notify")->state == init_sup::SupervisedState::Backoff);
    CHECK(sup.FindUnit("notify")->nextRestartAtMs == 1200ULL);
    due = sup.PollDueStarts(1199ULL, ready);
    CHECK(due.has_value() && due.value() == 0U);
    due = sup.PollDueStarts(1200ULL, ready);
    CHECK(due.has_value() && due.value() == 1U);
    CHECK(sup.RecordExit("notify", 1, 1250ULL).is_ok());
    CHECK(sup.FindUnit("notify")->nextRestartAtMs == 1450ULL);
    CHECK(sup.RecordExit("notify", 1, 1500ULL).code() == StatusCode::WatchdogExpired);
    CHECK(sup.FindUnit("notify")->state == init_sup::SupervisedState::Quarantined);
    CHECK(sup.Counters().quarantinedUnits == 1U);
    CHECK(sup.ClearQuarantine("notify").is_ok());
    CHECK(sup.FindUnit("notify")->state == init_sup::SupervisedState::Pending);

    // Essential failure quarantines immediately; OnDemand clean exit stops cleanly.
    CHECK(sup.RecordExit("power", 9, 1600ULL).code() == StatusCode::ProcessFaulted);
    CHECK(sup.FindUnit("power")->state == init_sup::SupervisedState::Quarantined);
    CHECK(sup.RecordExit("cli", 0, 1650ULL).is_ok());
    CHECK(sup.FindUnit("cli")->state == init_sup::SupervisedState::Stopped);

    // Cycle detection rejects deadlock DAG.
    init_sup::InitSupervisorLoop cyclic{};
    CHECK(cyclic.RegisterUnit(MakeUnit("a", init_sup::UnitCriticality::Restartable)).is_ok());
    CHECK(cyclic.RegisterUnit(MakeUnit("b", init_sup::UnitCriticality::Restartable)).is_ok());
    CHECK(cyclic.AddDependency("a", "b").is_ok());
    CHECK(cyclic.AddDependency("b", "a").is_ok());
    std::array<std::uint16_t, 2U> cycOut{};
    CHECK(cyclic.PlanBootOrder(cycOut).error().code() == StatusCode::DeadlockDetected);
}

void TestNotificationRouter() noexcept
{
    notif::NotificationRouter router{};
    router.SetProfileMuted(true);
    router.SetQuietMode(true);
    router.SetScreenLocked(true);

    const auto nLow = router.Enqueue(MakeAlert("gbx.rss", "feed", "RSS", "3 new articles",
                                               notif::AlertPriority::SilentBadge, 100ULL));
    CHECK(nLow.has_value() && !nLow.value().showBanner && !nLow.value().playCue);

    const auto nDm =
        router.Enqueue(MakeAlert("gbx.tg", "chat1", "Alex", "Secret OTP 4242",
                                 notif::AlertPriority::PriorityDirect, 200ULL, true, true));
    CHECK(nDm.has_value() && !nDm.value().playCue && !nDm.value().showBanner);
    CHECK(nDm.value().redactedForLockScreen);
    CHECK(nDm.value().visibleText == notif::NotificationRouter::kLockedRedactedText);

    // Coalescing updates same slot without growing pending count.
    const auto nDm2 =
        router.Enqueue(MakeAlert("gbx.tg", "chat1", "Alex", "New ping",
                                 notif::AlertPriority::PriorityDirect, 250ULL, true, true));
    CHECK(nDm2.has_value() && nDm2.value().coalesced && nDm2.value().id == nDm.value().id);
    CHECK(router.PendingCount() == 2U);

    // Critical bypasses mute, quiet mode, and lock-screen redaction.
    const auto nCrit =
        router.Enqueue(MakeAlert("gbx.power", "bat", "Battery 5%", "Plug charger",
                                 notif::AlertPriority::CriticalSystem, 300ULL, true, true));
    CHECK(nCrit.has_value() && nCrit.value().showBanner && nCrit.value().playCue);
    CHECK(!nCrit.value().redactedForLockScreen);

    CHECK(router.UnreadCountForApp("gbx.tg") == 2U);
    CHECK(router.TotalUnreadCount() == 4U);
    CHECK(router.HasAnyPriorityUnread());

    // Priority dequeue returns Critical first, then PriorityDirect, then SilentBadge.
    const auto p1 = router.PopHighestPriority();
    const auto p2 = router.PopHighestPriority();
    const auto p3 = router.PopHighestPriority();
    CHECK(p1.has_value() && p1.value().priority == notif::AlertPriority::CriticalSystem);
    CHECK(p2.has_value() && p2.value().priority == notif::AlertPriority::PriorityDirect);
    CHECK(p3.has_value() && p3.value().priority == notif::AlertPriority::SilentBadge);
    CHECK(router.PopHighestPriority().error().code() == StatusCode::QueueEmpty);

    CHECK(router.SetUnreadCount("gbx.tg", 0U).is_ok());
    CHECK(!router.HasAnyPriorityUnread());
}

void TestPackageRegistryIndex() noexcept
{
    pkg::PackageRegistryIndex index{};
    constexpr std::uint64_t kCapNet = 1ULL << 0U;
    constexpr std::uint64_t kCapMesh = 1ULL << 1U;
    constexpr std::uint64_t kCapDisplay = 1ULL << 2U;

    const std::array<std::uint8_t, 5U> fakeImg{0x7FU, 'E', 'L', 'F', 1U};
    auto tg = MakePkg("gbx.tg", "Telegram", "/sd/apps/tg/app.gbx", kCapNet | kCapDisplay);
    tg.imageCrc32 = pkg::PackageRegistryIndex::ComputeImageCrc32(fakeImg);
    auto mesh = MakePkg("gbx.mesh", "Mesh", "/sd/apps/mesh/app.gbx", kCapMesh | kCapDisplay);
    mesh.pinnedFlashXip = true;

    CHECK(index.RegisterPackage(tg).is_ok());
    CHECK(index.RegisterPackage(mesh).is_ok());
    CHECK(index.RegisterPackage(tg).code() == StatusCode::AlreadyExists);
    CHECK(index.Count() == 2U);
    CHECK(index.HasCapability("gbx.tg", kCapNet));
    CHECK(!index.HasCapability("gbx.tg", kCapMesh));

    std::array<gbx::foundation::StaticString<31U>, 4U> found{};
    CHECK(index.FindByCapability(kCapDisplay, found) == 2U);
    CHECK(index.FindByCapability(kCapMesh, found) == 1U);
    CHECK(found[0] == "gbx.mesh");

    // Atomic CheckpointEnvelope save/restore round-trip.
    std::array<std::uint8_t, 1024U> envBuf{};
    std::array<std::uint8_t, 1024U> scratch{};
    const auto saved = index.SaveCheckpoint(envBuf, scratch);
    CHECK(saved.has_value());

    pkg::PackageRegistryIndex restored{};
    CHECK(restored.RestoreCheckpoint(std::span{envBuf.data(), saved.value()}).is_ok());
    CHECK(restored.Count() == 2U);
    CHECK(restored.Generation() == index.Generation());
    CHECK(restored.FindPackage("gbx.tg")->imageCrc32 == tg.imageCrc32);
    CHECK(restored.FindPackage("gbx.mesh")->pinnedFlashXip);

    // Corrupt envelope must NOT clobber live state.
    auto badEnv = envBuf;
    badEnv[saved.value() - 1U] ^= 0xFFU;
    CHECK(restored.RestoreCheckpoint(std::span{badEnv.data(), saved.value()}).code() ==
          StatusCode::ChecksumMismatch);
    CHECK(restored.Count() == 2U);
    CHECK(restored.HasCapability("gbx.tg", kCapNet));

    // Wrong schema version fails without mutating live registry.
    auto badVer = envBuf;
    badVer[4] ^= 1U;
    CHECK(!restored.RestoreCheckpoint(std::span{badVer.data(), saved.value()}).is_ok());
    CHECK(restored.Count() == 2U);

    CHECK(index.RemovePackage("gbx.tg").is_ok());
    CHECK(index.Count() == 1U);
}

void TestPowerProfileManager() noexcept
{
    pwr::PowerProfileManager mgr{};
    CHECK(mgr.ActiveProfile() == pwr::PowerProfileKind::Normal);
    CHECK(mgr.CanTransmitRf() && mgr.CanEnableWifi() && mgr.CanEnableLoRa());
    CHECK(mgr.AllowsAudibleAlerts());
    CHECK(mgr.RequestRfEnable(true, true).is_ok());

    CHECK(mgr.SwitchProfile(pwr::PowerProfileKind::Silent, 100ULL).has_value());
    CHECK(!mgr.AllowsAudibleAlerts() && mgr.CanEnableWifi());

    CHECK(mgr.SwitchProfile(pwr::PowerProfileKind::Meeting, 200ULL).has_value());
    CHECK(!mgr.AllowsAudibleAlerts() && !mgr.CanEnableWifi() && mgr.CanEnableLoRa());

    CHECK(mgr.SwitchProfile(pwr::PowerProfileKind::FieldMesh, 300ULL).has_value());
    CHECK(mgr.CanEnableLoRa() && !mgr.CanEnableWifi() && mgr.AllowsAudibleAlerts());
    CHECK(mgr.ActivePolicy().brightnessPermille == 900U);

    // Airplane RF-silence enforcement + critical battery must NOT override Airplane.
    CHECK(mgr.SwitchProfile(pwr::PowerProfileKind::Airplane, 400ULL).has_value());
    CHECK(!mgr.CanTransmitRf() && !mgr.CanEnableWifi() && !mgr.CanEnableLoRa());
    CHECK(mgr.RequestRfEnable(true, false).code() == StatusCode::AccessDenied);
    CHECK(mgr.RequestRfEnable(false, true).code() == StatusCode::AccessDenied);
    CHECK(mgr.ApplyCriticalBatteryPolicy(true, 450ULL).has_value());
    CHECK(mgr.ActiveProfile() == pwr::PowerProfileKind::Airplane);

    // Timed override automatically reverts on Tick.
    CHECK(mgr.SwitchProfile(pwr::PowerProfileKind::Normal, 500ULL).has_value());
    CHECK(mgr.ActivateTimedOverride(pwr::PowerProfileKind::Meeting, 1000ULL, 510ULL).has_value());
    CHECK(mgr.IsTimedOverrideActive() && mgr.ActiveProfile() == pwr::PowerProfileKind::Meeting);
    const auto notYet = mgr.Tick(1509ULL);
    CHECK(notYet.has_value() && !notYet.value());
    const auto reverted = mgr.Tick(1510ULL);
    CHECK(reverted.has_value() && reverted.value());
    CHECK(!mgr.IsTimedOverrideActive() && mgr.ActiveProfile() == pwr::PowerProfileKind::Normal);
    CHECK(mgr.LastEvent().revertedFromOverride);

    // Critical battery transitions Normal -> BatterySaver.
    CHECK(mgr.ApplyCriticalBatteryPolicy(true, 2000ULL).has_value());
    CHECK(mgr.ActiveProfile() == pwr::PowerProfileKind::BatterySaver);
    CHECK(mgr.ActivePolicy().cpuMaxMhz == 80U);
    CHECK(pwr::PowerProfileManager::ToCommunicationProfile(pwr::PowerProfileKind::BatterySaver) ==
          gbx::api::power::CommunicationProfile::Eco);
}

} // namespace

int main()
{
    TestUnattachedRuntimeContracts();
    TestInitSupervisorLoop();
    TestNotificationRouter();
    TestPackageRegistryIndex();
    TestPowerProfileManager();
    if (g_failures != 0)
    {
        std::printf("TestPlatformCoreServices FAILED (%d failure(s))\n", g_failures);
        return 1;
    }
    std::printf("TestPlatformCoreServices PASSED\n");
    return 0;
}
