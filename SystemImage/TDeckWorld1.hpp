// System image — bounded runtime state in the PSRAM-resident executor.
#pragma once
#include "gbx/Api/Ipc/Channel.hpp"
#include "gbx/Api/Ipc/Pulse.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Kernel/Abi/Core/SystemCallGate.h"
#include "gbx/Kernel/ImageLoader/GbxImageLoader.hpp"
#include "gbx/Kernel/ProcessManagement/HandleTable.hpp"
#include "gbx/Kernel/VirtualFileSystem/VfsRouter.hpp"
#include <array>
#include <optional>

namespace gbx::system_image
{
class TDeckStorageClock;
using World1Table = kernel::process::HandleTable;
using World1Frame = GbxSystemCallFrame;

struct World1Session
{
    kernel::messaging::CallerIdentity identity{};
    World1Table handles{};
    bool exiting{};
    std::int32_t exitCode{};
    const kernel::loader::LoadedGbxInstance* image{};
    template <class T>
    [[nodiscard]] T* Buffer(std::uintptr_t address, std::size_t count = 1U) const noexcept
    {
        if (!image || !image->active || image->processId != identity.processId || !address ||
            address % alignof(T) || count > SIZE_MAX / sizeof(T))
            return nullptr;
        const auto fits = [&](std::uintptr_t base, std::size_t length)
        {
            return address >= base && address - base <= length &&
                   count * sizeof(T) <= length - (address - base);
        };
        if (fits(image->stackBase, image->stackBytes))
            return reinterpret_cast<T*>(address);
        for (const auto range : image->writable)
            if (fits(reinterpret_cast<std::uintptr_t>(range.data()), range.size()))
                return reinterpret_cast<T*>(address);
        return nullptr;
    }
};

struct World1Object final : kernel::process::KernelObject
{
    World1Object(GbxKernelObjectId id, GbxObjectType type, GbxProcessId pid) noexcept
        : KernelObject(id, type)
        , owner(pid)
    {
    }
    void destroy_self() noexcept override;
    GbxProcessId owner{};
    std::optional<World1Object>* slot{};
    World1Object* peer{};
    kernel::virtual_file_system::VfsRouter* router{};
    kernel::virtual_file_system::VfsDescriptor fd{};
    std::uint64_t cursor{}, limit{};
    api::ipc::MessageHeader header{};
    api::ipc::ChannelStats stats{};
    std::array<std::uint8_t, 256> bytes{};
    foundation::StaticString<255> path{};
};

class TDeckWorld1
{
public:
    explicit TDeckWorld1(TDeckStorageClock& clock) noexcept
        : m_clock(clock)
    {
    }
    World1Session* Start(const kernel::loader::LoadedGbxInstance& image,
                         const GbxCapabilityProfile& profile) noexcept;
    [[nodiscard]] std::size_t ObjectCount() const noexcept;
    [[nodiscard]] std::size_t HandleCount() const noexcept;
    void Finish(GbxProcessId pid) noexcept;
    [[nodiscard]] foundation::Status Invoke(World1Session& session, const World1Frame& frame,
                                            std::uintptr_t* low, std::uintptr_t* high) noexcept;
    [[nodiscard]] foundation::Status Clock(const World1Frame& frame, std::uintptr_t* low,
                                           std::uintptr_t* high) noexcept;

private:
    using ObjectRef = foundation::ReferencePointer<kernel::process::KernelObject>;
    ObjectRef Create(World1Session& session, GbxObjectType type) noexcept;
    [[nodiscard]] foundation::Status Open(World1Session& session, const World1Frame& frame,
                                          std::uintptr_t* low) noexcept;
    [[nodiscard]] foundation::Status Files(World1Session& session, const World1Frame& frame,
                                           std::uintptr_t* low, std::uintptr_t* high) noexcept;
    [[nodiscard]] foundation::Status Pair(World1Session& session, GbxObjectType type,
                                          std::uint32_t maxBytes, std::uintptr_t* low,
                                          std::uintptr_t* high) noexcept;
    [[nodiscard]] foundation::Status Messages(World1Session& session, const World1Frame& frame,
                                              std::uintptr_t* low, std::uintptr_t* high) noexcept;
    [[nodiscard]] foundation::Status Synchronize(World1Session& session, const World1Frame& frame,
                                                 std::uintptr_t* low,
                                                 std::uintptr_t* high) noexcept;
    TDeckStorageClock& m_clock;
    std::uint32_t m_nextId{1U};
    std::array<std::optional<World1Object>, 16> m_objects{};
    std::array<World1Session, 8> m_sessions{};
};
} // namespace gbx::system_image
