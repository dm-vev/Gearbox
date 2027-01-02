/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckDaemonExecutor.hpp
 *
 * Real World1 daemon executor and `.gbx` application lifecycle manager:
 *   - Per-daemon start/stop/heartbeat hooks for all 14 OS daemons
 *   - External `/flash/daemons/<name>.gbx` and `/sd/daemons/<name>.gbx` loading
 *     via `GbxImageLoader` with clean fallback to live in-image controllers
 *   - Tick-driven monotonic heartbeat timestamps (zero static bool arrays)
 *   - `LaunchGbxApplication()` searching `/sd/apps/` and `/flash/apps/`,
 *     loading via `GbxImageLoader::LoadFromSd()` + `HybridXipMmu` +
 *     `PsramPoolManager`, binding per-slot `WorldCallGate` tables, LRU
 *     eviction on PSRAM or slot pressure, and suspend/resume/kill control
 *
 * Invariants:
 *   - Zero dynamic heap allocation, zero exceptions, zero RTTI.
 *   - Large staging buffers live strictly in caller-supplied PSRAM scratch.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "TDeckKernelRuntime.hpp"
#include "TDeckLiveServices.hpp"
#include "TDeckStorageClock.hpp"
#include "TDeckWorld1.hpp"
#include "gbx/Environment/InitSupervisor/LiveDaemonSupervisor.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/SystemCallGate.h"
#include "gbx/Kernel/Core/WorldCallGate.hpp"
#include "gbx/Kernel/ImageLoader/GbxImageLoader.hpp"

namespace gbx::system_image
{

/// @brief Canonical identifiers for all 14 Gearbox6 OS daemons.
enum class DaemonId : std::uint8_t
{
    Init = 0,
    StorageMount = 1,
    SettingsBroker = 2,
    PowerProfile = 3,
    NotificationCenter = 4,
    PackageRegistry = 5,
    InputMethod = 6,
    AudioMixer = 7,
    Navigation = 8,
    MeshRadio = 9,
    NetworkManager = 10,
    CompanionSync = 11,
    SecurityVault = 12,
    DisplayCompositor = 13,
};

/// @brief Execution backing mode for a single supervised daemon slot.
enum class DaemonExecMode : std::uint8_t
{
    Stopped = 0,
    ExternalGbx = 1,
    InImageService = 2,
};

/// @brief Lifecycle state for a World1 `.gbx` application slot.
enum class AppSlotState : std::uint8_t
{
    Empty = 0,
    Running = 1,
    Suspended = 2,
};

/// @brief Optional platform hooks binding live in-image service controllers.
struct InImageServiceHooks
{
    void* context{nullptr};
    foundation::Status (*startService)(void* ctx, DaemonId id,
                                       std::uint64_t nowMs) noexcept {nullptr};
    foundation::Status (*stopService)(void* ctx, DaemonId id) noexcept {nullptr};
    bool (*pollService)(void* ctx, DaemonId id, std::uint64_t nowMs) noexcept {nullptr};
};

/// @brief Optional platform syscall handler bridged through per-slot `WorldCallGate`.
struct World1SyscallBackend
{
    void* context{nullptr};
    GbxCallGateInvokeFn invoke{nullptr};
};

/// @brief Read-only diagnostic snapshot for one of the 14 OS daemons.
struct DaemonSlotSnapshot
{
    DaemonId id{DaemonId::Init};
    DaemonExecMode mode{DaemonExecMode::Stopped};
    GbxProcessId processId{0U};
    std::uint64_t startTimestampMs{0ULL};
    std::uint64_t lastHeartbeatMs{0ULL};
    std::uint32_t heartbeatCount{0U};
    std::uint32_t restartCount{0U};
    std::uint32_t missedHeartbeats{0U};
    std::uint64_t contentHash64{0ULL};
    std::uintptr_t entryAddress{0U};
    GbxCapabilityMask effectiveCapabilities{GBX_CAP_NONE};
    foundation::StaticString<64U> loadedPath{};
};

/// @brief Read-only lifecycle snapshot for a World1 `.gbx` application slot.
struct AppSlotSnapshot
{
    GbxProcessId processId{0U};
    AppSlotState state{AppSlotState::Empty};
    foundation::StaticString<31U> appId{};
    foundation::StaticString<64U> imagePath{};
    std::uint64_t launchedAtMs{0ULL};
    std::uint64_t lastActiveMs{0ULL};
    std::uint64_t contentHash64{0ULL};
    std::uintptr_t entryAddress{0U};
    std::size_t psramBytes{0U};
    GbxCapabilityMask effectiveCapabilities{GBX_CAP_NONE};
    std::int32_t lastExitCode{0};
    bool pinned{false};
};

/// @brief Aggregate telemetry for daemon execution and World1 app lifecycle.
struct DaemonExecutorStats
{
    std::size_t daemonsRunning{0U};
    std::size_t externalDaemons{0U};
    std::size_t inImageDaemons{0U};
    std::size_t openHandles{};
    std::size_t liveObjects{};
    std::size_t appsRunning{0U};
    std::size_t appsSuspended{0U};
    std::uint32_t externalLoadFailures{0U};
    std::uint32_t lruEvictions{0U};
    std::uint32_t appLaunchCount{0U};
};

/// @brief Executes all 14 OS daemons and manages isolated World1 `.gbx` applications.
class TDeckDaemonExecutor
{
public:
    static constexpr std::size_t kDaemonCount = 14U;
    static constexpr std::size_t kMaxAppSlots = kernel::loader::GbxImageLoader::kMaxLoadedApps;
    static constexpr std::uint32_t kDefaultHeartbeatTimeoutMs = 5000U;
    static constexpr std::size_t kManifestScratchBytes =
        kernel::loader::GbxImageLoader::kManifestScratchBytes;

    TDeckDaemonExecutor(TDeckKernelRuntime& kernel, TDeckStorageClock& storageClock,
                        TDeckLiveServices& services,
                        std::span<std::uint8_t> loaderScratch) noexcept;
    TDeckDaemonExecutor(const TDeckDaemonExecutor&) = delete;
    TDeckDaemonExecutor& operator=(const TDeckDaemonExecutor&) = delete;

    ~TDeckDaemonExecutor() noexcept;
    void BindProductionServices() noexcept;
    [[nodiscard]] bool HasSyscallBackend() const noexcept
    {
        return m_syscallBackend.invoke != nullptr;
    }
    void SetInImageHooks(const InImageServiceHooks& hooks) noexcept { m_inImageHooks = hooks; }
    void SetSyscallBackend(const World1SyscallBackend& backend) noexcept
    {
        m_syscallBackend = backend;
    }
    void SetAppLaunchTrampoline(kernel::loader::AppLaunchFn fn) noexcept { m_appTrampoline = fn; }
    void SetAppCapabilityCeiling(GbxCapabilityMask ceiling) noexcept { m_appCapCeiling = ceiling; }
    void SetHeartbeatTimeoutMs(std::uint32_t timeoutMs) noexcept
    {
        m_heartbeatTimeoutMs = (timeoutMs == 0U) ? kDefaultHeartbeatTimeoutMs : timeoutMs;
    }

    [[nodiscard]] static bool ResolveDaemonId(std::string_view name, DaemonId& outId) noexcept;
    [[nodiscard]] static std::string_view CanonicalDaemonName(DaemonId id) noexcept;
    [[nodiscard]] environment::init_supervisor::DaemonIpcCallbacks
    MakeSupervisorCallbacks() noexcept;

    [[nodiscard]] foundation::Status StartDaemon(std::string_view name, std::string_view binaryPath,
                                                 std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status StopDaemon(std::string_view name) noexcept;
    void TickHeartbeats(std::uint64_t nowMs) noexcept;
    [[nodiscard]] bool PollHeartbeat(std::string_view name, std::uint64_t nowMs) const noexcept;
    [[nodiscard]] foundation::Status RecordHeartbeat(DaemonId id, std::uint64_t nowMs) noexcept;

    [[nodiscard]] foundation::Expected<AppSlotSnapshot>
    LaunchGbxApplication(std::string_view appId, std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status SuspendApplication(GbxProcessId processId,
                                                        std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Expected<AppSlotSnapshot>
    ResumeApplication(GbxProcessId processId, std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status KillApplication(GbxProcessId processId) noexcept;
    void TouchApplication(GbxProcessId processId, std::uint64_t nowMs) noexcept;
    void SetApplicationPinned(GbxProcessId processId, bool pinned) noexcept;

    [[nodiscard]] const AppSlotSnapshot* ApplicationAt(std::size_t index) const noexcept
    {
        return index < m_apps.size() ? &m_apps[index].snap : nullptr;
    }
    [[nodiscard]] foundation::Expected<DaemonSlotSnapshot> QueryDaemon(DaemonId id) const noexcept;
    [[nodiscard]] foundation::Expected<AppSlotSnapshot>
    QueryApplication(GbxProcessId processId) const noexcept;
    [[nodiscard]] DaemonExecutorStats Stats() const noexcept;

private:
    struct GateSlotState
    {
        TDeckDaemonExecutor* executor{nullptr};
        kernel::core::WorldCallGate callGate{};
        kernel::core::CallerContext caller{};
        World1Session* session{};
        bool launching{};
        bool suspended{};
    };

    struct DaemonSlot
    {
        DaemonSlotSnapshot snap{};
        GateSlotState gate{};
        GbxSystemCallTableV1 syscallTable{};
    };

    struct World1AppSlot
    {
        AppSlotSnapshot snap{};
        GateSlotState gate{};
        GbxSystemCallTableV1 syscallTable{};
    };

    struct StorageReadContext
    {
        TDeckDaemonExecutor* self{nullptr};
        foundation::StaticString<64U> gbxPath{};
        foundation::StaticString<64U> manifestPath{};
        foundation::StaticString<31U> appId{};
    };

    static void* RegisterGate(GateSlotState& gate) noexcept;
    static void RevokeGate(GateSlotState& gate) noexcept;
    static GateSlotState* ResolveGate(void* token) noexcept;
    static GbxStatus DispatchWorld1(void*, const GbxSystemCallFrame*, std::uintptr_t*,
                                    std::uintptr_t*) noexcept;
    void Retire(GbxProcessId pid) noexcept;
    void Exit(GbxProcessId pid) noexcept;
    static GbxStatus HookSlotSyscall(void* ctx, const GbxSystemCallFrame* frame,
                                     std::uintptr_t* outValue0, std::uintptr_t* outValue1) noexcept;
    [[nodiscard]] static foundation::Expected<std::size_t>
    HookReadImage(void* ctx, std::string_view path, std::span<std::uint8_t> outBuffer) noexcept;

    [[nodiscard]] kernel::memory::StateSnapshotCallbacks SnapshotHooks() noexcept;
    [[nodiscard]] bool FileExistsAt(std::string_view path) const noexcept;
    [[nodiscard]] foundation::Expected<std::size_t>
    ReadFileAt(std::string_view path, std::span<std::uint8_t> dst) const noexcept;
    [[nodiscard]] bool IsDaemonAlive(const DaemonSlotSnapshot& snap,
                                     std::uint64_t nowMs) const noexcept;
    [[nodiscard]] std::size_t FindAppSlot(GbxProcessId processId) const noexcept;
    [[nodiscard]] GbxProcessId AllocateAppPid() noexcept;
    [[nodiscard]] bool ResolveCandidate(std::string_view root, std::string_view id,
                                        StorageReadContext& outCtx) const noexcept;
    [[nodiscard]] foundation::Expected<kernel::loader::LoadedGbxInstance>
    LoadIntoSlot(std::string_view id, GbxProcessId pid, const StorageReadContext& readCtx,
                 GbxCapabilityMask ceiling, GateSlotState& gate, GbxSystemCallTableV1& outTable,
                 std::int32_t& outExitCode, std::uint64_t nowMs) noexcept;
    [[nodiscard]] std::size_t FindLruApp(bool freeSlot) const noexcept;
    [[nodiscard]] bool EvictLruApp(std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Expected<AppSlotSnapshot>
    CommitAppLaunch(World1AppSlot& slot, std::string_view appId, const StorageReadContext& readCtx,
                    std::uint64_t nowMs) noexcept;
    [[nodiscard]] GbxSystemCallTableV1 InitGate(GateSlotState& gate, GbxProcessId pid,
                                                GbxCapabilityMask caps) noexcept;

    TDeckKernelRuntime& m_kernel;
    TDeckStorageClock& m_storageClock;
    TDeckLiveServices& m_services;
    std::span<std::uint8_t> m_loaderScratch{};
    InImageServiceHooks m_inImageHooks{};
    World1SyscallBackend m_syscallBackend{};
    static constexpr GbxProcessId kRuntimeOwner = 2U;
    TDeckWorld1* m_world{};
    kernel::loader::AppLaunchFn m_appTrampoline{nullptr};
    std::array<DaemonSlot, kDaemonCount> m_daemons{};
    std::array<World1AppSlot, kMaxAppSlots> m_apps{};
    GbxCapabilityMask m_appCapCeiling{GBX_CAP_VFS_READ | GBX_CAP_VFS_WRITE |
                                      GBX_CAP_IPC_ENDPOINT_CONNECT | GBX_CAP_MEMORY_MAP_EXECUTABLE |
                                      GBX_CAP_USER_SERVICE_MASK};
    std::uint32_t m_heartbeatTimeoutMs{kDefaultHeartbeatTimeoutMs};
    std::uint64_t m_lastTickMs{0ULL};
    GbxProcessId m_nextAppPid{300U};
    std::uint32_t m_externalLoadFailures{0U};
    std::uint32_t m_lruEvictions{0U};
    std::uint32_t m_appLaunchCount{0U};
};

} // namespace gbx::system_image
