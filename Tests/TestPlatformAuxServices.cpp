/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestPlatformAuxServices.cpp
 *
 * Unit tests for auxiliary platform daemons (clock, audio, haptics, sensors).
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <span>

#include "gbx/Environment/AudioMixerService/AudioMixerEngine.hpp"
#include "gbx/Environment/NavigationService/NavigationBroker.hpp"
#include "gbx/Environment/SettingsBrokerService/SettingsStore.hpp"
#include "gbx/Environment/StorageMountService/StorageMountBroker.hpp"
#include "gbx/Foundation/Status.hpp"

namespace
{

using gbx::environment::audio_mixer_service::AudioMixerEngine;
using gbx::environment::audio_mixer_service::StreamRole;
using gbx::environment::navigation_service::FixFreshness;
using gbx::environment::navigation_service::GeoPointE7;
using gbx::environment::navigation_service::GnssFixSample;
using gbx::environment::navigation_service::NavigationBroker;
using gbx::environment::navigation_service::NavigationConfig;
using gbx::environment::navigation_service::PrivacyPrecision;
using gbx::environment::settings_broker_service::SettingsScope;
using gbx::environment::settings_broker_service::SettingsStore;
using gbx::environment::storage_mount_service::MountState;
using gbx::environment::storage_mount_service::SpaceAlertLevel;
using gbx::environment::storage_mount_service::StorageMountBroker;
using gbx::environment::storage_mount_service::StorageMountConfig;
using gbx::foundation::StatusCode;

int g_failures = 0;

void Check(bool condition, const char* expr, int line) noexcept
{
    if (!condition)
    {
        std::printf("FAIL line %d: %s\n", line, expr);
        g_failures += 1;
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

bool Near(double actual, double expected, double tolerance) noexcept
{
    return std::fabs(actual - expected) <= tolerance;
}

void TestSettingsStoreScopesObservers()
{
    SettingsStore store{};
    CHECK(SettingsStore::IsValidKey("radio.lora.region"));
    CHECK(!SettingsStore::IsValidKey(".leading"));
    CHECK(!SettingsStore::IsValidKey("bad..seg"));
    CHECK(SettingsStore::MatchesPrefix("radio.lora", "RADIO.LORA.region"));
    CHECK(!SettingsStore::MatchesPrefix("radio.lora", "radio.lorawan.region"));

    const auto loraObs = store.RegisterObserver(SettingsScope::System, "radio.lora");
    const auto userObs = store.RegisterObserver(SettingsScope::User, "ui");
    CHECK(loraObs.has_value() && userObs.has_value());

    CHECK(store.Set(SettingsScope::System, "radio.lorawan.region", "US").is_ok());
    CHECK(!store.IsObserverDirty(loraObs.value()));
    CHECK(!store.IsObserverDirty(userObs.value()));

    CHECK(store.Set(SettingsScope::System, "radio.lora.region", "EU868").is_ok());
    CHECK(store.Set(SettingsScope::User, "ui.theme", "amber").is_ok());
    CHECK(store.Set(SettingsScope::App, "radio.lora.region", "local").is_ok());

    CHECK(store.IsObserverDirty(loraObs.value()));
    CHECK(store.ConsumeObserverDirty(loraObs.value()));
    CHECK(!store.IsObserverDirty(loraObs.value()));
    CHECK(store.ConsumeObserverDirty(userObs.value()));

    const auto sysVal = store.Get(SettingsScope::System, "RADIO.LORA.REGION");
    const auto appVal = store.Get(SettingsScope::App, "radio.lora.region");
    CHECK(sysVal.has_value() && sysVal.value() == "EU868");
    CHECK(appVal.has_value() && appVal.value() == "local");
    CHECK(store.Count() == 4U);
    CHECK(store.CountInScope(SettingsScope::System) == 2U);

    CHECK(store.Remove(SettingsScope::User, "ui.theme").is_ok());
    CHECK(store.IsObserverDirty(userObs.value()));
    CHECK(store.Remove(SettingsScope::User, "ui.theme").code() == StatusCode::NotFound);
    CHECK(store.UnregisterObserver(loraObs.value()).is_ok());
    CHECK(store.UnregisterObserver(loraObs.value()).code() == StatusCode::NotFound);
}

void TestSettingsStoreCheckpointAtomicity()
{
    SettingsStore source{};
    CHECK(source.Set(SettingsScope::System, "power.profile", "eco").is_ok());
    CHECK(source.Set(SettingsScope::User, "ui.brightness", "75").is_ok());
    const std::uint64_t expectedRev = source.Revision();

    std::array<std::uint8_t, SettingsStore::kMaxCheckpointBytes> envelope{};
    std::array<std::uint8_t, SettingsStore::kMaxSerializedPayloadBytes> scratch{};
    const auto saved = source.SaveCheckpoint(envelope, scratch);
    CHECK(saved.has_value());
    const auto sealedSpan = std::span<std::uint8_t>{envelope}.subspan(0U, saved.value());

    SettingsStore target{};
    CHECK(target.Set(SettingsScope::App, "keep.me", "original").is_ok());
    const auto obs = target.RegisterObserver(SettingsScope::System, "power");
    CHECK(obs.has_value());

    auto corrupted = envelope;
    corrupted[saved.value() - 1U] ^= 0x5AU;
    const auto badSpan = std::span<const std::uint8_t>{corrupted}.subspan(0U, saved.value());
    CHECK(target.RestoreCheckpoint(badSpan).code() == StatusCode::ChecksumMismatch);
    const auto kept = target.Get(SettingsScope::App, "keep.me");
    CHECK(kept.has_value() && kept.value() == "original");
    CHECK(target.Count() == 1U);

    CHECK(target.RestoreCheckpoint(sealedSpan).is_ok());
    CHECK(target.Revision() == expectedRev);
    CHECK(!target.IsDirty());
    CHECK(target.Count() == 2U);
    CHECK(target.IsObserverDirty(obs.value()));
    CHECK(!target.Contains(SettingsScope::App, "keep.me"));
    const auto restored = target.Get(SettingsScope::System, "power.profile");
    CHECK(restored.has_value() && restored.value() == "eco");
}

void TestSettingsStoreCapacity()
{
    SettingsStore store{};
    for (std::size_t i = 0U; i < SettingsStore::kMaxEntries; ++i)
    {
        std::array<char, 16U> keyBuf{};
        const int len = std::snprintf(keyBuf.data(), keyBuf.size(), "k.%zu", i);
        CHECK(len > 0);
        const std::string_view key{keyBuf.data(), static_cast<std::size_t>(len)};
        CHECK(store.Set(SettingsScope::App, key, "v").is_ok());
    }
    CHECK(store.Set(SettingsScope::App, "k.overflow", "v").code() == StatusCode::QuotaExceeded);
    std::array<char, 100U> tooLong{};
    tooLong.fill('x');
    CHECK(store.Set(SettingsScope::App, "k.0", std::string_view{tooLong.data(), tooLong.size()})
              .code() == StatusCode::BufferTooSmall);
    CHECK(store.Set(SettingsScope::System, "bad key!", "v").code() == StatusCode::InvalidArgument);
}

void TestStorageMountLifecycle()
{
    StorageMountConfig cfg{};
    cfg.lowFreeBytesThreshold = 1000ULL;
    cfg.criticalFreeBytesThreshold = 200ULL;
    cfg.maxWriteErrorsBeforeReadOnly = 2U;

    StorageMountBroker broker{cfg};
    CHECK(broker.State() == MountState::Unmounted);
    CHECK(broker.AcquireHandle(false).code() == StatusCode::MediaRemoved);
    CHECK(broker.Mount(0ULL, 0ULL).code() == StatusCode::InvalidArgument);
    CHECK(broker.Mount(5000ULL, 6000ULL).code() == StatusCode::InvalidArgument);

    CHECK(broker.Mount(5000ULL, 2500ULL).is_ok());
    CHECK(broker.State() == MountState::MountedReadWrite);
    CHECK(broker.SpaceAlert() == SpaceAlertLevel::Normal);
    CHECK(broker.Snapshot().generation == 1ULL);
    const std::uint32_t crcBefore = broker.SnapshotChecksum();

    CHECK(broker.UpdateFreeSpace(800ULL).is_ok());
    CHECK(broker.SpaceAlert() == SpaceAlertLevel::Low);
    CHECK(broker.SnapshotChecksum() != crcBefore);
    CHECK(broker.UpdateFreeSpace(150ULL).is_ok());
    CHECK(broker.SpaceAlert() == SpaceAlertLevel::Critical);

    CHECK(broker.AcquireHandle(true).is_ok());
    CHECK(broker.AcquireHandle(false).is_ok());
    CHECK(!broker.CanSafelyEject());
    CHECK(broker.BeginSafeEject().is_ok());
    CHECK(broker.AcquireHandle(false).code() == StatusCode::Busy);
    CHECK(broker.CompleteSafeEject().code() == StatusCode::Busy);
    CHECK(broker.ReleaseHandle(true).is_ok());
    CHECK(broker.CompleteSafeEject().code() == StatusCode::Busy);
    CHECK(broker.ReleaseHandle(false).is_ok());
    CHECK(broker.CanSafelyEject());
    CHECK(broker.CompleteSafeEject().is_ok());
    CHECK(broker.State() == MountState::Ejected);
    CHECK(broker.Snapshot().generation == 2ULL);
}

void TestStorageReadOnlyFallback()
{
    StorageMountConfig cfg{};
    cfg.maxWriteErrorsBeforeReadOnly = 2U;
    StorageMountBroker broker{cfg};
    CHECK(broker.Mount(100ULL * 1024ULL * 1024ULL, 50ULL * 1024ULL * 1024ULL).is_ok());

    const auto err1 = broker.RecordWriteError();
    CHECK(err1.has_value() && !err1.value());
    CHECK(broker.CanWrite());

    const auto err2 = broker.RecordWriteError();
    CHECK(err2.has_value() && err2.value());
    CHECK(broker.State() == MountState::MountedReadOnly);
    CHECK(!broker.CanWrite());
    CHECK(broker.AcquireHandle(true).code() == StatusCode::ReadOnlyFileSystem);
    CHECK(broker.AcquireHandle(false).is_ok());

    CHECK(broker.BeginSafeEject().is_ok());
    CHECK(broker.CancelEject().is_ok());
    CHECK(broker.State() == MountState::MountedReadOnly);

    CHECK(broker.ForceSurpriseRemoval().is_ok());
    CHECK(broker.State() == MountState::Unmounted);
    CHECK(broker.Snapshot().openHandles == 0U);
    CHECK(broker.ReportHardwareFault().is_ok());
    CHECK(broker.State() == MountState::Faulted);
}

void TestAudioMixerMixing()
{
    CHECK(AudioMixerEngine::DbToPermille(0) == 1000U);
    CHECK(AudioMixerEngine::DbToPermille(-6) == 501U);
    CHECK(AudioMixerEngine::DbToPermille(-20) == 100U);
    CHECK(AudioMixerEngine::DbToPermille(-40) == 10U);
    CHECK(AudioMixerEngine::DbToPermille(-60) == 0U);
    CHECK(AudioMixerEngine::DbToPermille(6) == 1995U);
    CHECK(AudioMixerEngine::SaturateS16(40000) == 32767);
    CHECK(AudioMixerEngine::SaturateS16(-40000) == -32768);

    AudioMixerEngine mixer{};
    CHECK(mixer.ConfigureStream(0U, StreamRole::Media, 1000U).is_ok());
    CHECK(mixer.ConfigureStream(1U, StreamRole::Voice, 1000U).is_ok());
    CHECK(mixer.ConfigureStream(2U, StreamRole::UiEffect, 1000U).is_ok());
    CHECK(mixer.ConfigureStream(3U, StreamRole::Alert, 1000U).is_ok());
    CHECK(mixer.ConfigureStream(4U, StreamRole::Media, 1000U).code() ==
          StatusCode::InvalidArgument);
    CHECK(mixer.SetStreamActive(0U, true).is_ok());
    CHECK(mixer.SetStreamActive(1U, true).is_ok());
    CHECK(mixer.SetAlertDuckPermille(250U).is_ok());

    const std::array<std::int16_t, 2U> media = {20000, -25000};
    const std::array<std::int16_t, 2U> voice = {20000, -20000};
    const std::array<std::int16_t, 2U> ui = {1000, 1000};
    const std::array<std::int16_t, 2U> alert = {4000, -4000};
    const std::array<std::span<const std::int16_t>, AudioMixerEngine::kStreamCount> inputs = {
        media, voice, ui, alert};
    std::array<std::int16_t, 2U> out{};

    const auto mixed = mixer.MixFrames(inputs, out);
    CHECK(mixed.has_value() && mixed.value() == 2U);
    CHECK(out[0] == 32767 && out[1] == -32768);
    CHECK(mixer.ClippedSampleCount() == 2ULL);

    CHECK(mixer.SetStreamActive(3U, true).is_ok());
    CHECK(mixer.IsDuckingActive());
    CHECK(mixer.EffectiveStreamGainPermille(0U) == 250U);
    CHECK(mixer.EffectiveStreamGainPermille(3U) == 1000U);
    CHECK(mixer.MixFrames(inputs, out).has_value());
    CHECK(out[0] == 14000);

    CHECK(mixer.SetMasterGainDb(-6).is_ok());
    CHECK(mixer.MasterGainPermille() == 501U);
    mixer.SetMasterMuted(true);
    CHECK(mixer.EffectiveStreamGainPermille(3U) == 0U);
    CHECK(mixer.MixFrames(inputs, out).has_value());
    CHECK(out[0] == 0 && out[1] == 0);
}

void TestNavigationBrokerFreshnessGeoPrivacy()
{
    NavigationConfig cfg{};
    cfg.staleThresholdMs = 5000ULL;
    cfg.expiredThresholdMs = 30000ULL;
    NavigationBroker broker{cfg};

    CHECK(broker.EvaluateFreshness(1000ULL) == FixFreshness::NoFix);
    CHECK(broker.PrepareMeshBroadcastPosition(1000ULL, PrivacyPrecision::Exact).error().code() ==
          StatusCode::NotFound);

    GnssFixSample badFix{};
    badFix.valid = true;
    badFix.position.latE7 = 950000000;
    CHECK(broker.UpdateFix(badFix).code() == StatusCode::InvalidArgument);

    GnssFixSample fix{};
    fix.valid = true;
    fix.fixTimestampMs = 10000ULL;
    fix.hdopHundredths = 110U;
    fix.satellitesUsed = 8U;
    fix.position = GeoPointE7{515073510, -1277580, 35000, true};
    CHECK(broker.UpdateFix(fix).is_ok());

    GnssFixSample olderFix = fix;
    olderFix.fixTimestampMs = 9000ULL;
    CHECK(broker.UpdateFix(olderFix).code() == StatusCode::InvalidArgument);

    CHECK(broker.EvaluateFreshness(12000ULL) == FixFreshness::Fresh);
    CHECK(broker.EvaluateFreshness(15000ULL) == FixFreshness::Stale);
    CHECK(broker.EvaluateFreshness(40000ULL) == FixFreshness::Expired);
    CHECK(broker.PrepareMeshBroadcastPosition(40000ULL, PrivacyPrecision::Coarse100m)
              .error()
              .code() == StatusCode::TimedOut);

    const auto coarse = broker.PrepareMeshBroadcastPosition(16000ULL, PrivacyPrecision::Coarse100m);
    CHECK(coarse.has_value());
    CHECK(coarse.value().latE7 == 515070000 && coarse.value().lonE7 == -1280000);
    CHECK(!coarse.value().hasAltitude && coarse.value().altMm == 0);

    const auto reg = broker.PrepareMeshBroadcastPosition(16000ULL, PrivacyPrecision::Regional10km);
    CHECK(reg.has_value() && reg.value().latE7 == 515000000 && reg.value().lonE7 == -1000000);

    const auto exact = broker.PrepareMeshBroadcastPosition(12000ULL, PrivacyPrecision::Exact);
    CHECK(exact.has_value() && exact.value().hasAltitude && exact.value().altMm == 35000);

    const GeoPointE7 london{515073510, -1277580, 0, false};
    const GeoPointE7 paris{488566130, 23522220, 0, false};
    const auto dist = NavigationBroker::HaversineDistanceMeters(london, paris);
    const auto bearing = NavigationBroker::InitialBearingDegrees(london, paris);
    CHECK(dist.has_value() && Near(dist.value(), 343556.0, 1500.0));
    CHECK(bearing.has_value() && Near(bearing.value(), 148.0, 2.0));
    CHECK(NavigationBroker::InitialBearingDegrees(london, london).value() == 0.0);

    const GeoPointE7 north{10000000, 0, 0, false};
    const GeoPointE7 origin{0, 0, 0, false};
    CHECK(Near(NavigationBroker::InitialBearingDegrees(origin, north).value(), 0.0, 0.01));
    CHECK(Near(NavigationBroker::HaversineDistanceMeters(origin, north).value(), 111195.0, 500.0));
}

} // namespace

int main()
{
    TestSettingsStoreScopesObservers();
    TestSettingsStoreCheckpointAtomicity();
    TestSettingsStoreCapacity();
    TestStorageMountLifecycle();
    TestStorageReadOnlyFallback();
    TestAudioMixerMixing();
    TestNavigationBrokerFreshnessGeoPrivacy();

    if (g_failures != 0)
    {
        std::printf("TestPlatformAuxServices: FAILED (%d assertion(s))\n", g_failures);
        return 1;
    }
    std::puts("TestPlatformAuxServices: PASS");
    return 0;
}
