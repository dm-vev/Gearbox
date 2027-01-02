// Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
// Establish the board clocks and external memory before placing the kernel in PSRAM.
#pragma once

#include "TDeckInputPump.hpp"
#include "TDeckPsramWorkspace.hpp"
#include "TDeckStorageClock.hpp"
#include "gbx/Bootloader/Esp32S3/BatteryAdcEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/BoardConfig.hpp"
#include "gbx/Bootloader/Esp32S3/FlashStorage.hpp"
#include "gbx/Bootloader/Esp32S3/PowerControlEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersPower.hpp"
#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"
#include "gbx/Devices/LilygoTDeckPlus/TDeckPlusBoardProfile.hpp"
#include "gbx/Kernel/MemoryManagement/ArenaManager.hpp"
#include <new>

namespace gbx::system_image::detail
{
namespace esp = gbx::bootloader::esp32s3;

inline SystemPsramWorkspace* PrepareBoard(esp::HardwareBringup& hw, esp::PowerControlEsp32S3& power,
                                          esp::BatteryAdcEsp32S3& battery, esp::FlashStorage& flash,
                                          bootloader::BootMetadataStore& store) noexcept
{
    hw.DisableWatchdogs();
    hw.ConfigureWatchdog(esp::board::kBootWatchdogTimeoutMs);
    hw.EnableSystimer();
    hw.LatchBoardPower();
    power.GateUnusedPeripherals();
    battery.Init();
    hw.LogLine(gbx::devices::lilygo_tdeck_plus::TDeckPlusBoardProfile::BoardName());
    (void)esp::SocBringup::ConfigureCpuPll240Mhz();
    const bool flashReady = flash.Init().is_ok();
    if (!flashReady || !esp::SocBringup::ConfigureExtMemCaches())
    {
        hw.LogLine("[OS] Memory init failed -> Recovery");
        if (flashReady)
            RebootWithBcbMode(store, hw, bootloader::BootRequestMode::Recovery);
        esp::regs::WriteReg(esp::regs::kRtcCntlStore0Reg, bootloader::kRtcRecoveryFallback);
        hw.Reboot();
        __builtin_unreachable(); // HardwareBringup::Reboot never returns on Xtensa.
    }
    return InitSystemPsramWorkspace();
}

inline TDeckStorageMetadata& InitStorageMetadata(SystemPsramWorkspace& workspace) noexcept
{
    // The board's 32-bit arena manager fits in the first half of the 64 KiB slot.
    constexpr auto offset = 32U * 1024U;
    static_assert(sizeof(kernel::memory::ArenaManager) <= offset);
    static_assert(offset + sizeof(TDeckStorageMetadata) <= SystemPsramWorkspace::kMeshOffset);
    static_assert(alignof(TDeckStorageMetadata) <= 32U);
    return *new (workspace.loaderSnapshotScratch.data() + offset) TDeckStorageMetadata();
}
} // namespace gbx::system_image::detail
