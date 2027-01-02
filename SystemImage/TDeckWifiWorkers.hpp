// Gearbox6 OS — Core 0 station workers share the kernel's IRQ return path.
#pragma once

#include "TDeckKernelRuntime.hpp"
#include "TDeckPsramWorkspace.hpp"
#include "TDeckTaskPort.hpp"
#include "TDeckWifiBlobHooks.hpp"
#include <new>

#if defined(GEARBOX_TARGET_ESP32S3)
namespace gbx::system_image::wifi_hooks
{
inline hardware::realizations::Esp32S3WifiBlobBridge*
InitRadio(SystemPsramWorkspace& workspace, std::span<std::uint8_t> dma, TDeckKernelRuntime* kernel,
          hardware::realizations::Esp32S3WifiOsiAdapter& osi) noexcept
{
    if (!kernel)
        return nullptr;
    using PoolT = hardware::realizations::Esp32S3WifiOsiPool;
    using BridgeT = hardware::realizations::Esp32S3WifiBlobBridge;
    using ExtT = hardware::realizations::Esp32S3WifiOsiExtended;
    constexpr std::size_t kWifiCtrlPoolBytes = 96U * 1024U;
    constexpr std::size_t kPoolOff = kWifiCtrlPoolBytes;
    constexpr std::size_t kBridgeOff = kPoolOff + ((sizeof(PoolT) + 31U) & ~std::size_t{31U});
    constexpr std::size_t kExtOff = kBridgeOff + ((sizeof(BridgeT) + 31U) & ~std::size_t{31U});
    static_assert(kExtOff + sizeof(ExtT) <= SystemPsramWorkspace::kWifiNetScratchBytes,
                  "Wi-Fi blob objects overflow wifiNetScratch");
    auto* ws = workspace.wifiNetScratch.data();
    auto* pool = new (ws + kPoolOff) PoolT();
    const std::span<std::uint8_t> ctrlSpan{ws, kWifiCtrlPoolBytes};
    if (pool->AttachBacking(dma, ctrlSpan).is_ok())
    {
        g_wifiSchedCtx = {kernel, &osi, 0U};
        auto* ext = new (ws + kExtOff) ExtT(osi, nullptr, MakeWorkerHooks(*kernel), pool);
        auto* radio = new (ws + kBridgeOff) BridgeT();
        hardware::realizations::BindWifiBlobOsiRuntime(
            ext, MakeIrqCallbacks(&kernel->SocRuntime().Router()));
        if (radio->Initialize(hardware::realizations::BuildDefaultWifiInitConfig()).is_ok())
        {
            return radio;
        }
        hardware::realizations::BindWifiBlobOsiRuntime(nullptr);
    }
    return nullptr;
}
} // namespace gbx::system_image::wifi_hooks
#endif
