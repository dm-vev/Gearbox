#include <array>
#include <cstdint>
#include <new>
#include <span>

#include "gbx/Api/Security/CryptoBackendHook.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/Esp32S3/BoardConfig.hpp"
#include "gbx/Bootloader/Esp32S3/BootStartup.hpp"
#include "gbx/Bootloader/Esp32S3/DisplaySt7789.hpp"
#include "gbx/Bootloader/Esp32S3/FlashStorage.hpp"
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"
#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"
#include "gbx/Hardware/Realizations/Esp32S3CryptoAccel.hpp"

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
gbx::hardware::realizations::Esp32S3CryptoAccel g_cryptoAccel{};

bool HwSha256Block(void* ctx, std::uint32_t stateWords[8], const std::uint8_t block[64]) noexcept
{
    static constexpr std::array<std::uint32_t, 8U> kSha256Iv{
        0x6A09E667U, 0xBB67AE85U, 0x3C6EF372U, 0xA54FF53AU,
        0x510E527FU, 0x9B05688CU, 0x1F83D9ABU, 0x5BE0CD19U,
    };
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        if (stateWords[i] != kSha256Iv[i])
        {
            // Multi-block continuation: fall back to software FIPS compression cleanly.
            return false;
        }
    }
    auto* accel = static_cast<gbx::hardware::realizations::Esp32S3CryptoAccel*>(ctx);
    gbx::hardware::realizations::Sha256BlockState st{};
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        st.words[i] = stateWords[i];
    }
    const bool ok = accel->Sha256Block(st, std::span<const std::uint8_t, 64>{block, 64U}).is_ok();
    if (ok)
    {
        for (std::size_t i = 0U; i < 8U; ++i)
        {
            stateWords[i] = st.words[i];
        }
    }
    return ok;
}

bool HwAes256EncryptBlock(void* ctx, const std::uint8_t key[32], const std::uint8_t pt[16],
                          std::uint8_t ct[16]) noexcept
{
    auto* accel = static_cast<gbx::hardware::realizations::Esp32S3CryptoAccel*>(ctx);
    return accel
        ->Aes256EncryptBlock(std::span<const std::uint8_t, 32>{key, 32U},
                             std::span<const std::uint8_t, 16>{pt, 16U},
                             std::span<std::uint8_t, 16>{ct, 16U})
        .is_ok();
}

bool HwTrngWord(void* ctx, std::uint32_t* outWord) noexcept
{
    auto* accel = static_cast<gbx::hardware::realizations::Esp32S3CryptoAccel*>(ctx);
    const auto res = accel->ReadTrngWord();
    if (!res.has_value() || outWord == nullptr)
    {
        return false;
    }
    *outWord = res.value();
    return true;
}

const gbx::api::security::CryptoHardwareBackend g_cryptoBackend{
    HwSha256Block,
    HwAes256EncryptBlock,
    HwTrngWord,
    &g_cryptoAccel,
};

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
        if (!esp::SocBringup::ConfigureCpuPll240Mhz())
        {
            m_hw.LogLine("[OS] Warning: PLL 240MHz setup failed");
        }
        const bl::u32 psramBytes = esp::SocBringup::ProbeExternalPsramBytes();
        m_hw.LogLine(psramBytes > 0U ? "[OS] External PSRAM online" : "[OS] PSRAM probe: 0 B");
        if (g_cryptoAccel.Initialize().is_ok())
        {
            gbx::api::security::RegisterCryptoBackend(&g_cryptoBackend);
        }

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
