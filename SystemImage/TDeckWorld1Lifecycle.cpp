// System image — keep each gate attached to its own process for the whole call.
#include "TDeckDaemonExecutor.hpp"

namespace gbx::system_image
{
namespace
{
// Core 0 owns gate publication and retirement. A copied table must never select a new
// process just because it reused the same executor slot. Tokens are opaque, never dereferenced.
struct GateBinding
{
    void* token{};
    void* slot{};
};
std::array<GateBinding, TDeckDaemonExecutor::kMaxAppSlots> bindings{};
std::uintptr_t nextToken{1};
constexpr std::array<std::string_view, TDeckDaemonExecutor::kDaemonCount> kUnits{
    "init_watchd", "storaged", "settingsd", "powerd", "notifyd", "pkgd",   "imed",
    "audiod",      "navd",     "meshd",     "netd",   "syncd",   "vaultd", "compositor"};
auto Builtins(void* ctx) noexcept
{
    return static_cast<TDeckLiveServices*>(ctx)->BuiltInServices();
}
std::string_view Unit(DaemonId id) noexcept
{
    return kUnits[static_cast<std::size_t>(id)];
}
} // namespace
void* TDeckDaemonExecutor::RegisterGate(GateSlotState& gate) noexcept
{
    for (auto& binding : bindings)
    {
        if (binding.slot || !nextToken)
            continue;
        binding = {reinterpret_cast<void*>(nextToken++), &gate};
        return binding.token;
    }
    return nullptr;
}
void TDeckDaemonExecutor::RevokeGate(GateSlotState& gate) noexcept
{
    for (auto& binding : bindings)
        if (binding.slot == &gate)
            binding = {};
    gate = {};
}
TDeckDaemonExecutor::GateSlotState* TDeckDaemonExecutor::ResolveGate(void* token) noexcept
{
    for (const auto& binding : bindings)
        if (binding.token == token)
            return static_cast<GateSlotState*>(binding.slot);
    return nullptr;
}
void TDeckDaemonExecutor::BindProductionServices() noexcept
{
    constexpr std::size_t bytes = kernel::memory::PsramPoolManager::kPageSizeBytes;
    static_assert(sizeof(TDeckWorld1) + 1024U < bytes);
    if (!m_world)
    {
        auto& pool = m_kernel.PsramPool();
        auto arena = pool.AllocateProcessArena(kRuntimeOwner, bytes, 0, true);
        if (!arena)
            return;
        auto* storage = (*arena)->Allocate(sizeof(TDeckWorld1), alignof(TDeckWorld1));
        if (!storage)
        {
            (void)pool.ReleaseProcessArena(kRuntimeOwner, true);
            return;
        }
        m_world = new (storage) TDeckWorld1(m_storageClock);
    }
    m_kernel.SetProcessReaper(this,
                              [](void* ctx, GbxProcessId pid) noexcept
                              {
                                  auto& executor = *static_cast<TDeckDaemonExecutor*>(ctx);
                                  if (!executor.m_services.ImageLoader().FindLoaded(pid))
                                      return false;
                                  executor.Exit(pid);
                                  return true;
                              });
    SetSyscallBackend({nullptr, &DispatchWorld1});
    SetInImageHooks({&m_services, [](void* ctx, DaemonId id, std::uint64_t) noexcept
                     { return Builtins(ctx).startDaemon(ctx, Unit(id), {}); },
                     [](void* ctx, DaemonId id) noexcept
                     { return Builtins(ctx).stopDaemon(ctx, Unit(id)); },
                     [](void* ctx, DaemonId id, std::uint64_t) noexcept
                     { return Builtins(ctx).pollHeartbeat(ctx, Unit(id)); }});
}
GbxStatus TDeckDaemonExecutor::DispatchWorld1(void* context, const GbxSystemCallFrame* frame,
                                              std::uintptr_t* low, std::uintptr_t* high) noexcept
{
    auto& gate = *static_cast<GateSlotState*>(context);
    return gate.executor->m_world->Invoke(*gate.session, *frame, low, high).raw();
}
void TDeckDaemonExecutor::Retire(GbxProcessId pid) noexcept
{
    if (!pid)
        return;
    auto revoke = [pid](auto& slot)
    {
        if (slot.gate.caller.processId == pid)
        {
            RevokeGate(slot.gate);
            slot.syscallTable = {};
        }
    };
    for (auto& slot : m_apps)
        revoke(slot);
    for (auto& slot : m_daemons)
        revoke(slot);
    m_world->Finish(pid);
    (void)m_kernel.Ipc().CleanupProcess(pid);
    m_services.ImageLoader().TeardownProcess(pid);
}
void TDeckDaemonExecutor::Exit(GbxProcessId pid) noexcept
{
    for (auto& d : m_daemons)
        if (d.snap.processId == pid)
        {
            (void)StopDaemon(CanonicalDaemonName(d.snap.id));
            return;
        }
    // A fault during entry precedes publication of the app or daemon snapshot.
    if (!KillApplication(pid) && m_services.ImageLoader().FindLoaded(pid))
        Retire(pid);
}
TDeckDaemonExecutor::~TDeckDaemonExecutor() noexcept
{
    for (auto& slot : m_apps)
        if (slot.snap.processId)
            Retire(slot.snap.processId);
    for (auto& slot : m_daemons)
        if (slot.snap.mode != DaemonExecMode::Stopped)
            (void)StopDaemon(CanonicalDaemonName(slot.snap.id));
    if (m_world)
    {
        m_kernel.SetProcessReaper(nullptr, nullptr);
        m_world->~TDeckWorld1();
        (void)m_kernel.PsramPool().ReleaseProcessArena(kRuntimeOwner, true);
    }
}
} // namespace gbx::system_image
