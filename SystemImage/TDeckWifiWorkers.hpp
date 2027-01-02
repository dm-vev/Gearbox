// Gearbox6 OS - cooperative Core 0 execution of station driver workers.
#pragma once

#include "TDeckPsramWorkspace.hpp"
#include "TDeckWifiBlobHooks.hpp"
#include <new>

#if defined(__XTENSA__)
namespace gbx::system_image::wifi_hooks
{
// A worker enters through a synthetic CALL4 caller. The first RETW restores
// a1 and a2 from its base save area. CALL8 sets CALLINC for the C++ entry.
extern "C" void GbxWifiWorkerEntry();
asm(".pushsection .text.GbxWifiWorkerEntry,\"ax\"\n"
    ".align 4\n.global GbxWifiWorkerEntry\nGbxWifiWorkerEntry:\n"
    "mov a10, a2\ncall8 GbxWifiRunWorker\nill\n.popsection\n");

class WifiWorkers
{
    using Driver = hardware::realizations::Esp32S3WifiOsiExtended;
    using Entry = hardware::realizations::WifiOsiTaskEntry;
    using Pool = hardware::realizations::Esp32S3WifiOsiPool;
    static constexpr std::uint32_t kMain = Driver::kMaxRadioTasks;
    static constexpr std::size_t kStackBytes = 6144U;
    struct Worker
    {
        GbxXtensaIsaRegisters registers{};
        Entry entry{};
        void* arg{};
        std::uint32_t* stack{};
    };

public:
    explicit WifiWorkers(Pool& pool) noexcept
        : m_pool(pool)
    {
    }

    hardware::realizations::WifiOsiSchedulerHooks Hooks() noexcept
    {
        return {[](void* context) noexcept
                { return static_cast<WifiWorkers*>(context)->m_running; },
                [](void* context, std::uint32_t) noexcept
                { return static_cast<WifiWorkers*>(context)->Yield(); }, this,
                [](void* context, std::uint32_t slot, Entry entry, void* arg) noexcept
                { return static_cast<WifiWorkers*>(context)->SetTask(slot, entry, arg); }};
    }

    void Poll() noexcept
    {
        using kernel::architecture::isa::xtensa::gbx_xtensa_context_switch;
        if (m_running != kMain)
        {
            return;
        }
        for (std::uint32_t i = 0; i < kMain; ++i)
        {
            if (m_workers[i].entry)
            {
                m_running = i;
                gbx_xtensa_context_switch(&m_main, &m_workers[i].registers);
                m_running = kMain;
            }
        }
        m_mainWaits = 0;
    }

    [[noreturn]] void Run() noexcept
    {
        auto& worker = m_workers[m_running];
        worker.entry(worker.arg);
        (void)hardware::realizations::GetBoundWifiBlobOsi()->DeleteCore0Task(m_running);
        for (;;)
        {
            (void)Yield();
        }
    }

private:
    bool SetTask(std::uint32_t slot, Entry entry, void* arg) noexcept
    {
        auto& worker = m_workers[slot];
        if (!entry)
        {
            worker.entry = nullptr;
            if (m_running == slot)
            {
                (void)Yield();
            }
            return true;
        }
        // Keep each stack reserved for reuse by its slot, including self-deletion.
        if (!worker.stack)
        {
            const auto mem = m_pool.Allocate(
                kStackBytes, hardware::realizations::WifiOsiPoolRegion::PsramControl);
            if (!mem.has_value())
            {
                return false;
            }
            worker.stack = static_cast<std::uint32_t*>(*mem);
        }
        worker.entry = entry;
        worker.arg = arg;
        auto* sp = worker.stack + kStackBytes / sizeof(std::uint32_t) - 16U;
        sp[-4] = 0U;
        sp[-3] = reinterpret_cast<std::uintptr_t>(sp + 8);
        sp[-2] = reinterpret_cast<std::uintptr_t>(this);
        sp[-1] = 0U;
        sp[5] = reinterpret_cast<std::uintptr_t>(sp + 16);
        auto& frame = worker.registers;
        frame = {};
        frame.pc =
            (reinterpret_cast<std::uintptr_t>(&GbxWifiWorkerEntry) & 0x3fffffffU) | 0x40000000U;
        frame.a[1] = reinterpret_cast<std::uintptr_t>(sp);
        asm volatile("rsr.ps %0" : "=a"(frame.ps));
        return true;
    }

    bool Yield() noexcept
    {
        if (m_running != kMain)
        {
            kernel::architecture::isa::xtensa::gbx_xtensa_context_switch(
                &m_workers[m_running].registers, &m_main);
            return true;
        }
        // Synchronous driver requests may depend on a worker consuming a queue
        // before the next main-loop iteration. Bound even infinite waits.
        const auto waits = m_mainWaits;
        if (waits >= 256U)
        {
            return false;
        }
        Poll();
        m_mainWaits = waits + 1U;
        return true;
    }

    Pool& m_pool;
    std::array<Worker, kMain> m_workers{};
    GbxXtensaIsaRegisters m_main{};
    std::uint32_t m_running{kMain};
    std::uint32_t m_mainWaits{};
};

extern "C" [[noreturn, gnu::used]] inline void GbxWifiRunWorker(WifiWorkers* workers) noexcept
{
    workers->Run();
}
inline hardware::realizations::Esp32S3WifiBlobBridge*
InitRadio(SystemPsramWorkspace& workspace, std::span<std::uint8_t> dma, WifiWorkers*& workers,
          kernel::architecture::isa::xtensa::XtensaInterruptRouter* router,
          hardware::realizations::Esp32S3WifiOsiAdapter& osi) noexcept
{
    using PoolT = hardware::realizations::Esp32S3WifiOsiPool;
    using BridgeT = hardware::realizations::Esp32S3WifiBlobBridge;
    using ExtT = hardware::realizations::Esp32S3WifiOsiExtended;
    constexpr std::size_t kWifiCtrlPoolBytes = 96U * 1024U;
    constexpr std::size_t kPoolOff = kWifiCtrlPoolBytes;
    constexpr std::size_t kBridgeOff = kPoolOff + ((sizeof(PoolT) + 31U) & ~std::size_t{31U});
    constexpr std::size_t kExtOff = kBridgeOff + ((sizeof(BridgeT) + 31U) & ~std::size_t{31U});
    constexpr auto kWorkersOff = kExtOff + ((sizeof(ExtT) + 31U) & ~std::size_t{31U});
    static_assert((kWorkersOff + sizeof(wifi_hooks::WifiWorkers)) <=
                      SystemPsramWorkspace::kWifiNetScratchBytes,
                  "Wi-Fi blob objects overflow wifiNetScratch");
    auto* ws = workspace.wifiNetScratch.data();
    auto* pool = new (ws + kPoolOff) PoolT();
    const std::span<std::uint8_t> ctrlSpan{ws, kWifiCtrlPoolBytes};
    if (pool->AttachBacking(dma, ctrlSpan).is_ok())
    {
        workers = new (ws + kWorkersOff) wifi_hooks::WifiWorkers(*pool);
        auto* ext = new (ws + kExtOff) ExtT(osi, nullptr, workers->Hooks(), pool);
        auto* radio = new (ws + kBridgeOff) BridgeT();
        hardware::realizations::BindWifiBlobOsiRuntime(ext, wifi_hooks::MakeIrqCallbacks(router));
        if (radio->Initialize(hardware::realizations::BuildDefaultWifiInitConfig()).is_ok())
        {
            return radio;
        }
        workers = nullptr;
    }
    return nullptr;
}
} // namespace gbx::system_image::wifi_hooks
#endif
