#include <array>
#include <cstdint>
#include <new>
#include <span>

#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/Esp32S3/BoardConfig.hpp"
#include "gbx/Bootloader/Esp32S3/BootStartup.hpp"
#include "gbx/Bootloader/Esp32S3/DisplaySt7789.hpp"
#include "gbx/Bootloader/Esp32S3/FlashStorage.hpp"
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"

namespace gbx::system_image
{
namespace
{

namespace bl = gbx::bootloader;
namespace esp = gbx::bootloader::esp32s3;
using gbx::apps::desktop_shell::DesktopShell;
using gbx::apps::desktop_shell::ShellInputEvent;
using gbx::apps::desktop_shell::ShellKey;
using gbx::apps::desktop_shell::SystemAction;

alignas(16) std::array<std::uint16_t, DesktopShell::kFramebufferPixels> g_framebuffer{};
alignas(DesktopShell) std::array<std::uint8_t, sizeof(DesktopShell)> g_shellStorage{};

class TDeckOsRunner
{
public:
    TDeckOsRunner() noexcept
        : m_hw(esp::HardwareBringup::Instance())
        , m_flash(true)
        , m_store(m_flash)
    {
    }

    [[noreturn]] void Run() noexcept
    {
        m_hw.DisableWatchdogs();
        m_hw.ConfigureWatchdog(esp::board::kBootWatchdogTimeoutMs);
        m_hw.EnableSystimer();
        m_hw.LatchBoardPower();

        m_hw.LogLine("=== Gearbox6 OS (T-Deck Plus) Booted ===");
        m_flash.Init();
        m_display.Init();
        m_input.Init(true);
        ConfirmActiveOtaSlot();

        auto* shell = new (g_shellStorage.data()) DesktopShell();
        shell->SetSystemActionCallback(OnSystemAction, this);

        std::uint64_t lastFrameMs = 0ULL;
        for (;;)
        {
            m_hw.FeedWatchdog();
            const std::uint64_t nowMs = static_cast<std::uint64_t>(m_hw.MonotonicMs());
            PumpInputs(*shell, nowMs);
            shell->Tick(nowMs);
            if ((nowMs - lastFrameMs) >= 33ULL)
            {
                lastFrameMs = nowMs;
                shell->Render(std::span<std::uint16_t>{g_framebuffer.data(), g_framebuffer.size()});
                m_display.BlitRgb565(g_framebuffer.data());
            }
            m_hw.DelayUs(4000U);
        }
    }

private:
    static void OnSystemAction(void* ctx, SystemAction action) noexcept
    {
        auto* self = static_cast<TDeckOsRunner*>(ctx);
        if (action == SystemAction::PowerOff)
        {
            self->m_hw.PowerOff();
            return;
        }
        bl::BootControlBlock bcb{};
        if (!self->m_store.LoadControlBlock(bcb))
        {
            bcb = bl::BootMetadataStore::DefaultControlBlock();
        }
        bcb.request_mode = (action == SystemAction::RebootFastboot) ? bl::BootRequestMode::Fastboot
                                                                    : bl::BootRequestMode::Recovery;
        if (!self->m_store.CommitControlBlock(bcb).is_ok())
        {
            self->m_hw.LogLine("[OS] Warning: failed to persist reboot mode");
        }
        self->m_hw.Reboot();
    }

    void ConfirmActiveOtaSlot() noexcept
    {
        bl::BootOtaMetadata ota{};
        if (m_store.LoadOta(ota) && ota.confirm_active_slot().is_ok())
        {
            const bool ok = m_store.CommitOta(ota).is_ok();
            m_hw.LogLine(ok ? "[OS] OTA slot confirmed healthy" : "[OS] OTA confirm write failed");
        }
    }

    void PumpInputs(DesktopShell& shell, std::uint64_t nowMs) noexcept
    {
        const bl::BootInputEvent ev = m_input.PollTrackball();
        if (ev.pressed)
        {
            ShellKey key = ShellKey::None;
            switch (ev.key)
            {
            case bl::BootInputKey::Up:
                key = ShellKey::Up;
                break;
            case bl::BootInputKey::Down:
                key = ShellKey::Down;
                break;
            case bl::BootInputKey::Left:
                key = ShellKey::Left;
                break;
            case bl::BootInputKey::Right:
                key = ShellKey::Right;
                break;
            case bl::BootInputKey::Click:
            case bl::BootInputKey::Enter:
                key = ShellKey::Enter;
                break;
            case bl::BootInputKey::Back:
                key = ShellKey::Back;
                break;
            default:
                break;
            }
            if (key != ShellKey::None)
            {
                shell.HandleInput(ShellInputEvent{key, '\0', true}, nowMs);
            }
        }
        bl::u8 ascii = 0U;
        if (m_input.PollRawAscii(ascii))
        {
            HandleRawAscii(shell, ascii, nowMs);
        }
    }

    static void HandleRawAscii(DesktopShell& shell, bl::u8 ch, std::uint64_t nowMs) noexcept
    {
        if (ch == 0x08U || ch == 0x7FU)
        {
            shell.HandleInput(ShellInputEvent{ShellKey::Backspace, '\0', true}, nowMs);
        }
        else if (ch == 0x0DU || ch == 0x0AU)
        {
            shell.HandleInput(ShellInputEvent{ShellKey::Enter, '\0', true}, nowMs);
        }
        else if (ch == 0x1BU)
        {
            shell.HandleInput(ShellInputEvent{ShellKey::Back, '\0', true}, nowMs);
        }
        else if (ch == 0x09U)
        {
            shell.HandleInput(ShellInputEvent{ShellKey::Tab, '\0', true}, nowMs);
        }
        else if (ch >= 0x20U && ch < 0x7FU)
        {
            shell.HandleInput(ShellInputEvent{ShellKey::Char, static_cast<char>(ch), true}, nowMs);
        }
    }

    esp::HardwareBringup& m_hw;
    esp::FlashStorage m_flash;
    esp::DisplaySt7789 m_display{};
    esp::InputTDeck m_input{};
    bl::BootMetadataStore m_store;
};

alignas(TDeckOsRunner) std::array<std::uint8_t, sizeof(TDeckOsRunner)> g_runnerStorage{};

} // namespace
} // namespace gbx::system_image

extern "C"
#if defined(__XTENSA__)
    __attribute__((section(".entry.text"), noreturn))
#endif
    void
    call_start_cpu0()
{
    gbx::bootloader::esp32s3::startup::ZeroBss();
    gbx::bootloader::esp32s3::startup::RunConstructors();
    auto* runner =
        new (gbx::system_image::g_runnerStorage.data()) gbx::system_image::TDeckOsRunner();
    runner->Run();
}
