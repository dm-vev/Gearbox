/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: PocketPim
 * File:   PimStorageSync.hpp
 *
 * Live `/sd/pim/` persistence orchestration delegating format encoding to
 * `PimFormatCodec`, alarm scheduling hooks via `IPimAlarmSink`, and a zero-heap
 * global search index across live device data.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Zero static mutable `.bss`/`.data`.
 *
 * Concurrency:
 *   - Single-threaded app-loop ownership.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/PocketPim/PimFormatCodec.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::pocket_pim
{

/// @brief Alarm/reminder sink invoked when Calendar events or Tasks schedule notifications.
class IPimAlarmSink
{
public:
    virtual ~IPimAlarmSink() noexcept = default;

    [[nodiscard]] virtual foundation::Status RegisterAlarm(std::uint32_t itemId,
                                                           std::uint32_t dayKey,
                                                           std::uint16_t minuteOfDay,
                                                           std::string_view title) noexcept = 0;

    [[nodiscard]] virtual foundation::Status CancelAlarm(std::uint32_t itemId) noexcept = 0;
};

/// @brief Portable storage port for `/sd/pim/{contacts.vcf,calendar.ics,notes.md,tasks.txt}`.
class IPimStoragePort
{
public:
    virtual ~IPimStoragePort() noexcept = default;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ReadFile(std::string_view path, std::span<char> outText) noexcept = 0;

    [[nodiscard]] virtual foundation::Status WriteFile(std::string_view path,
                                                       std::string_view text) noexcept = 0;
};

/// @brief Cross-app item hit returned by the live global search index.
struct GlobalSearchEntry
{
    std::uint8_t domainId{0U};
    std::uint32_t itemId{0U};
    foundation::StaticString<48U> title{};
    foundation::StaticString<64U> subtitle{};
};

/// @brief Zero-heap global search index over live PIM + external app records.
class GlobalSearchIndex
{
public:
    static constexpr std::size_t kMaxEntries = 32U;

    void Clear() noexcept { m_count = 0U; }

    [[nodiscard]] foundation::Status AddRecord(std::uint8_t domainId, std::uint32_t itemId,
                                               std::string_view title,
                                               std::string_view subtitle) noexcept
    {
        if (m_count >= kMaxEntries)
        {
            return foundation::Status{foundation::StatusCode::OutOfMemory};
        }
        GlobalSearchEntry& e = m_entries[m_count++];
        e.domainId = domainId;
        e.itemId = itemId;
        (void)e.title.assign(title);
        (void)e.subtitle.assign(subtitle);
        return foundation::Status::ok();
    }

    void IndexPimModel(const PimNotebookModel& pim) noexcept
    {
        for (std::size_t i = 0U; i < pim.GetContactCount(); ++i)
        {
            if (const auto c = pim.GetContactAt(i); c.has_value())
            {
                (void)AddRecord(1U, c->id, c->name.view(), c->phone.view());
            }
        }
        for (std::size_t i = 0U; i < pim.GetNoteCount(); ++i)
        {
            if (const auto n = pim.GetNoteAt(i); n.has_value())
            {
                (void)AddRecord(2U, n->id, n->title.view(), n->body.view());
            }
        }
        for (std::size_t i = 0U; i < pim.GetTaskCount(); ++i)
        {
            if (const auto t = pim.GetTaskAt(i); t.has_value())
            {
                (void)AddRecord(3U, t->id, t->title.view(), t->completed ? "done" : "open");
            }
        }
        for (std::size_t i = 0U; i < pim.GetEventCount(); ++i)
        {
            if (const auto e = pim.GetEventAt(i); e.has_value())
            {
                (void)AddRecord(4U, e->id, e->title.view(), "event");
            }
        }
    }

    [[nodiscard]] std::size_t Query(std::string_view needle,
                                    std::span<GlobalSearchEntry> outHits) const noexcept
    {
        if (needle.empty())
        {
            return 0U;
        }
        std::size_t found = 0U;
        for (std::size_t i = 0U; i < m_count && found < outHits.size(); ++i)
        {
            if (ContainsIgnoreCase(m_entries[i].title.view(), needle) ||
                ContainsIgnoreCase(m_entries[i].subtitle.view(), needle))
            {
                outHits[found++] = m_entries[i];
            }
        }
        return found;
    }

    [[nodiscard]] std::size_t Count() const noexcept { return m_count; }

private:
    [[nodiscard]] static bool ContainsIgnoreCase(std::string_view hay,
                                                 std::string_view needle) noexcept
    {
        if (needle.size() > hay.size())
        {
            return false;
        }
        for (std::size_t i = 0U; i + needle.size() <= hay.size(); ++i)
        {
            if (foundation::AsciiText::EqualsIgnoreCase(hay.substr(i, needle.size()), needle))
            {
                return true;
            }
        }
        return false;
    }

    std::array<GlobalSearchEntry, kMaxEntries> m_entries{};
    std::size_t m_count{0U};
};

/// @brief Syncs `PimNotebookModel` to `/sd/pim/` open-format files and registers alarms.
class PimStorageSync
{
public:
    static constexpr std::string_view kContactsPath = "/sd/pim/contacts.vcf";
    static constexpr std::string_view kCalendarPath = "/sd/pim/calendar.ics";
    static constexpr std::string_view kNotesPath = "/sd/pim/notes.md";
    static constexpr std::string_view kTasksPath = "/sd/pim/tasks.txt";

    [[nodiscard]] static foundation::Status
    SaveAll(const PimNotebookModel& pim, IPimStoragePort& storage, std::span<char> scratch) noexcept
    {
        auto n = PimFormatCodec::SerializeVCard(pim, scratch);
        if (!n.has_value())
        {
            return n.error();
        }
        if (const auto st = storage.WriteFile(
                kContactsPath, {scratch.data(), std::min(n.value(), scratch.size())});
            !st.is_ok())
        {
            return st;
        }
        n = PimFormatCodec::SerializeICal(pim, scratch);
        if (!n.has_value())
        {
            return n.error();
        }
        if (const auto st = storage.WriteFile(
                kCalendarPath, {scratch.data(), std::min(n.value(), scratch.size())});
            !st.is_ok())
        {
            return st;
        }
        n = PimFormatCodec::SerializeNotesMarkdown(pim, scratch);
        if (!n.has_value())
        {
            return n.error();
        }
        if (const auto st = storage.WriteFile(
                kNotesPath, {scratch.data(), std::min(n.value(), scratch.size())});
            !st.is_ok())
        {
            return st;
        }
        n = PimFormatCodec::SerializeTasksTxt(pim, scratch);
        return n.has_value() ? storage.WriteFile(kTasksPath, {scratch.data(),
                                                              std::min(n.value(), scratch.size())})
                             : n.error();
    }

    [[nodiscard]] static foundation::Status LoadAll(PimNotebookModel& pim, IPimStoragePort& storage,
                                                    std::span<char> scratch,
                                                    IPimAlarmSink* alarms = nullptr) noexcept
    {
        if (const auto n = storage.ReadFile(kContactsPath, scratch); n.has_value())
        {
            PimFormatCodec::ParseVCard({scratch.data(), std::min(n.value(), scratch.size())}, pim);
        }
        else if (n.error().code() != foundation::StatusCode::NotFound)
        {
            return n.error();
        }
        if (const auto n = storage.ReadFile(kCalendarPath, scratch); n.has_value())
        {
            const auto cb = [](void* ctx, std::uint32_t id, std::uint32_t day, std::uint16_t min,
                               std::string_view title)
            { (void)static_cast<IPimAlarmSink*>(ctx)->RegisterAlarm(id, day, min, title); };
            PimFormatCodec::ParseICal({scratch.data(), std::min(n.value(), scratch.size())}, pim,
                                      (alarms != nullptr) ? +cb : nullptr, alarms);
        }
        else if (n.error().code() != foundation::StatusCode::NotFound)
        {
            return n.error();
        }
        if (const auto n = storage.ReadFile(kNotesPath, scratch); n.has_value())
        {
            PimFormatCodec::ParseNotesMarkdown(
                {scratch.data(), std::min(n.value(), scratch.size())}, pim);
        }
        else if (n.error().code() != foundation::StatusCode::NotFound)
        {
            return n.error();
        }
        if (const auto n = storage.ReadFile(kTasksPath, scratch); n.has_value())
        {
            PimFormatCodec::ParseTasksTxt({scratch.data(), std::min(n.value(), scratch.size())},
                                          pim);
        }
        else if (n.error().code() != foundation::StatusCode::NotFound)
        {
            return n.error();
        }
        return foundation::Status::ok();
    }
};

} // namespace gbx::apps::pocket_pim
