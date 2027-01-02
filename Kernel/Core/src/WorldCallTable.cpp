// Layer 1 — C ABI dispatch adapter.
#include "gbx/Kernel/Core/WorldCallGate.hpp"
extern "C"
{
    typedef struct GbxCallGateDispatchHandlers
    {
        void* handlerContext;
        GbxCallGateInvokeFn coreClockHandler;
        GbxCallGateInvokeFn entropyCryptoHandler;
        GbxCallGateInvokeFn syncHandler;
        GbxCallGateInvokeFn memoryHandler;
        GbxCallGateInvokeFn processHandler;
        GbxCallGateInvokeFn ipcHandler;
        GbxCallGateInvokeFn vfsHandler;
        GbxCallGateInvokeFn audioHandler;
        GbxCallGateInvokeFn displayHandler;
        GbxCallGateInvokeFn inputHandler;
    } GbxCallGateDispatchHandlers;

    typedef struct GbxCallGateRuntimeState
    {
        gbx::kernel::core::WorldCallGate gate{};
        gbx::kernel::core::CallerContext caller{};
        GbxCallGateDispatchHandlers handlers{};
    } GbxCallGateRuntimeState;

    static GbxCallGateRuntimeState g_defaultGateState{};

    static GbxCallGateInvokeFn SelectDomainHandler(const GbxCallGateDispatchHandlers& h,
                                                   const GbxSystemCallFrame& frame) noexcept
    {
        const auto sc = static_cast<GbxSystemCallNumber>(frame.syscall_number);
        if (sc == GBX_SYSCALL_ENTROPY_READ)
        {
            return (h.entropyCryptoHandler != nullptr) ? h.entropyCryptoHandler
                                                       : h.coreClockHandler;
        }
        if (sc == GBX_SYSCALL_VFS_IOCTL)
        {
            const std::uint32_t devTag = (frame.flags >> 28U) & 0x0FU;
            if (devTag == 1U && h.displayHandler != nullptr)
            {
                return h.displayHandler;
            }
            if (devTag == 2U && h.inputHandler != nullptr)
            {
                return h.inputHandler;
            }
            if (devTag == 3U && h.audioHandler != nullptr)
            {
                return h.audioHandler;
            }
            if (devTag == 4U && h.entropyCryptoHandler != nullptr)
            {
                return h.entropyCryptoHandler;
            }
        }
        switch (gbx_syscall_extract_domain(frame.syscall_number))
        {
        case GBX_SYSCALL_DOMAIN_CORE:
            return h.coreClockHandler;
        case GBX_SYSCALL_DOMAIN_SYNCHRONIZATION:
            return h.syncHandler;
        case GBX_SYSCALL_DOMAIN_MEMORY_MANAGEMENT:
            return h.memoryHandler;
        case GBX_SYSCALL_DOMAIN_PROCESS_MANAGEMENT:
            return h.processHandler;
        case GBX_SYSCALL_DOMAIN_MESSAGING:
            return h.ipcHandler;
        case GBX_SYSCALL_DOMAIN_VIRTUAL_FILE_SYSTEM:
            return h.vfsHandler;
        case GBX_SYSCALL_DOMAIN_COUNT:
            return nullptr;
        }
        return nullptr;
    }

    GbxStatus GbxWorldCallGateInvoke(void* gateContext, const GbxSystemCallFrame* frame,
                                     std::uintptr_t* outValue0, std::uintptr_t* outValue1) noexcept
    {
        if (frame == nullptr)
        {
            return static_cast<GbxStatus>(gbx::foundation::StatusCode::InvalidArgument);
        }
        auto* state = (gateContext != nullptr) ? static_cast<GbxCallGateRuntimeState*>(gateContext)
                                               : &g_defaultGateState;
        GbxCallGateInvokeFn handler = SelectDomainHandler(state->handlers, *frame);
        if (handler == nullptr)
        {
            const gbx::foundation::Status auth = state->gate.AuthorizeCall(state->caller, *frame);
            return auth.is_ok() ? static_cast<GbxStatus>(gbx::foundation::StatusCode::NotSupported)
                                : auth.raw();
        }
        return state->gate
            .DispatchCall(state->caller, *frame, handler, state->handlers.handlerContext, outValue0,
                          outValue1)
            .raw();
    }

    void GbxWorldCallGateConfigure(GbxProcessId processId, GbxThreadId threadId,
                                   std::uint8_t isWorld0, GbxCapabilityMask capabilities,
                                   const GbxCallGateDispatchHandlers* handlers) noexcept
    {
        g_defaultGateState.gate = gbx::kernel::core::WorldCallGate{};
        g_defaultGateState.caller = gbx::kernel::core::CallerContext{
            processId, threadId,
            (isWorld0 != 0U) ? gbx::kernel::core::ExecutionWorld::kWorld0Kernel
                             : gbx::kernel::core::ExecutionWorld::kWorld1User,
            capabilities};
        g_defaultGateState.handlers =
            (handlers != nullptr) ? *handlers : GbxCallGateDispatchHandlers{};
    }

    GbxSystemCallTableV1 GbxWorldCallGateMakeTableV1(void) noexcept
    {
        return GbxSystemCallTableV1{
            static_cast<std::uint32_t>(sizeof(GbxSystemCallTableV1)),
            GbxAbiVersion{GBX_ABI_VERSION_MAJOR, GBX_ABI_VERSION_MINOR, GBX_ABI_VERSION_PATCH, 0U},
            &g_defaultGateState, &GbxWorldCallGateInvoke};
    }

    std::uint64_t GbxWorldCallGateDispatchedCount(void) noexcept
    {
        return g_defaultGateState.gate.Stats().dispatchedCalls;
    }

    std::uint64_t GbxWorldCallGateDeniedCount(void) noexcept
    {
        return g_defaultGateState.gate.Stats().deniedCalls;
    }
} // extern "C"
