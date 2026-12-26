/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests (Host ASan/UBSan Verification Harness)
 * Module: TestStage1StorageClock
 * File:   Stage1VfsHarness.hpp
 *
 * Host RTC slow-memory simulator, Layer 1 <-> Layer 3 RTC bridge, and
 * Kernel VfsRouter <-> Layer 3 IStorageFileAdapter bridge.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Environment/SettingsBrokerService/WallClockManager.hpp"
#include "gbx/Environment/StorageMountService/StoragePersistenceCoordinator.hpp"
#include "gbx/Hardware/Realizations/Esp32S3RtcClock.hpp"
#include "gbx/Kernel/VirtualFileSystem/VfsRouter.hpp"

namespace gbx::stage1_test
{

class MockRtcPort final : public hardware::realizations::IRtcHardwarePort
{
public:
    [[nodiscard]] std::uint64_t ReadRtcCounterUs() const noexcept override { return m_rtcUs; }
    [[nodiscard]] foundation::Status ArmRtcWakeAlarmUs(std::uint64_t deltaUs) noexcept override
    {
        m_wakeArmed = true;
        m_armedDeltaUs = deltaUs;
        return foundation::Status::ok();
    }
    [[nodiscard]] foundation::Status CancelRtcWakeAlarm() noexcept override
    {
        m_wakeArmed = false;
        m_armedDeltaUs = 0ULL;
        return foundation::Status::ok();
    }
    [[nodiscard]] bool
    ReadSlowRecord(hardware::realizations::RtcSlowEpochRecord& outRec) const noexcept override
    {
        if (!m_hasSlowRecord)
        {
            return false;
        }
        outRec = m_slowRecord;
        return true;
    }
    [[nodiscard]] foundation::Status
    WriteSlowRecord(const hardware::realizations::RtcSlowEpochRecord& rec) noexcept override
    {
        m_slowRecord = rec;
        m_hasSlowRecord = true;
        return foundation::Status::ok();
    }

    void ClearSlowMemoryColdBoot() noexcept
    {
        m_hasSlowRecord = false;
        m_slowRecord = {};
        m_rtcUs = 0ULL;
    }

    std::uint64_t m_rtcUs{1'000'000ULL};
    bool m_wakeArmed{false};
    std::uint64_t m_armedDeltaUs{0ULL};
    bool m_hasSlowRecord{false};
    hardware::realizations::RtcSlowEpochRecord m_slowRecord{};
};

class RtcBridgeAdapter final : public environment::settings_broker_service::IRtcEpochAnchorPort,
                               public environment::settings_broker_service::IWakeTimerPort
{
public:
    explicit RtcBridgeAdapter(hardware::realizations::Esp32S3RtcClock& hwRtc) noexcept
        : m_hwRtc(hwRtc)
    {
    }

    [[nodiscard]] std::uint64_t ReadMonotonicRtcUs() const noexcept override
    {
        return m_hwRtc.ReadMonotonicRtcUs();
    }
    [[nodiscard]] foundation::Expected<environment::settings_broker_service::RtcPersistedAnchor>
    LoadRtcAnchor() const noexcept override
    {
        const auto rec = m_hwRtc.LoadEpochAnchor();
        if (!rec.has_value())
        {
            return foundation::unexpected(rec.error());
        }
        return environment::settings_broker_service::RtcPersistedAnchor{
            rec.value().anchorUnixSeconds, rec.value().anchorRtcUs, rec.value().tzOffsetSeconds,
            static_cast<api::system::TimeSyncSource>(rec.value().syncSourceRaw)};
    }
    [[nodiscard]] foundation::Status SaveRtcAnchor(
        const environment::settings_broker_service::RtcPersistedAnchor& anchor) noexcept override
    {
        return m_hwRtc.SaveEpochAnchor(anchor.anchorUnixSeconds, anchor.tzOffsetSeconds,
                                       static_cast<std::uint16_t>(anchor.syncSource));
    }
    [[nodiscard]] foundation::Status ArmWakeAfterUs(std::uint64_t deltaUs) noexcept override
    {
        return m_hwRtc.ArmWakeupAfterUs(deltaUs);
    }
    [[nodiscard]] foundation::Status CancelWake() noexcept override
    {
        return m_hwRtc.CancelWakeup();
    }

private:
    hardware::realizations::Esp32S3RtcClock& m_hwRtc;
};

class VfsFileAdapter final : public environment::storage_mount_service::IStorageFileAdapter
{
public:
    VfsFileAdapter(kernel::virtual_file_system::VfsRouter& router,
                   const kernel::messaging::CallerIdentity& caller) noexcept
        : m_router(router)
        , m_caller(caller)
    {
    }

    [[nodiscard]] foundation::Expected<std::size_t>
    ReadFile(std::string_view absolutePath, std::span<std::uint8_t> outBuffer) noexcept override
    {
        const auto fd = m_router.Open(absolutePath, GBX_OPEN_READ, m_caller);
        if (!fd.has_value())
        {
            return foundation::unexpected(fd.error());
        }
        const auto rd = m_router.Read(fd.value(), m_caller.processId, 0ULL, outBuffer);
        (void)m_router.Close(fd.value(), m_caller.processId);
        return rd;
    }

    [[nodiscard]] foundation::Status
    WriteFileAtomic(std::string_view absolutePath,
                    std::span<const std::uint8_t> data) noexcept override
    {
        return m_router.WriteFileAtomic(absolutePath, data, m_caller);
    }

    [[nodiscard]] foundation::Status DeleteFile(std::string_view absolutePath) noexcept override
    {
        return m_router.Unlink(absolutePath, m_caller);
    }

    [[nodiscard]] bool FileExists(std::string_view absolutePath) noexcept override
    {
        return m_router.Stat(absolutePath, m_caller).has_value();
    }

    [[nodiscard]] foundation::Status MakeDirectory(std::string_view absolutePath) noexcept override
    {
        return m_router.Mkdir(absolutePath, m_caller);
    }

    [[nodiscard]] foundation::Status SyncVolume(std::string_view mountRoot) noexcept override
    {
        return m_router.SyncMount(mountRoot, m_caller);
    }

    [[nodiscard]] foundation::Expected<environment::storage_mount_service::StorageVolumeGeometry>
    QueryVolumeGeometry(std::string_view mountRoot) noexcept override
    {
        const auto st = m_router.StatFs(mountRoot, m_caller);
        if (!st.has_value())
        {
            return foundation::unexpected(st.error());
        }
        return environment::storage_mount_service::StorageVolumeGeometry{
            st.value().totalBytes, st.value().freeBytes, st.value().blockSizeBytes,
            st.value().mediaGeneration};
    }

private:
    kernel::virtual_file_system::VfsRouter& m_router;
    kernel::messaging::CallerIdentity m_caller;
};

} // namespace gbx::stage1_test
