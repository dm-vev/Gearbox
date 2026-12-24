#pragma once

#include <cstdint>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::storage_mount_service
{

enum class MountState : std::uint8_t
{
    Unmounted = 0U,
    MountedReadWrite = 1U,
    MountedReadOnly = 2U,
    DrainingForEject = 3U,
    Ejected = 4U,
    Faulted = 5U,
};

enum class SpaceAlertLevel : std::uint8_t
{
    Normal = 0U,
    Low = 1U,
    Critical = 2U,
};

struct StorageMountConfig
{
    std::uint64_t lowFreeBytesThreshold{16ULL * 1024ULL * 1024ULL};
    std::uint64_t criticalFreeBytesThreshold{2ULL * 1024ULL * 1024ULL};
    std::uint32_t maxWriteErrorsBeforeReadOnly{3U};
};

struct VolumeSnapshot
{
    MountState state{MountState::Unmounted};
    SpaceAlertLevel spaceAlert{SpaceAlertLevel::Normal};
    std::uint64_t generation{0ULL};
    std::uint64_t totalBytes{0ULL};
    std::uint64_t freeBytes{0ULL};
    std::uint32_t openHandles{0U};
    std::uint32_t dirtyWriters{0U};
    std::uint32_t writeErrorCount{0U};
    bool safeToEject{false};
};

// Mount/unmount state machine with safe SD eject gating, read-only fallback on
// repeated write faults, and free-space threshold alerting.
class StorageMountBroker
{
public:
    explicit StorageMountBroker(StorageMountConfig config = {}) noexcept;

    [[nodiscard]] foundation::Status Mount(std::uint64_t totalBytes, std::uint64_t freeBytes,
                                           bool requestReadOnly = false) noexcept;
    [[nodiscard]] foundation::Status AcquireHandle(bool isWriter) noexcept;
    [[nodiscard]] foundation::Status ReleaseHandle(bool isWriter) noexcept;
    [[nodiscard]] foundation::Status UpdateFreeSpace(std::uint64_t freeBytes) noexcept;

    // Returns true if error threshold triggered a transition into MountedReadOnly.
    [[nodiscard]] foundation::Expected<bool> RecordWriteError() noexcept;

    [[nodiscard]] foundation::Status BeginSafeEject() noexcept;
    [[nodiscard]] foundation::Status CancelEject() noexcept;
    [[nodiscard]] foundation::Status CompleteSafeEject() noexcept;
    [[nodiscard]] foundation::Status Unmount() noexcept;
    [[nodiscard]] foundation::Status ForceSurpriseRemoval() noexcept;
    [[nodiscard]] foundation::Status ReportHardwareFault() noexcept;

    [[nodiscard]] MountState State() const noexcept { return m_state; }
    [[nodiscard]] SpaceAlertLevel SpaceAlert() const noexcept { return m_spaceAlert; }
    [[nodiscard]] bool IsMounted() const noexcept;
    [[nodiscard]] bool CanWrite() const noexcept { return m_state == MountState::MountedReadWrite; }
    [[nodiscard]] bool CanSafelyEject() const noexcept;
    [[nodiscard]] VolumeSnapshot Snapshot() const noexcept;
    [[nodiscard]] std::uint32_t SnapshotChecksum() const noexcept;

private:
    [[nodiscard]] SpaceAlertLevel EvaluateSpaceAlert(std::uint64_t freeBytes) const noexcept;
    void ResetVolumeCounters() noexcept;

    StorageMountConfig m_config{};
    MountState m_state{MountState::Unmounted};
    SpaceAlertLevel m_spaceAlert{SpaceAlertLevel::Normal};
    std::uint64_t m_generation{0ULL};
    std::uint64_t m_totalBytes{0ULL};
    std::uint64_t m_freeBytes{0ULL};
    std::uint32_t m_openHandles{0U};
    std::uint32_t m_dirtyWriters{0U};
    std::uint32_t m_writeErrorCount{0U};
    bool m_readOnlyLocked{false};
};

} // namespace gbx::environment::storage_mount_service
