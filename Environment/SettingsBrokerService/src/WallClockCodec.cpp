/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment (World1 System Services)
 * Module: GbxEnvironment (SettingsBrokerService)
 * File:   WallClockCodec.cpp
 *
 * Implements RTC slow-memory + `/flash/clock/wallclock.gbx` boot restoration
 * and CRC32 CheckpointEnvelope serialization for `WallClockManager`.
 */

#include "gbx/Environment/SettingsBrokerService/WallClockManager.hpp"

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::environment::settings_broker_service
{
namespace
{

using api::system::TimeSyncSource;
using api::system::TimeZoneOffset;
using api::system::UtcTimestamp;
using foundation::BinaryReader;
using foundation::BinaryWriter;
using foundation::CheckpointEnvelope;
using foundation::Expected;
using foundation::StaticString;
using foundation::Status;
using foundation::StatusCode;
using storage_mount_service::StoragePersistenceCoordinator;

[[nodiscard]] bool WriteStr8(BinaryWriter& w, std::string_view s) noexcept
{
    const auto bytes =
        std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};
    return w.WriteU8(static_cast<std::uint8_t>(s.size())).is_ok() && w.WriteBytes(bytes).is_ok();
}

template <std::size_t Cap>
[[nodiscard]] bool ReadStr8(BinaryReader& r, StaticString<Cap>& out) noexcept
{
    const auto len = r.ReadU8();
    if (!len.has_value() || len.value() > Cap)
    {
        return false;
    }
    const auto slice = r.SliceBytes(len.value());
    if (!slice.has_value())
    {
        return false;
    }
    return out.assign(std::string_view{reinterpret_cast<const char*>(slice.value().data()),
                                       slice.value().size()});
}

} // namespace

Status WallClockManager::BootRestore(StoragePersistenceCoordinator& storage,
                                     IRtcEpochAnchorPort* rtcPort) noexcept
{
    bool restoredFromRtc = false;
    if (rtcPort != nullptr)
    {
        const auto rtcRes = rtcPort->LoadRtcAnchor();
        if (rtcRes.has_value())
        {
            const RtcPersistedAnchor& a = rtcRes.value();
            m_anchorUnixSec = a.anchorUnixSeconds;
            m_anchorNanos = 0U;
            m_anchorRtcUs = a.anchorRtcUs;
            m_tzOffset = TimeZoneOffset::from_seconds(a.tzOffsetSeconds);
            m_syncSource = (a.syncSource == TimeSyncSource::Unsynced) ? TimeSyncSource::RtcBackup
                                                                      : a.syncSource;
            restoredFromRtc = true;
        }
    }

    std::array<std::uint8_t, 2048U> env{};
    const auto rd = storage.ReadFlash(kClockFlashRelPath, env);
    if (rd.has_value())
    {
        const Status decSt =
            DecodeEnvelope(std::span<const std::uint8_t>{env.data(), rd.value()}, !restoredFromRtc);
        if (!decSt.is_ok())
        {
            return decSt;
        }
        if (!restoredFromRtc && rtcPort != nullptr)
        {
            m_anchorRtcUs = rtcPort->ReadMonotonicRtcUs();
            (void)rtcPort->SaveRtcAnchor(RtcPersistedAnchor{
                m_anchorUnixSec, m_anchorRtcUs, m_tzOffset.total_offset_seconds(), m_syncSource});
        }
        return Status::ok();
    }
    return (rd.error().code() == StatusCode::NotFound) ? Status::ok() : rd.error();
}

Status WallClockManager::PersistState(StoragePersistenceCoordinator& storage,
                                      IRtcEpochAnchorPort* rtcPort) const noexcept
{
    const UtcTimestamp now = NowUtc(rtcPort);
    if (rtcPort != nullptr)
    {
        const RtcPersistedAnchor anchor{now.unix_seconds, rtcPort->ReadMonotonicRtcUs(),
                                        m_tzOffset.total_offset_seconds(), m_syncSource};
        if (const Status rtcSt = rtcPort->SaveRtcAnchor(anchor); !rtcSt.is_ok())
        {
            return rtcSt;
        }
    }
    std::array<std::uint8_t, 2048U> env{};
    std::array<std::uint8_t, 2048U> scratch{};
    const auto sz = EncodeEnvelope(env, scratch, rtcPort);
    if (!sz.has_value())
    {
        return sz.error();
    }
    return storage.WriteFlashAtomic(kClockFlashRelPath,
                                    std::span<const std::uint8_t>{env.data(), sz.value()});
}

Expected<std::size_t>
WallClockManager::EncodeEnvelope(std::span<std::uint8_t> dst, std::span<std::uint8_t> scratch,
                                 const IRtcEpochAnchorPort* rtcPort) const noexcept
{
    const UtcTimestamp now = NowUtc(rtcPort);
    BinaryWriter w{scratch};
    bool ok = w.WriteU64(static_cast<std::uint64_t>(now.unix_seconds)).is_ok() &&
              w.WriteU32(static_cast<std::uint32_t>(m_tzOffset.total_offset_seconds())).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(m_syncSource)).is_ok() &&
              w.WriteU16(m_nextItemId).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(AlarmCount())).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(ReminderCount())).is_ok();
    for (const AlarmSchedule& a : m_alarms)
    {
        if (!ok || !a.occupied)
        {
            continue;
        }
        ok = w.WriteU16(a.id).is_ok() && w.WriteU8(a.enabled ? 1U : 0U).is_ok() &&
             w.WriteU8(a.hour).is_ok() && w.WriteU8(a.minute).is_ok() &&
             w.WriteU8(a.weekdayMask).is_ok() &&
             w.WriteU64(static_cast<std::uint64_t>(a.snoozeUntilUnixSec)).is_ok() &&
             WriteStr8(w, a.label.view());
    }
    for (const CalendarReminder& r : m_reminders)
    {
        if (!ok || !r.occupied)
        {
            continue;
        }
        ok = w.WriteU16(r.id).is_ok() && w.WriteU8(r.enabled ? 1U : 0U).is_ok() &&
             w.WriteU8(r.fired ? 1U : 0U).is_ok() &&
             w.WriteU64(static_cast<std::uint64_t>(r.triggerUnixSeconds)).is_ok() &&
             WriteStr8(w, r.title.view());
    }
    if (!ok)
    {
        return foundation::unexpected(Status{StatusCode::BufferTooSmall});
    }
    return CheckpointEnvelope::Seal(kCheckpointMagic, kSchemaVersion, w.WrittenSpan(), dst);
}

Status WallClockManager::DecodeEnvelope(std::span<const std::uint8_t> envelope,
                                        bool applyEpoch) noexcept
{
    const auto payload = CheckpointEnvelope::Verify(kCheckpointMagic, kSchemaVersion, envelope);
    if (!payload.has_value())
    {
        return payload.error();
    }
    BinaryReader r{payload.value()};
    const auto epochU64 = r.ReadU64();
    const auto tzU32 = r.ReadU32();
    const auto srcU8 = r.ReadU8();
    const auto nextId = r.ReadU16();
    const auto alarmCnt = r.ReadU8();
    const auto remCnt = r.ReadU8();
    if (!epochU64.has_value() || !tzU32.has_value() || !srcU8.has_value() || !nextId.has_value() ||
        !alarmCnt.has_value() || !remCnt.has_value() || alarmCnt.value() > kMaxAlarms ||
        remCnt.value() > kMaxReminders)
    {
        return StatusCode::CheckpointCorrupt;
    }

    std::array<AlarmSchedule, kMaxAlarms> alarms{};
    for (std::uint8_t i = 0U; i < alarmCnt.value(); ++i)
    {
        const auto id = r.ReadU16();
        const auto en = r.ReadU8();
        const auto hh = r.ReadU8();
        const auto mm = r.ReadU8();
        const auto wd = r.ReadU8();
        const auto snz = r.ReadU64();
        if (!id.has_value() || !en.has_value() || !hh.has_value() || !mm.has_value() ||
            !wd.has_value() || !snz.has_value() || hh.value() > 23U || mm.value() > 59U ||
            !ReadStr8(r, alarms[i].label))
        {
            return StatusCode::CheckpointCorrupt;
        }
        alarms[i].occupied = true;
        alarms[i].id = id.value();
        alarms[i].enabled = (en.value() != 0U);
        alarms[i].hour = hh.value();
        alarms[i].minute = mm.value();
        alarms[i].weekdayMask = wd.value();
        alarms[i].snoozeUntilUnixSec = static_cast<std::int64_t>(snz.value());
    }

    std::array<CalendarReminder, kMaxReminders> reminders{};
    for (std::uint8_t i = 0U; i < remCnt.value(); ++i)
    {
        const auto id = r.ReadU16();
        const auto en = r.ReadU8();
        const auto fired = r.ReadU8();
        const auto trig = r.ReadU64();
        if (!id.has_value() || !en.has_value() || !fired.has_value() || !trig.has_value() ||
            !ReadStr8(r, reminders[i].title))
        {
            return StatusCode::CheckpointCorrupt;
        }
        reminders[i].occupied = true;
        reminders[i].id = id.value();
        reminders[i].enabled = (en.value() != 0U);
        reminders[i].fired = (fired.value() != 0U);
        reminders[i].triggerUnixSeconds = static_cast<std::int64_t>(trig.value());
    }
    if (!r.IsAtEnd())
    {
        return StatusCode::CheckpointCorrupt;
    }

    if (applyEpoch)
    {
        m_anchorUnixSec = static_cast<std::int64_t>(epochU64.value());
        m_anchorNanos = 0U;
        m_tzOffset = TimeZoneOffset::from_seconds(static_cast<std::int32_t>(tzU32.value()));
        m_syncSource = static_cast<TimeSyncSource>(srcU8.value());
    }
    m_nextItemId = (nextId.value() == 0U) ? 1U : nextId.value();
    m_alarms = alarms;
    m_reminders = reminders;
    return Status::ok();
}

std::int64_t WallClockManager::ComputeNextAlarmFireUtc(const AlarmSchedule& alarm,
                                                       std::int64_t nowUnixSec) const noexcept
{
    if (alarm.snoozeUntilUnixSec > nowUnixSec)
    {
        return alarm.snoozeUntilUnixSec;
    }
    const api::system::CivilDateTime localNow = api::system::CivilDateTime::from_utc(
        UtcTimestamp::from_unix_seconds(nowUnixSec), m_tzOffset);
    const std::int64_t baseDay =
        api::system::CivilDateTime::days_from_civil(localNow.year, localNow.month, localNow.day);
    for (std::int64_t dayOffset = 0LL; dayOffset <= 7LL; ++dayOffset)
    {
        api::system::CivilDateTime cand =
            api::system::CivilDateTime::civil_from_days(baseDay + dayOffset);
        cand.hour = alarm.hour;
        cand.minute = alarm.minute;
        cand.second = 0U;
        const bool dayMatch =
            (alarm.weekdayMask == 0U) || ((alarm.weekdayMask & (1U << cand.weekday)) != 0U);
        if (dayMatch)
        {
            const std::int64_t fireUtc = cand.to_utc(m_tzOffset).unix_seconds;
            if (fireUtc > nowUnixSec)
            {
                return fireUtc;
            }
        }
    }
    return 0LL;
}

Status WallClockManager::UpdateAnchor(std::int64_t unixSeconds, std::uint32_t nanoseconds,
                                      TimeSyncSource source, std::uint32_t driftMs,
                                      IRtcEpochAnchorPort* rtcPort) noexcept
{
    m_anchorUnixSec = unixSeconds;
    m_anchorNanos = nanoseconds;
    m_anchorRtcUs = (rtcPort != nullptr) ? rtcPort->ReadMonotonicRtcUs() : 0ULL;
    m_syncSource = source;
    m_driftMs = driftMs;
    if (rtcPort != nullptr)
    {
        return rtcPort->SaveRtcAnchor(RtcPersistedAnchor{
            m_anchorUnixSec, m_anchorRtcUs, m_tzOffset.total_offset_seconds(), m_syncSource});
    }
    return Status::ok();
}

} // namespace gbx::environment::settings_broker_service
