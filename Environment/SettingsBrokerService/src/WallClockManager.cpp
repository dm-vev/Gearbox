/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment (World1 System Services)
 * Module: GbxEnvironment (SettingsBrokerService)
 * File:   WallClockManager.cpp
 *
 * Implements UTC/local timekeeping, NTP/GPS sync hooks, alarm & calendar
 * reminder evaluation, and hardware wake-timer scheduling.
 */

#include "gbx/Environment/SettingsBrokerService/WallClockManager.hpp"

namespace gbx::environment::settings_broker_service
{
namespace
{

using api::system::CivilDateTime;
using api::system::TimeSyncSource;
using api::system::TimeZoneOffset;
using api::system::UtcTimestamp;
using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;

} // namespace

UtcTimestamp WallClockManager::NowUtc(const IRtcEpochAnchorPort* rtcPort) const noexcept
{
    const std::uint64_t nowUs =
        (rtcPort != nullptr) ? rtcPort->ReadMonotonicRtcUs() : m_anchorRtcUs;
    const std::uint64_t elapsedUs = (nowUs >= m_anchorRtcUs) ? (nowUs - m_anchorRtcUs) : 0ULL;
    const std::int64_t addSec = static_cast<std::int64_t>(elapsedUs / 1'000'000ULL);
    const std::int64_t addNs = static_cast<std::int64_t>((elapsedUs % 1'000'000ULL) * 1000ULL);
    return UtcTimestamp::from_components_normalized(
        m_anchorUnixSec + addSec, static_cast<std::int64_t>(m_anchorNanos) + addNs, m_syncSource,
        m_driftMs);
}

CivilDateTime WallClockManager::NowLocal(const IRtcEpochAnchorPort* rtcPort) const noexcept
{
    return CivilDateTime::from_utc(NowUtc(rtcPort), m_tzOffset);
}

Status WallClockManager::SetTimeZoneOffset(TimeZoneOffset offset,
                                           IRtcEpochAnchorPort* rtcPort) noexcept
{
    if (!offset.is_valid())
    {
        return StatusCode::OutOfRange;
    }
    m_tzOffset = offset;
    if (rtcPort != nullptr)
    {
        const UtcTimestamp now = NowUtc(rtcPort);
        return rtcPort->SaveRtcAnchor(
            RtcPersistedAnchor{now.unix_seconds, rtcPort->ReadMonotonicRtcUs(),
                               m_tzOffset.total_offset_seconds(), m_syncSource});
    }
    return Status::ok();
}

Status WallClockManager::SetManualUtcSeconds(std::int64_t unixSeconds,
                                             IRtcEpochAnchorPort* rtcPort) noexcept
{
    if (unixSeconds < 0LL)
    {
        return StatusCode::InvalidArgument;
    }
    return UpdateAnchor(unixSeconds, 0U, TimeSyncSource::Manual, 0U, rtcPort);
}

Status WallClockManager::ApplyNtpSync(std::int64_t unixSeconds, std::uint32_t nanoseconds,
                                      std::uint32_t roundTripMs,
                                      IRtcEpochAnchorPort* rtcPort) noexcept
{
    if (unixSeconds < kMinValidSyncUnixSec || nanoseconds >= 1'000'000'000U)
    {
        return StatusCode::OutOfRange;
    }
    return UpdateAnchor(unixSeconds, nanoseconds, TimeSyncSource::Network, roundTripMs / 2U,
                        rtcPort);
}

Status WallClockManager::ApplyGnssSync(const UtcTimestamp& gnssUtc, bool ppsLocked,
                                       IRtcEpochAnchorPort* rtcPort) noexcept
{
    if (gnssUtc.unix_seconds < kMinValidSyncUnixSec || !gnssUtc.is_normalized())
    {
        return StatusCode::OutOfRange;
    }
    const TimeSyncSource src = ppsLocked ? TimeSyncSource::GnssPps : TimeSyncSource::ExternalRadio;
    return UpdateAnchor(gnssUtc.unix_seconds, gnssUtc.nanoseconds, src, ppsLocked ? 1U : 50U,
                        rtcPort);
}

Expected<std::uint16_t> WallClockManager::AddAlarm(std::uint8_t hour, std::uint8_t minute,
                                                   std::uint8_t weekdayMask,
                                                   std::string_view label) noexcept
{
    if (hour > 23U || minute > 59U)
    {
        return foundation::unexpected(Status{StatusCode::OutOfRange});
    }
    for (AlarmSchedule& slot : m_alarms)
    {
        if (!slot.occupied)
        {
            slot = AlarmSchedule{};
            slot.occupied = true;
            slot.enabled = true;
            slot.id = m_nextItemId++;
            slot.hour = hour;
            slot.minute = minute;
            slot.weekdayMask = static_cast<std::uint8_t>(weekdayMask & 0x7FU);
            (void)slot.label.assign(label);
            return slot.id;
        }
    }
    return foundation::unexpected(Status{StatusCode::QuotaExceeded});
}

Status WallClockManager::SetAlarmEnabled(std::uint16_t alarmId, bool enabled) noexcept
{
    for (AlarmSchedule& slot : m_alarms)
    {
        if (slot.occupied && slot.id == alarmId)
        {
            slot.enabled = enabled;
            if (!enabled)
            {
                slot.snoozeUntilUnixSec = 0LL;
            }
            return Status::ok();
        }
    }
    return StatusCode::NotFound;
}

Status WallClockManager::SnoozeAlarm(std::uint16_t alarmId, std::uint32_t snoozeMinutes,
                                     const IRtcEpochAnchorPort* rtcPort) noexcept
{
    if (snoozeMinutes == 0U || snoozeMinutes > 120U)
    {
        return StatusCode::OutOfRange;
    }
    for (AlarmSchedule& slot : m_alarms)
    {
        if (slot.occupied && slot.id == alarmId)
        {
            slot.enabled = true;
            slot.snoozeUntilUnixSec =
                NowUtc(rtcPort).unix_seconds + (static_cast<std::int64_t>(snoozeMinutes) * 60LL);
            return Status::ok();
        }
    }
    return StatusCode::NotFound;
}

Expected<std::uint16_t> WallClockManager::AddCalendarReminder(std::int64_t triggerUnixSeconds,
                                                              std::string_view title) noexcept
{
    if (triggerUnixSeconds <= 0LL)
    {
        return foundation::unexpected(Status{StatusCode::InvalidArgument});
    }
    for (CalendarReminder& slot : m_reminders)
    {
        if (!slot.occupied)
        {
            slot = CalendarReminder{};
            slot.occupied = true;
            slot.enabled = true;
            slot.fired = false;
            slot.id = m_nextItemId++;
            slot.triggerUnixSeconds = triggerUnixSeconds;
            (void)slot.title.assign(title);
            return slot.id;
        }
    }
    return foundation::unexpected(Status{StatusCode::QuotaExceeded});
}

std::size_t WallClockManager::PollDueEvents(const IRtcEpochAnchorPort* rtcPort,
                                            std::span<DueClockEvent> outEvents) noexcept
{
    const std::int64_t nowSec = NowUtc(rtcPort).unix_seconds;
    const CivilDateTime localNow =
        CivilDateTime::from_utc(UtcTimestamp::from_unix_seconds(nowSec), m_tzOffset);
    const std::int64_t dayIdx =
        CivilDateTime::days_from_civil(localNow.year, localNow.month, localNow.day);
    std::size_t count = 0U;

    for (AlarmSchedule& a : m_alarms)
    {
        if (!a.occupied || !a.enabled)
        {
            continue;
        }
        bool firedNow = false;
        if (a.snoozeUntilUnixSec > 0LL && nowSec >= a.snoozeUntilUnixSec)
        {
            a.snoozeUntilUnixSec = 0LL;
            firedNow = true;
        }
        else if (a.lastFiredDayIndex != dayIdx && localNow.hour == a.hour &&
                 localNow.minute == a.minute)
        {
            const bool dayMatch =
                (a.weekdayMask == 0U) || ((a.weekdayMask & (1U << localNow.weekday)) != 0U);
            if (dayMatch)
            {
                a.lastFiredDayIndex = dayIdx;
                if (a.weekdayMask == 0U)
                {
                    a.enabled = false;
                }
                firedNow = true;
            }
        }
        if (firedNow && count < outEvents.size())
        {
            DueClockEvent& ev = outEvents[count++];
            ev.kind = DueClockEventKind::Alarm;
            ev.itemId = a.id;
            ev.triggeredAtUnixSec = nowSec;
            (void)ev.title.assign(a.label.view());
        }
    }

    for (CalendarReminder& r : m_reminders)
    {
        if (!r.occupied || !r.enabled || r.fired || nowSec < r.triggerUnixSeconds)
        {
            continue;
        }
        r.fired = true;
        if (count < outEvents.size())
        {
            DueClockEvent& ev = outEvents[count++];
            ev.kind = DueClockEventKind::CalendarReminder;
            ev.itemId = r.id;
            ev.triggeredAtUnixSec = nowSec;
            ev.title = r.title;
        }
    }
    return count;
}

Expected<std::int64_t>
WallClockManager::ComputeNextWakeUnixSeconds(const IRtcEpochAnchorPort* rtcPort) const noexcept
{
    const std::int64_t nowSec = NowUtc(rtcPort).unix_seconds;
    bool hasNext = false;
    std::int64_t earliest = 0LL;
    for (const AlarmSchedule& a : m_alarms)
    {
        if (a.occupied && a.enabled)
        {
            const std::int64_t cand = ComputeNextAlarmFireUtc(a, nowSec);
            if (cand > nowSec && (!hasNext || cand < earliest))
            {
                earliest = cand;
                hasNext = true;
            }
        }
    }
    for (const CalendarReminder& r : m_reminders)
    {
        if (r.occupied && r.enabled && !r.fired && r.triggerUnixSeconds > nowSec &&
            (!hasNext || r.triggerUnixSeconds < earliest))
        {
            earliest = r.triggerUnixSeconds;
            hasNext = true;
        }
    }
    return hasNext ? Expected<std::int64_t>{earliest}
                   : Expected<std::int64_t>{foundation::unexpected(Status{StatusCode::NotFound})};
}

Status WallClockManager::SyncWakeTimer(const IRtcEpochAnchorPort* rtcPort,
                                       IWakeTimerPort& wakePort) const noexcept
{
    const auto nextSec = ComputeNextWakeUnixSeconds(rtcPort);
    if (!nextSec.has_value())
    {
        return wakePort.CancelWake();
    }
    const std::int64_t nowSec = NowUtc(rtcPort).unix_seconds;
    const std::int64_t deltaSec = (nextSec.value() > nowSec) ? (nextSec.value() - nowSec) : 1LL;
    return wakePort.ArmWakeAfterUs(static_cast<std::uint64_t>(deltaSec) * 1'000'000ULL);
}

std::size_t WallClockManager::AlarmCount() const noexcept
{
    std::size_t c = 0U;
    for (const AlarmSchedule& a : m_alarms)
    {
        c += a.occupied ? 1U : 0U;
    }
    return c;
}

std::size_t WallClockManager::ReminderCount() const noexcept
{
    std::size_t c = 0U;
    for (const CalendarReminder& r : m_reminders)
    {
        c += r.occupied ? 1U : 0U;
    }
    return c;
}

} // namespace gbx::environment::settings_broker_service
