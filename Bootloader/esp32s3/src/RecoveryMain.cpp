#include <cstring>
#include <new>

#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/Esp32S3/BoardConfig.hpp"
#include "gbx/Bootloader/Esp32S3/BootStartup.hpp"
#include "gbx/Bootloader/Esp32S3/DisplaySt7789.hpp"
#include "gbx/Bootloader/Esp32S3/EfuseSecurity.hpp"
#include "gbx/Bootloader/Esp32S3/FlashStorage.hpp"
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"
#include "gbx/Bootloader/Esp32S3/UsbFastbootDevice.hpp"
#include "gbx/Bootloader/FastbootProtocol.hpp"
#include "gbx/Bootloader/LockdownPolicy.hpp"
#include "gbx/Bootloader/RecoveryMenuModel.hpp"
#include "gbx/Bootloader/RecoveryRenderer.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

constexpr u32 kRtcHintFastboot = 0x47424642;     // "GBFB"
constexpr u32 kRtcHintFactoryReset = 0x47424652; // "GBFR"
constexpr usize kFastbootStagingBytes = 131072u;

// DRAM budget: 153,600 B (FB) + 131,072 B (Fastboot staging) = 284,672 B / 360,448 B max.
alignas(16) u16 g_framebuffer[kFramebufferPixels];
alignas(4) u8 g_fastbootStaging[kFastbootStagingBytes];

class SystemActions final : public IBootSystemActions
{
public:
    SystemActions(HardwareBringup& hw, const EfuseSecurity& security) noexcept
        : m_hw(hw)
        , m_security(security)
    {
    }

    void Reboot() noexcept override { m_hw.Reboot(); }
    void PowerOff() noexcept override { m_hw.PowerOff(); }

    [[nodiscard]] Status BootFromRam(const u8* image, usize size) noexcept override
    {
        (void)image;
        (void)size;
        return StatusCode::NotSupported;
    }

    void LogLine(std::string_view line) noexcept override { m_hw.LogLine(line); }
    u32 MonotonicMs() const noexcept override { return m_hw.MonotonicMs(); }
    usize AvailablePsramBytes() const noexcept override { return board::kBoardNominalPsramBytes; }
    std::string_view DeviceSerial() const noexcept override { return m_security.DeviceSerial(); }

private:
    HardwareBringup& m_hw;
    const EfuseSecurity& m_security;
};

class RecoveryApp
{
public:
    RecoveryApp() noexcept
        : m_hw(HardwareBringup::Instance())
        , m_flash(true)
        , m_actions(m_hw, m_security)
        , m_store(m_flash)
        , m_fastboot(m_flash, m_usb, m_security, m_actions, g_fastbootStaging,
                     sizeof(g_fastbootStaging))
        , m_renderer(g_framebuffer)
    {
    }

    [[noreturn]] void Run() noexcept
    {
        InitHardware();
        LoadMetadata();
        const bool startFastboot = EnterInitialScreen();
        RefreshScreen();
        m_hw.LogLine("[Recovery] First frame blitted");
        m_hw.LogLine(startFastboot ? "[Recovery] Ready (screen=fastboot)"
                                   : "[Recovery] Ready (screen=recovery_main)");

        if (startFastboot)
        {
            StartFastbootUsb();
        }

        for (;;)
        {
            m_hw.FeedWatchdog();
            const u32 nowMs = m_hw.MonotonicMs();
            for (int drained = 0; drained < 8; ++drained)
            {
                const BootInputEvent ev = m_input.Poll();
                if (ev.key == BootInputKey::None)
                {
                    break;
                }

                const RecoveryActionRequest action = m_menu.HandleInput(ev);
                if (action.kind != RecoveryActionKind::None)
                {
                    HandleAction(action);
                }
            }

            m_menu.Tick(nowMs);

            if (m_usbActive)
            {
                PollFastboot();
            }

            if (m_menu.ConsumeDirty() || m_fastboot.UiState().dirty)
            {
                RefreshScreen();
            }

            m_hw.DelayUs(m_usbActive ? 50 : 500);
        }
    }

private:
    void InitHardware() noexcept
    {
        m_hw.DisableWatchdogs();
        m_hw.ConfigureWatchdog(board::kBootWatchdogTimeoutMs);
        m_hw.EnableSystimer();
        m_hw.LatchBoardPower();
        m_hw.LogLine("=== Gearbox6 Standalone Recovery ===");

        m_flash.Init();
        m_display.Init();
        m_hw.LogLine("[Recovery] Display initialized");
        m_input.Init(true);
        m_security.Init();
    }

    void LoadMetadata() noexcept
    {
        m_renderState = {};
        m_renderState.productName = board::kBoardProductName.data();

        m_renderState.otaValid = m_store.LoadOta(m_renderState.ota);
        if (!m_renderState.otaValid)
        {
            m_renderState.ota = BootMetadataStore::DefaultOta();
        }

        m_renderState.bcbValid = m_store.LoadControlBlock(m_renderState.bcb);
        if (!m_renderState.bcbValid)
        {
            m_renderState.bcb = BootMetadataStore::DefaultControlBlock();
        }
        m_security.SetOwnerKeyPresent(m_renderState.bcb.owner_key_present != 0);

        m_renderState.eventLogValid = m_store.LoadEventLog(m_renderState.eventLog);
        if (!m_renderState.eventLogValid)
        {
            m_renderState.eventLog = BootMetadataStore::EmptyEventLog();
        }

        m_renderState.security = m_security.ReadSnapshot();

        if (m_renderState.bcbValid && m_renderState.bcb.last_crash_slot != kBootSlotNone)
        {
            m_renderState.crashDump.present = true;
            m_renderState.crashDump.slot = m_renderState.bcb.last_crash_slot;
            m_renderState.crashDump.fault_pc = m_renderState.bcb.last_fault_pc;
            m_renderState.crashDump.exception_cause = m_renderState.bcb.last_exception_cause;
            m_renderState.crashDump.reset_reason = m_renderState.bcb.last_reset_reason;
            std::memcpy(m_renderState.crashDump.process_name, m_renderState.bcb.last_process_name,
                        sizeof(m_renderState.crashDump.process_name));
        }
    }

    bool EnterInitialScreen() noexcept
    {
        const u32 rtcHint = regs::ReadReg(regs::kRtcCntlStore0Reg);
        regs::WriteReg(regs::kRtcCntlStore0Reg, 0);

        const bool startFastboot = (rtcHint == kRtcHintFastboot);
        const bool startFactoryReset = (rtcHint == kRtcHintFactoryReset);
        const bool clickHeldAtBoot = m_input.ReadBootTrackball().click;

        m_menu.SetContext(m_renderState.ota, m_renderState.otaValid, m_renderState.bcb,
                          m_renderState.bcbValid, m_renderState.security, m_renderState.sdUpdate);

        if (startFastboot)
        {
            m_menu.Enter(RecoveryScreenId::FastbootIdle, clickHeldAtBoot);
        }
        else if (startFactoryReset)
        {
            m_menu.Enter(RecoveryScreenId::WipeConfirm, clickHeldAtBoot);
        }
        else
        {
            m_menu.Enter(RecoveryScreenId::RecoveryMain, clickHeldAtBoot);
        }

        return startFastboot;
    }

    void StartFastbootUsb() noexcept
    {
        if (!m_usbActive)
        {
            TextBuffer<16> vidPid;
            vidPid.AppendHex(kFastbootUsbVendorId, false, false, 4);
            vidPid.Append(":");
            vidPid.AppendHex(kFastbootUsbProductId, false, false, 4);
            m_hw.Log("[Recovery] Entering Fastboot USB Bulk mode (");
            m_hw.Log(vidPid.View());
            m_hw.LogLine(")...");
            m_usb.Init(m_security.DeviceSerial());
            m_usbActive = true;
        }
    }

    void EnterFastboot() noexcept
    {
        m_menu.Enter(RecoveryScreenId::FastbootIdle, true);
        RefreshScreen();
        StartFastbootUsb();
    }

    void PollFastboot() noexcept
    {
        m_usb.Poll();
        m_fastboot.Poll();

        const FastbootUiState& ui = m_fastboot.UiState();
        if (ui.pendingUnlockConfirm && !m_menu.PendingUnlockConfirm())
        {
            m_menu.SetPendingUnlockConfirm(true);
            m_menu.ShowScreen(RecoveryScreenId::SecurityLockdown);
        }

        if (ui.activeOperation != FastbootOperationKind::None &&
            m_menu.CurrentScreen() == RecoveryScreenId::FastbootIdle)
        {
            m_menu.ShowScreen(RecoveryScreenId::FastbootFlashing);
        }

        FastbootPendingReboot pending = FastbootPendingReboot::None;
        if (m_fastboot.ConsumePendingReboot(pending))
        {
            if (pending == FastbootPendingReboot::System)
            {
                m_hw.Reboot();
            }
            else if (pending == FastbootPendingReboot::Recovery)
            {
                RebootWithMode(BootRequestMode::Recovery);
            }
            else if (pending == FastbootPendingReboot::Bootloader)
            {
                RebootWithMode(BootRequestMode::Fastboot);
            }
            else if (pending == FastbootPendingReboot::PowerOff)
            {
                m_hw.PowerOff();
            }
        }
    }

    void HandleAction(const RecoveryActionRequest& action) noexcept
    {
        switch (action.kind)
        {
        case RecoveryActionKind::RebootSystem:
        {
            m_hw.Reboot();
            break;
        }
        case RecoveryActionKind::EnterFastbootMode:
        {
            EnterFastboot();
            break;
        }
        case RecoveryActionKind::PowerOff:
        {
            m_hw.PowerOff();
            break;
        }
        case RecoveryActionKind::ExecuteWipeXip:
        {
            ExecuteWipeXip();
            break;
        }
        case RecoveryActionKind::ExecuteFactoryReset:
        {
            ExecuteFactoryReset();
            break;
        }
        case RecoveryActionKind::ConfirmPhysicalUnlock:
        {
            m_fastboot.ConfirmPhysicalUnlock();
            m_menu.SetPendingUnlockConfirm(false);
            m_renderState.bcbValid = m_store.LoadControlBlock(m_renderState.bcb);
            m_menu.MarkDirty();
            break;
        }
        case RecoveryActionKind::CancelPhysicalUnlock:
        {
            m_fastboot.CancelPhysicalUnlock();
            m_menu.SetPendingUnlockConfirm(false);
            m_menu.MarkDirty();
            break;
        }
        case RecoveryActionKind::AttemptLockdown:
        {
            const char* reason = nullptr;
            m_renderState.security = m_security.ReadSnapshot();
            if (LockdownGuard::RequestLock(m_renderState.bcb, m_renderState.security, reason))
            {
                if (m_store.CommitControlBlock(m_renderState.bcb).is_ok())
                {
                    m_renderState.bcbValid = true;
                }
                else
                {
                    m_hw.LogLine("[Recovery] Lock failed: control block commit error");
                }
            }
            else if (reason != nullptr)
            {
                m_hw.Log("[Recovery] Lock rejected: ");
                m_hw.LogLine(reason);
            }
            m_menu.MarkDirty();
            break;
        }
        case RecoveryActionKind::SwitchSlot:
        {
            m_renderState.ota.active_slot = action.targetSlot;
            if (m_store.CommitOta(m_renderState.ota).is_ok())
            {
                m_renderState.otaValid = true;
            }
            m_menu.MarkDirty();
            break;
        }
        case RecoveryActionKind::ConfirmActiveSlot:
        {
            if (m_renderState.ota.confirm_active_slot().is_ok() &&
                m_store.CommitOta(m_renderState.ota).is_ok())
            {
                m_renderState.otaValid = true;
            }
            m_menu.MarkDirty();
            break;
        }
        case RecoveryActionKind::MarkActiveBad:
        {
            const usize idx = (m_renderState.ota.active_slot == BootSlotId::SlotB) ? 1 : 0;
            m_renderState.ota.slots[idx].health_state = BootSlotHealthState::Corrupt;
            m_renderState.ota.slots[idx].remaining_boot_attempts = 0;
            if (m_store.CommitOta(m_renderState.ota).is_ok())
            {
                m_renderState.otaValid = true;
            }
            m_menu.MarkDirty();
            break;
        }
        case RecoveryActionKind::InstallSdUpdate:
            m_hw.LogLine("[Recovery] InstallSdUpdate not supported yet");
            break;
        case RecoveryActionKind::RescueMassStorage:
            m_hw.LogLine("[Recovery] RescueMassStorage not supported yet");
            break;
        case RecoveryActionKind::None:
            break;
        }
    }

    void ExecuteWipeXip() noexcept
    {
        const BootPartitionEntry* xip = find_partition(BootPartitionId::FlashXipCache);
        const u32 sectorBytes =
            (m_flash.SectorBytes() > 0) ? m_flash.SectorBytes() : kDefaultFlashSectorBytes;
        const u32 sectors = (xip != nullptr) ? (xip->size_bytes / sectorBytes) : 0;

        m_menu.BeginWipe(false, sectors);
        m_menu.ShowScreen(RecoveryScreenId::WipeProgress);
        RefreshScreen();

        ErasePartition(BootPartitionId::FlashXipCache, false);
        if (!m_menu.WipeState().hasError)
        {
            m_menu.FinishWipe(true, "XIP cache wiped");
        }
    }

    void ExecuteFactoryReset() noexcept
    {
        const BootPartitionEntry* lfs = find_partition(BootPartitionId::LittleFsConfig);
        const BootPartitionEntry* xip = find_partition(BootPartitionId::FlashXipCache);
        const u32 sectorBytes =
            (m_flash.SectorBytes() > 0) ? m_flash.SectorBytes() : kDefaultFlashSectorBytes;
        const u32 totalSectors = ((lfs != nullptr) ? (lfs->size_bytes / sectorBytes) : 0) +
                                 ((xip != nullptr) ? (xip->size_bytes / sectorBytes) : 0);

        m_menu.BeginWipe(true, totalSectors);
        m_menu.ShowScreen(RecoveryScreenId::WipeProgress);
        RefreshScreen();

        ErasePartition(BootPartitionId::LittleFsConfig, true);
        if (!m_menu.WipeState().hasError)
        {
            ErasePartition(BootPartitionId::FlashXipCache, false);
        }
        if (!m_menu.WipeState().hasError)
        {
            m_menu.FinishWipe(true, "Factory reset complete");
        }
    }

    void ErasePartition(BootPartitionId id, bool isLittleFs) noexcept
    {
        const BootPartitionEntry* part = find_partition(id);
        if (part == nullptr)
        {
            return;
        }

        const u32 sectorBytes =
            (m_flash.SectorBytes() > 0) ? m_flash.SectorBytes() : kDefaultFlashSectorBytes;
        for (u32 off = 0; off < part->size_bytes; off += sectorBytes)
        {
            m_hw.FeedWatchdog();
            if (m_usbActive)
            {
                m_usb.Poll();
            }

            const u32 addr = part->offset_bytes + off;
            const Status st = m_flash.EraseSector(addr);
            m_menu.RecordWipeSector(addr, isLittleFs);

            if (!st.is_ok())
            {
                m_menu.FinishWipe(false, "Flash erase error");
                return;
            }

            if (((off / sectorBytes) & 0x0F) == 0)
            {
                m_renderState.wipe = m_menu.WipeState();
                m_renderer.Render(m_renderState);
                m_display.BlitRgb565(g_framebuffer);
            }
        }
    }

    void RebootWithMode(BootRequestMode mode) noexcept
    {
        BootControlBlock bcb{};
        if (!m_store.LoadControlBlock(bcb))
        {
            bcb = BootMetadataStore::DefaultControlBlock();
        }
        bcb.request_mode = mode;
        if (!m_store.CommitControlBlock(bcb).is_ok())
        {
            m_hw.LogLine("[Recovery] Warning: failed to persist reboot request mode");
        }
        m_hw.Reboot();
    }

    void RefreshScreen() noexcept
    {
        m_renderState.screen = m_menu.CurrentScreen();
        m_renderState.selectedRow = m_menu.SelectedRow();
        m_renderState.scrubSd = m_menu.ScrubSd();
        m_renderState.logScroll = m_menu.LogScroll();
        m_renderState.pendingUnlockConfirm = m_menu.PendingUnlockConfirm();
        m_renderState.wipe = m_menu.WipeState();
        m_renderState.fastboot = m_fastboot.UiState();

        m_renderer.Render(m_renderState);
        m_display.BlitRgb565(g_framebuffer);

        (void)m_menu.ConsumeDirty();
        m_fastboot.ClearDirty();
    }

    HardwareBringup& m_hw;
    FlashStorage m_flash;
    DisplaySt7789 m_display{};
    InputTDeck m_input{};
    EfuseSecurity m_security{};
    SystemActions m_actions;
    UsbFastbootDevice m_usb{};
    BootMetadataStore m_store;
    FastbootServer m_fastboot;
    RecoveryMenu m_menu{};
    RecoveryRenderer m_renderer;
    RecoveryRenderState m_renderState{};
    bool m_usbActive{false};
};

alignas(RecoveryApp) u8 g_recoveryAppStorage[sizeof(RecoveryApp)];

} // namespace
} // namespace gbx::bootloader::esp32s3

extern "C"
#if defined(__XTENSA__)
    __attribute__((section(".entry.text"), noreturn))
#endif
    void
    call_start_cpu0()
{
    gbx::bootloader::esp32s3::startup::ZeroBss();
    gbx::bootloader::esp32s3::startup::RunConstructors();

    auto* app = new (gbx::bootloader::esp32s3::g_recoveryAppStorage)
        gbx::bootloader::esp32s3::RecoveryApp();
    app->Run();
}
