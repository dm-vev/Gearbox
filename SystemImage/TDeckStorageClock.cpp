/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckStorageClock.cpp
 *
 * Internal-DRAM storage mount orchestrator: SPI2 bus arbiter, `/flash`
 * LittleFS mount with Core 1 peer parking, pending panic harvest, non-fatal
 * `/sd` FAT32 mount, persistent settings load, and wall-clock restoration.
 */

#include "TDeckStorageClock.hpp"
#include "TDeckRuntimeAssembly.hpp"

#include <new>

#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/Core/SecurityIdentity.h"

namespace gbx::system_image
{
namespace
{

namespace vfs_ns = gbx::kernel::virtual_file_system;

namespace ds = apps::desktop_shell;

ds::LiveUsage ReadVolume(TDeckStorageClock& storage, std::string_view path) noexcept
{
    const auto fs = storage.Vfs().StatFs(path, VfsStorageFileAdapter::SystemCaller());
    if (!fs || fs->freeBytes > fs->totalBytes)
    {
        return {};
    }
    return {fs->totalBytes - fs->freeBytes, fs->totalBytes};
}

ds::LiveBootStatus ReadBoot(bootloader::BootMetadataStore& store) noexcept
{
    using namespace bootloader;
    ds::LiveBootStatus result{};
    BootOtaMetadata ota{};
    if (store.LoadOta(ota) &&
        (ota.active_slot == BootSlotId::SlotA || ota.active_slot == BootSlotId::SlotB))
    {
        const auto& slot = ota.slots[static_cast<unsigned>(ota.active_slot)];
        result.slot = ota.active_slot == BootSlotId::SlotA ? 'A' : 'B';
        result.rollbacks = slot.rollback_counter;
        result.confirmed = slot.health_state == BootSlotHealthState::ConfirmedHealthy;
        result.pending = slot.health_state == BootSlotHealthState::PendingVerify;
    }
    BootControlBlock bcb{};
    if (store.LoadControlBlock(bcb))
    {
        if (bcb.lock_state == BootloaderLockState::ProductionLockdown)
        {
            result.lockState = "Locked";
        }
        else if (bcb.lock_state == BootloaderLockState::DevUnlocked)
        {
            result.lockState = "Unlocked (dev)";
        }
    }
    return result;
}
} // namespace

void TDeckRuntimeAssembly::ReadStorageTelemetry(ds::LiveTelemetry& sample) noexcept
{
    auto& storage = *m_storageClock;
    sample.flash = storage.IsFlashMounted() ? ReadVolume(storage, "/flash") : ds::LiveUsage{};
    sample.sd = storage.IsSdMounted() ? ReadVolume(storage, "/sd") : ds::LiveUsage{};
    if (sample.boot.slot && !sample.boot.pending && !sample.boot.lockState.empty())
    {
        return;
    }
    if (m_bootStore)
    {
        sample.boot = ReadBoot(*m_bootStore);
        return;
    }
#if defined(__XTENSA__)
    // The runner initialized the ROM flash controller before mounting /flash.
    // BootMeta is outside LittleFS. Keep the flash reader and buffers on the DRAM stack.
    const hardware::realizations::ScopedFlashPeerCorePark guard(
        storage.FlashDevice().CoreParkHooks());
    if (guard.ParkStatus().is_ok())
    {
        bootloader::esp32s3::FlashStorage raw(true);
        bootloader::BootMetadataStore store(raw);
        sample.boot = ReadBoot(store);
    }
#endif
}

TDeckStorageClock::TDeckStorageClock(bootloader::esp32s3::FlashStorage& rawFlash,
                                     TDeckStorageMetadata& metadata) noexcept
    : m_arbiter(m_spiPort)
    , m_romFlashPort(rawFlash)
    , m_flashDevice(&m_romFlashPort)
    , m_rtcAdapter(m_rtcClock)
    , m_metadata(metadata)
    , m_vfs(m_metadata.mounts)
    , m_vfsAdapter(m_vfs)
    , m_storage(m_vfsAdapter)
{
}

TDeckStorageClock::~TDeckStorageClock() noexcept
{
    if (m_sdSpiDevice != nullptr)
    {
        m_sdSpiDevice->~Esp32S3SdSpiDevice();
        m_sdSpiDevice = nullptr;
    }
}

StorageMountReport TDeckStorageClock::MountAll(const StorageClockConfig& config) noexcept
{
    StorageMountReport report{};
    m_flashMounted = false;
    if (config.rtcPortOverride != nullptr)
    {
        m_rtcClock = hardware::realizations::Esp32S3RtcClock{config.rtcPortOverride};
    }
    report.spi2Ready = InitializeSpi2();
    if (!MountFlashVolume(config, report))
    {
        return report;
    }
    m_sdMounted = false;
    if (config.probeSdCard)
    {
        report.sdMounted = MountSdVolume(config);
    }
    if (config.minidumpWriter)
    {
        const auto result = config.minidumpWriter->HarvestPendingKernelPanic();
        report.panicHarvested = result.has_value();
        if (!result.has_value())
            report.panicStatus = result.error();
    }
    report.settingsLoaded = m_metadata.settings.LoadFlashState(m_storage).is_ok();
    if (report.sdMounted)
    {
        (void)m_metadata.settings.LoadContactsFromSd(m_storage);
    }
    report.clockRestored = m_metadata.clock.BootRestore(m_storage, &m_rtcAdapter).is_ok();
    return report;
}

foundation::Status TDeckStorageClock::SyncAllMounted() noexcept
{
    return m_storage.SyncAllMounted();
}

foundation::Status TDeckStorageClock::SyncWakeTimer() noexcept
{
    return m_metadata.clock.SyncWakeTimer(&m_rtcAdapter, m_rtcAdapter);
}

api::system::CivilDateTime TDeckStorageClock::NowLocal() const noexcept
{
    return m_metadata.clock.NowLocal(&m_rtcAdapter);
}

api::system::UtcTimestamp TDeckStorageClock::NowUtc() const noexcept
{
    return m_metadata.clock.NowUtc(&m_rtcAdapter);
}

bool TDeckStorageClock::ShouldDisplayYieldCallback(void* ctx) noexcept
{
    auto* self = static_cast<TDeckStorageClock*>(ctx);
    return (self != nullptr) && self->m_arbiter.ShouldYield();
}

bool TDeckStorageClock::InitializeSpi2() noexcept
{
    if (!m_arbiter.InitializeBus().is_ok())
    {
        return false;
    }
    const auto slots = m_arbiter.RegisterDefaultDevices();
    if (!slots.has_value())
    {
        return false;
    }
    m_spiSlots = slots.value();
    if (m_sdSpiDevice != nullptr)
    {
        m_sdSpiDevice->~Esp32S3SdSpiDevice();
    }
    m_sdSpiDevice = new (m_sdSpiStorage.data())
        hardware::realizations::Esp32S3SdSpiDevice(m_arbiter, m_spiSlots.storageSlot);
    return true;
}

bool TDeckStorageClock::MountFlashVolume(const StorageClockConfig& config,
                                         StorageMountReport& report) noexcept
{
    m_flashParkHooks = config.flashParkHooks;
    if (m_flashParkHooks.parkPeerCore != nullptr)
    {
        m_romFlashPort.RawFlash().SetCoreParkCallbacks(
            {&HookParkRawFlash, &HookResumeRawFlash, this});
    }
    auto* port = (config.flashPortOverride != nullptr) ? config.flashPortOverride : &m_romFlashPort;
    m_flashDevice = hardware::realizations::Esp32S3FlashBlockDevice{port, config.flashParkHooks};
    if (!m_flashDevice.initialize().is_ok())
    {
        return false;
    }
    auto mountSt = m_littleFs.Mount(m_flashDevice);
    if (!mountSt.is_ok())
    {
        if (mountSt != foundation::StatusCode::CheckpointCorrupt ||
            !m_littleFs.FormatIfErased(m_flashDevice).is_ok())
        {
            return false;
        }
        report.flashFormatted = true;
        mountSt = m_littleFs.Mount(m_flashDevice);
        if (!mountSt.is_ok())
        {
            return false;
        }
    }
    static_cast<void>(m_littleFs.ReapStaleEntries());
    vfs_ns::MountOptions opts{};
    opts.readCapability = GBX_CAP_VFS_READ;
    opts.writeCapability = GBX_CAP_VFS_WRITE;
    opts.ownerDomain = GBX_SECURITY_DOMAIN_SYSTEM;
    if (!m_metadata.mounts.Mount("/flash", &m_littleFs, opts).has_value())
    {
        return false;
    }
    m_flashMounted = m_storage.InitializeFlashTier().is_ok();
    report.flashMounted = m_flashMounted;
    return m_flashMounted;
}

bool TDeckStorageClock::MountSdVolume(const StorageClockConfig& config) noexcept
{
    hardware::abstract::IBlockStorageDevice* sdDev =
        (config.sdDeviceOverride != nullptr) ? config.sdDeviceOverride : m_sdSpiDevice;
    if (sdDev == nullptr || !sdDev->initialize().is_ok() || !sdDev->is_media_present())
    {
        return false;
    }
    auto mountSt = m_fat32.Mount(*sdDev);
    if (!mountSt.is_ok() && config.autoFormatSdIfEmpty &&
        vfs_ns::Fat32FileSystem::FormatVolume(*sdDev, "GEARBOX6", 1U).is_ok())
    {
        mountSt = m_fat32.Mount(*sdDev);
    }
    if (!mountSt.is_ok())
    {
        return false;
    }
    vfs_ns::MountOptions opts{};
    opts.readCapability = GBX_CAP_VFS_READ;
    opts.writeCapability = GBX_CAP_VFS_WRITE;
    opts.ownerDomain = GBX_SECURITY_DOMAIN_SYSTEM;
    if (!m_metadata.mounts.Mount("/sd", &m_fat32, opts).has_value())
    {
        return false;
    }
    m_activeSdDevice = sdDev;
    m_sdMounted = m_storage.MountSdCard(false).is_ok();
    if (!m_sdMounted)
    {
        m_activeSdDevice = nullptr;
    }
    return m_sdMounted;
}

bool TDeckStorageClock::HookParkRawFlash(void* ctx) noexcept
{
    auto* self = static_cast<TDeckStorageClock*>(ctx);
    return (self != nullptr && self->m_flashParkHooks.parkPeerCore != nullptr)
               ? self->m_flashParkHooks.parkPeerCore(self->m_flashParkHooks.context).is_ok()
               : true;
}

void TDeckStorageClock::HookResumeRawFlash(void* ctx) noexcept
{
    auto* self = static_cast<TDeckStorageClock*>(ctx);
    if (self != nullptr && self->m_flashParkHooks.resumePeerCore != nullptr)
    {
        self->m_flashParkHooks.resumePeerCore(self->m_flashParkHooks.context);
    }
}

} // namespace gbx::system_image
