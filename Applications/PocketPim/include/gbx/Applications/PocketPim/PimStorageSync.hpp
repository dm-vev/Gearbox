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
    static constexpr std::size_t kFileBufferBytes = 24U * 1024U;
    static constexpr std::size_t kNotesBufferBytes = 8192U;
    static constexpr std::size_t kCalendarBufferBytes = 12288U;

    [[nodiscard]] static foundation::Status Save(SearchItemKind kind, const PimNotebookModel& model,
                                                 IPimStoragePort& port,
                                                 std::span<char> scratch) noexcept
    {
        using Codec = PimFormatCodec;
        auto write = [&](std::string_view path, codec::Size size)
        { return size ? port.WriteFile(path, {scratch.data(), *size}) : size.error(); };
        switch (kind)
        {
        case SearchItemKind::Contact:
            return write(kContactsPath, Codec::SerializeVCard(model, scratch));
        case SearchItemKind::Event:
            return write(kCalendarPath, Codec::SerializeICal(model, scratch));
        case SearchItemKind::Note:
            return write(kNotesPath, Codec::SerializeNotesMarkdown(model, scratch));
        case SearchItemKind::Task:
            return write(kTasksPath, Codec::SerializeTasksTxt(model, scratch));
        }
        return foundation::StatusCode::InvalidArgument;
    }

    [[nodiscard]] static foundation::Status ExportVCard(const PimNotebookModel& model,
                                                        IPimStoragePort& port,
                                                        std::span<char> scratch) noexcept
    {
        return Save(SearchItemKind::Contact, model, port, scratch);
    }

    [[nodiscard]] static foundation::Status
    SaveAll(const PimNotebookModel& model, IPimStoragePort& port, std::span<char> scratch) noexcept
    {
        for (auto kind : {SearchItemKind::Contact, SearchItemKind::Event, SearchItemKind::Note,
                          SearchItemKind::Task})
        {
            const auto status = Save(kind, model, port, scratch);
            if (!status.is_ok())
                return status;
        }
        return foundation::Status::ok();
    }

    // Decode into caller-owned staging storage. No partial notebook is usable after a failed read.
    [[nodiscard]] static foundation::Status LoadAll(PimNotebookModel& model, IPimStoragePort& port,
                                                    std::span<char> scratch,
                                                    IPimAlarmSink* alarms = nullptr) noexcept
    {
        model.Clear();
        for (auto path : {kContactsPath, kCalendarPath, kNotesPath, kTasksPath})
        {
            const auto status = LoadFile(path, model, port, scratch);
            if (!status.is_ok())
            {
                model.Clear();
                return status;
            }
        }
        if (alarms)
        {
            for (std::size_t i = 0; i < model.GetEventCount(); ++i)
            {
                const auto e = model.GetEventAt(i);
                const auto status =
                    alarms->RegisterAlarm(e->id, e->dayKey, e->startMinute, e->title.view());
                if (!status.is_ok())
                    return status;
            }
        }
        return foundation::Status::ok();
    }

    [[nodiscard]] static foundation::Status LoadFile(std::string_view path, PimNotebookModel& model,
                                                     IPimStoragePort& port,
                                                     std::span<char> scratch) noexcept
    {
        using foundation::StatusCode;
        const auto n = port.ReadFile(path, scratch);
        if (!n)
        {
            return n.error().code() == StatusCode::NotFound ? foundation::Status::ok() : n.error();
        }
        // The VFS can return a full buffer for an even larger file. Reserve one byte for EOF.
        if (*n >= scratch.size())
            return StatusCode::BufferTooSmall;
        const std::string_view text{scratch.data(), *n};
        if (text.find('\0') != std::string_view::npos)
            return StatusCode::InvalidArgument;
        if (path == kContactsPath)
            return PimFormatCodec::ParseVCard(text, model);
        if (path == kCalendarPath)
            return PimFormatCodec::ParseICal(text, model);
        if (path == kNotesPath)
            return PimFormatCodec::ParseNotesMarkdown(text, model);
        if (path == kTasksPath)
            return PimFormatCodec::ParseTasksTxt(text, model);
        return StatusCode::InvalidArgument;
    }
};
} // namespace gbx::apps::pocket_pim
