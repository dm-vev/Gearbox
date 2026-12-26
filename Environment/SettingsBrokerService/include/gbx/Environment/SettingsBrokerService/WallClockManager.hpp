/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment (World1 System Services)
 * Module: GbxEnvironment (SettingsBrokerService)
 * File:   WallClockManager.hpp
 *
 * Authoritative wall-clock, timezone, NTP/GPS time synchronization, alarm
 * schedule, calendar reminder, and RTC wakeup timer manager persisting epoch
 * anchors to both RTC slow memory and `/flash/clock/wallclock.gbx`.
 *
 * Invariants:
 *   - Strict Layer 3 isolation: interacts with hardware RTC only through
 *     `IRtcEpochAnchorPort` and `IWakeTimerPort` callbacks.
 *   - Warm reboot restores exact elapsed UTC seconds from RTC slow memory;
 *     cold power loss restores last persisted epoch, timezone, alarms, and
 *     reminders from `/flash/clock/wallclock.gbx`.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/TimeZone.hpp"
#include "gbx/Environment/StorageMountService/StoragePersistenceCoordinator.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::settings_broker_service
{

struct RtcPersistedAnchor
{
    std::int64_t anchorUnixSeconds{0LL};
    std::uint64_t anchorRtcUs{0ULL};
    std::int32_t tzOffsetSeconds{0};
    api::system::TimeSyncSource syncSource{api::system::TimeSyncSource::Unsynced};
};

/// @brief Layer 3 hook for hardware RTC monotonic ticks and slow-memory epoch storage.
class IRtcEpochAnchorPort
{
public:
    virtual ~IRtcEpochAnchorPort() = default;

    [[nodiscard]] virtual std::uint64_t ReadMonotonicRtcUs() const noexcept = 0;
    [[nodiscard]] virtual foundation::Expected<RtcPersistedAnchor>
    LoadRtcAnchor() const noexcept = 0;
    [[nodiscard]] virtual foundation::Status
    SaveRtcAnchor(const RtcPersistedAnchor& anchor) noexcept = 0;
};

/// @brief Layer 3 hook for registering the next hardware RTC sleep wakeup deadline.
class IWakeTimerPort
{
public:
    virtual ~IWakeTimerPort() = default;

    [[nodiscard]] virtual foundation::Status ArmWakeAfterUs(std::uint64_t deltaUs) noexcept = 0;
    [[nodiscard]] virtual foundation::Status CancelWake() noexcept = 0;
};

struct AlarmSchedule
{
    bool occupied{false};
    bool enabled{false};
    std::uint16_t id{0U};
    std::uint8_t hour{7U};
    std::uint8_t minute{0U};
    std::uint8_t weekdayMask{0x7FU}; // bit 0=Sun .. bit 6=Sat; 0 = one-shot
    std::int64_t lastFiredDayIndex{-1LL};
    std::int64_t snoozeUntilUnixSec{0LL};
    foundation::StaticString<32U> label{};
};

struct CalendarReminder
{
    bool occupied{false};
    bool enabled{false};
    bool fired{false};
    std::uint16_t id{0U};
    std::int64_t triggerUnixSeconds{0LL};
    foundation::StaticString<40U> title{};
};

enum class DueClockEventKind : std::uint8_t
{
    Alarm = 1U,
    CalendarReminder = 2U,
};

struct DueClockEvent
{
    DueClockEventKind kind{DueClockEventKind::Alarm};
    std::uint16_t itemId{0U};
    std::int64_t triggeredAtUnixSec{0LL};
    foundation::StaticString<40U> title{};
};

/// @brief Real wall clock, NTP/GPS sync, alarm/reminder scheduler, and wake timer coordinator.
class WallClockManager
{
public:
    static constexpr std::size_t kMaxAlarms = 8U;
    static constexpr std::size_t kMaxReminders = 12U;
    static constexpr std::uint32_t kCheckpointMagic = 0x434C4F4BU; // "CLOK"
    static constexpr std::uint32_t kSchemaVersion = 1U;
    static constexpr std::int64_t kMinValidSyncUnixSec = 1577836800LL; // 2020-01-01T00:00:00Z
    static constexpr std::string_view kClockFlashRelPath = "clock/wallclock.gbx";

    WallClockManager() noexcept = default;

    [[nodiscard]] foundation::Status
    BootRestore(storage_mount_service::StoragePersistenceCoordinator& storage,
                IRtcEpochAnchorPort* rtcPort) noexcept;

    [[nodiscard]] foundation::Status
    PersistState(storage_mount_service::StoragePersistenceCoordinator& storage,
                 IRtcEpochAnchorPort* rtcPort) const noexcept;

    [[nodiscard]] api::system::UtcTimestamp
    NowUtc(const IRtcEpochAnchorPort* rtcPort) const noexcept;
    [[nodiscard]] api::system::CivilDateTime
    NowLocal(const IRtcEpochAnchorPort* rtcPort) const noexcept;
    [[nodiscard]] api::system::TimeZoneOffset TimeZone() const noexcept { return m_tzOffset; }
    [[nodiscard]] api::system::TimeSyncSource SyncSource() const noexcept { return m_syncSource; }

    [[nodiscard]] foundation::Status SetTimeZoneOffset(api::system::TimeZoneOffset offset,
                                                       IRtcEpochAnchorPort* rtcPort) noexcept;
    [[nodiscard]] foundation::Status SetManualUtcSeconds(std::int64_t unixSeconds,
                                                         IRtcEpochAnchorPort* rtcPort) noexcept;
    [[nodiscard]] foundation::Status ApplyNtpSync(std::int64_t unixSeconds,
                                                  std::uint32_t nanoseconds,
                                                  std::uint32_t roundTripMs,
                                                  IRtcEpochAnchorPort* rtcPort) noexcept;
    [[nodiscard]] foundation::Status ApplyGnssSync(const api::system::UtcTimestamp& gnssUtc,
                                                   bool ppsLocked,
                                                   IRtcEpochAnchorPort* rtcPort) noexcept;

    [[nodiscard]] foundation::Expected<std::uint16_t> AddAlarm(std::uint8_t hour,
                                                               std::uint8_t minute,
                                                               std::uint8_t weekdayMask,
                                                               std::string_view label) noexcept;
    [[nodiscard]] foundation::Status SetAlarmEnabled(std::uint16_t alarmId, bool enabled) noexcept;
    [[nodiscard]] foundation::Status SnoozeAlarm(std::uint16_t alarmId, std::uint32_t snoozeMinutes,
                                                 const IRtcEpochAnchorPort* rtcPort) noexcept;
    [[nodiscard]] foundation::Expected<std::uint16_t>
    AddCalendarReminder(std::int64_t triggerUnixSeconds, std::string_view title) noexcept;

    [[nodiscard]] std::size_t PollDueEvents(const IRtcEpochAnchorPort* rtcPort,
                                            std::span<DueClockEvent> outEvents) noexcept;

    [[nodiscard]] foundation::Expected<std::int64_t>
    ComputeNextWakeUnixSeconds(const IRtcEpochAnchorPort* rtcPort) const noexcept;

    [[nodiscard]] foundation::Status SyncWakeTimer(const IRtcEpochAnchorPort* rtcPort,
                                                   IWakeTimerPort& wakePort) const noexcept;

    [[nodiscard]] std::size_t AlarmCount() const noexcept;
    [[nodiscard]] std::size_t ReminderCount() const noexcept;

private:
    [[nodiscard]] std::int64_t ComputeNextAlarmFireUtc(const AlarmSchedule& alarm,
                                                       std::int64_t nowUnixSec) const noexcept;
    [[nodiscard]] foundation::Status UpdateAnchor(std::int64_t unixSeconds,
                                                  std::uint32_t nanoseconds,
                                                  api::system::TimeSyncSource source,
                                                  std::uint32_t driftMs,
                                                  IRtcEpochAnchorPort* rtcPort) noexcept;
    [[nodiscard]] foundation::Expected<std::size_t>
    EncodeEnvelope(std::span<std::uint8_t> dst, std::span<std::uint8_t> scratch,
                   const IRtcEpochAnchorPort* rtcPort) const noexcept;
    [[nodiscard]] foundation::Status DecodeEnvelope(std::span<const std::uint8_t> envelope,
                                                    bool applyEpoch) noexcept;

    std::int64_t m_anchorUnixSec{0LL};
    std::uint32_t m_anchorNanos{0U};
    std::uint64_t m_anchorRtcUs{0ULL};
    std::uint32_t m_driftMs{0U};
    api::system::TimeSyncSource m_syncSource{api::system::TimeSyncSource::Unsynced};
    api::system::TimeZoneOffset m_tzOffset{api::system::TimeZoneOffset::utc()};
    std::uint16_t m_nextItemId{1U};
    std::array<AlarmSchedule, kMaxAlarms> m_alarms{};
    std::array<CalendarReminder, kMaxReminders> m_reminders{};
};

} // namespace gbx::environment::settings_broker_service
