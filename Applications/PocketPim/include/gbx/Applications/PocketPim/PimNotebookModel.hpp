/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   PimNotebookModel.hpp
 *
 * Zero-heap Personal Information Manager (PIM) store covering contacts,
 * Markdown notes, prioritized tasks, calendar events, case-insensitive
 * search, and sealed CRC-32 checkpoint persistence.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::pocket_pim
{

/// Address-book entry stored in `PimNotebookModel`.
struct Contact
{
    std::uint32_t id{0U};                   ///< Monotonic non-zero record ID.
    foundation::StaticString<31U> name{};   ///< Full display name.
    foundation::StaticString<31U> handle{}; ///< Optional messaging/mesh handle.
    foundation::StaticString<23U> phone{};  ///< Optional phone number.
    foundation::StaticString<63U> email{};
    foundation::StaticString<95U> notes{};
    foundation::StaticString<31U> mesh{};
    foundation::StaticString<31U> group{};
};

/// Plain-text/Markdown note record.
struct Note
{
    std::uint32_t id{0U};                  ///< Monotonic non-zero record ID.
    foundation::StaticString<31U> title{}; ///< Note heading.
    foundation::StaticString<191U> body{}; ///< Note body content.
    std::uint32_t updatedDayKey{0U};       ///< Last modification date (`YYYYMMDD`).
};

/// Prioritized to-do item with optional completion state.
struct TaskItem
{
    std::uint32_t id{0U};                  ///< Monotonic non-zero record ID.
    foundation::StaticString<47U> title{}; ///< Task summary.
    foundation::StaticString<191U> body{};
    std::uint8_t priority{2U};   ///< Priority rank (lower = higher urgency).
    std::uint32_t dueDayKey{0U}; ///< Due date key (`YYYYMMDD`).
    bool completed{false};       ///< True once checked off.
};

/// Scheduled calendar appointment indexed by `YYYYMMDD` day key.
struct CalendarEvent
{
    std::uint32_t id{0U};                  ///< Monotonic non-zero record ID.
    std::uint32_t dayKey{0U};              ///< Event date (`YYYYMMDD`).
    std::uint16_t startMinute{0U};         ///< Start time as minutes since midnight.
    std::uint16_t durationMinutes{30U};    ///< Duration in minutes.
    foundation::StaticString<39U> title{}; ///< Event title.
    foundation::StaticString<23U> category{};
    foundation::StaticString<95U> notes{};
};

/// Discriminator for cross-collection `SearchHit` results.
enum class SearchItemKind : std::uint8_t
{
    Contact = 0U,
    Note = 1U,
    Task = 2U,
    Event = 3U,
};

/// Reference to a record matched by `PimNotebookModel::SearchAll()`.
struct SearchHit
{
    SearchItemKind kind{SearchItemKind::Contact}; ///< Collection owning `id`.
    std::uint32_t id{0U};                         ///< Record ID within that collection.
};

/// Zero-heap Pocket PC PIM store: contacts, Markdown notes, tasks, calendar events,
/// case-insensitive AsciiText search, and CRC-32 checkpoint persistence.
class PimNotebookModel
{
public:
    static constexpr std::uint32_t kCheckpointMagic = 0x50494D31U; // "PIM1"
    static constexpr std::uint32_t kSchemaVersion = 2U;
    static constexpr std::size_t kMaxContacts = 24U;
    static constexpr std::size_t kMaxNotes = 16U;
    static constexpr std::size_t kMaxTasks = 24U;
    static constexpr std::size_t kMaxEvents = 24U;

    PimNotebookModel() noexcept = default;

    [[nodiscard]] static bool ValidDay(std::uint32_t key) noexcept;
    void Clear() noexcept
    {
        m_contactCount = m_noteCount = m_taskCount = m_eventCount = 0U;
        m_nextId = 1U;
    }

    [[nodiscard]] foundation::Expected<std::uint32_t>
    AddContact(std::string_view name, std::string_view handle, std::string_view phone,
               std::string_view email = {}, std::string_view notes = {}, std::string_view mesh = {},
               std::string_view group = {}) noexcept;
    [[nodiscard]] foundation::Status UpdateContact(const Contact& contact) noexcept;
    [[nodiscard]] foundation::Status DeleteContact(std::uint32_t id) noexcept
    {
        return EraseById(m_contacts, m_contactCount, id);
    }
    [[nodiscard]] std::size_t GetContactCount() const noexcept { return m_contactCount; }
    [[nodiscard]] foundation::Expected<Contact> GetContactAt(std::size_t i) const noexcept
    {
        return i < m_contactCount
                   ? foundation::Expected<Contact>{m_contacts[i]}
                   : foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }

    [[nodiscard]] foundation::Expected<std::uint32_t>
    AddNote(std::string_view title, std::string_view body, std::uint32_t dayKey) noexcept;
    [[nodiscard]] foundation::Status UpdateNote(std::uint32_t id, std::string_view title,
                                                std::string_view body,
                                                std::uint32_t dayKey) noexcept;
    [[nodiscard]] foundation::Status DeleteNote(std::uint32_t id) noexcept
    {
        return EraseById(m_notes, m_noteCount, id);
    }
    [[nodiscard]] std::size_t GetNoteCount() const noexcept { return m_noteCount; }
    [[nodiscard]] foundation::Expected<Note> GetNoteAt(std::size_t i) const noexcept
    {
        return i < m_noteCount
                   ? foundation::Expected<Note>{m_notes[i]}
                   : foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }

    [[nodiscard]] foundation::Expected<std::uint32_t> AddTask(std::string_view title,
                                                              std::uint8_t priority,
                                                              std::uint32_t dueDayKey,
                                                              std::string_view body = {}) noexcept;
    [[nodiscard]] foundation::Status UpdateTask(const TaskItem& task) noexcept;
    [[nodiscard]] foundation::Status SetTaskCompleted(std::uint32_t id, bool completed) noexcept
    {
        for (std::size_t i = 0U; i < m_taskCount; ++i)
        {
            if (m_tasks[i].id == id)
            {
                m_tasks[i].completed = completed;
                return foundation::Status::ok();
            }
        }
        return foundation::Status{foundation::StatusCode::NotFound};
    }
    [[nodiscard]] foundation::Status DeleteTask(std::uint32_t id) noexcept
    {
        return EraseById(m_tasks, m_taskCount, id);
    }
    void SortTasksByPriority() noexcept
    {
        std::sort(m_tasks.begin(), m_tasks.begin() + static_cast<std::ptrdiff_t>(m_taskCount),
                  [](const TaskItem& a, const TaskItem& b)
                  {
                      if (a.completed != b.completed)
                      {
                          return !a.completed;
                      }
                      if (a.priority != b.priority)
                      {
                          return a.priority < b.priority;
                      }
                      return a.dueDayKey != b.dueDayKey ? a.dueDayKey < b.dueDayKey : a.id < b.id;
                  });
    }
    [[nodiscard]] std::size_t GetTaskCount() const noexcept { return m_taskCount; }
    [[nodiscard]] foundation::Expected<TaskItem> GetTaskAt(std::size_t i) const noexcept
    {
        return i < m_taskCount
                   ? foundation::Expected<TaskItem>{m_tasks[i]}
                   : foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }

    [[nodiscard]] foundation::Expected<std::uint32_t>
    AddEvent(std::uint32_t dayKey, std::uint16_t startMin, std::uint16_t durationMinutes,
             std::string_view title, std::string_view category = {},
             std::string_view notes = {}) noexcept;
    [[nodiscard]] foundation::Status UpdateEvent(const CalendarEvent& event) noexcept;
    [[nodiscard]] foundation::Status DeleteEvent(std::uint32_t id) noexcept
    {
        return EraseById(m_events, m_eventCount, id);
    }
    [[nodiscard]] std::size_t QueryEventsForDay(std::uint32_t dayKey,
                                                std::span<std::size_t> out) const noexcept
    {
        std::size_t count = 0U;
        for (std::size_t i = 0U; i < m_eventCount && count < out.size(); ++i)
        {
            if (m_events[i].dayKey == dayKey)
            {
                out[count++] = i;
            }
        }
        return count;
    }
    [[nodiscard]] std::size_t GetEventCount() const noexcept { return m_eventCount; }
    [[nodiscard]] foundation::Expected<CalendarEvent> GetEventAt(std::size_t i) const noexcept
    {
        return i < m_eventCount
                   ? foundation::Expected<CalendarEvent>{m_events[i]}
                   : foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }

    [[nodiscard]] std::size_t SearchAll(std::string_view query,
                                        std::span<SearchHit> outHits) const noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept;

private:
    template <typename T, std::size_t N>
    [[nodiscard]] static foundation::Status EraseById(std::array<T, N>& arr, std::size_t& count,
                                                      std::uint32_t id) noexcept
    {
        for (std::size_t i = 0U; i < count; ++i)
        {
            if (arr[i].id == id)
            {
                for (std::size_t j = i + 1U; j < count; ++j)
                {
                    arr[j - 1U] = arr[j];
                }
                arr[--count] = T{};
                return foundation::Status::ok();
            }
        }
        return foundation::Status{foundation::StatusCode::NotFound};
    }

    std::array<Contact, kMaxContacts> m_contacts{};
    std::size_t m_contactCount{0U};
    std::array<Note, kMaxNotes> m_notes{};
    std::size_t m_noteCount{0U};
    std::array<TaskItem, kMaxTasks> m_tasks{};
    std::size_t m_taskCount{0U};
    std::array<CalendarEvent, kMaxEvents> m_events{};
    std::size_t m_eventCount{0U};
    std::uint32_t m_nextId{1U};
};

} // namespace gbx::apps::pocket_pim
