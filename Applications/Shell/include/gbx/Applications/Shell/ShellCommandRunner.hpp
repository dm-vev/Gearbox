/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   ShellCommandRunner.hpp
 *
 * Zero-heap interactive command tokenizer, built-in diagnostic dispatcher,
 * ring-buffered command history, and checkpoint persistence for the Shell app.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::shell
{

/// Stateful built-in command runner with bounded history and working-directory tracking.
class ShellCommandRunner
{
public:
    static constexpr std::size_t kMaxArgs = 8U;
    static constexpr std::size_t kMaxArgBytes = 64U;
    static constexpr std::size_t kMaxCommandBytes = 128U;
    static constexpr std::size_t kMaxPathBytes = 96U;
    static constexpr std::size_t kMaxHistory = 16U;
    static constexpr std::size_t kMaxPayloadBytes = 2560U;
    static constexpr std::uint32_t kCheckpointMagic = 0x53484C4CU; // "SHLL"
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;

    ShellCommandRunner() noexcept;

    /// Splits a command line into whitespace-delimited tokens (with quoted-arg support).
    [[nodiscard]] static gbx::foundation::Expected<std::size_t>
    Tokenize(std::string_view line,
             std::span<gbx::foundation::StaticString<kMaxArgBytes>> outArgs) noexcept;

    /// Tokenizes, records history, and executes a single command line into `outBuffer`.
    [[nodiscard]] gbx::foundation::Expected<std::size_t>
    Execute(std::string_view commandLine, std::span<char> outBuffer) noexcept;

    [[nodiscard]] std::string_view WorkingDirectory() const noexcept { return m_cwd.view(); }
    [[nodiscard]] std::size_t HistoryCount() const noexcept { return m_historyCount; }
    /// Returns the history entry at `indexFromOldest` (0 = oldest retained command).
    [[nodiscard]] std::string_view HistoryAt(std::size_t indexFromOldest) const noexcept
    {
        return (indexFromOldest < m_historyCount)
                   ? m_history[(m_historyStart + indexFromOldest) % kMaxHistory].view()
                   : std::string_view{};
    }
    /// Steps the interactive history cursor backward (toward older entries).
    [[nodiscard]] std::string_view HistoryPrev() noexcept
    {
        if (m_historyCount == 0U)
        {
            return {};
        }
        m_historyCursor = (m_historyCursor > 0U) ? (m_historyCursor - 1U) : 0U;
        return HistoryAt(m_historyCursor);
    }
    /// Steps the interactive history cursor forward (toward newer entries).
    [[nodiscard]] std::string_view HistoryNext() noexcept
    {
        if (m_historyCursor >= m_historyCount)
        {
            return {};
        }
        ++m_historyCursor;
        return (m_historyCursor < m_historyCount) ? HistoryAt(m_historyCursor) : std::string_view{};
    }
    void ResetHistoryCursor() noexcept { m_historyCursor = m_historyCount; }

    void SetUptimeMs(std::uint64_t uptimeMs) noexcept { m_uptimeMs = uptimeMs; }
    void SetActiveProfile(std::string_view profileName) noexcept
    {
        (void)m_activeProfile.assign(profileName);
    }
    void SetActiveRadio(std::string_view radioName) noexcept
    {
        (void)m_activeRadio.assign(radioName);
    }
    void SetFreeMemoryBytes(std::uint32_t sramFree, std::uint32_t psramFree) noexcept
    {
        m_sramFreeBytes = sramFree;
        m_psramFreeBytes = psramFree;
    }
    /// Returns and clears the pending screen-clear flag raised by the `clear` command.
    [[nodiscard]] bool ConsumeClearRequested() noexcept
    {
        const bool req = m_clearRequested;
        m_clearRequested = false;
        return req;
    }

    /// Serializes cwd, profile/radio labels, uptime, and history into a sealed checkpoint.
    [[nodiscard]] gbx::foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
    /// Validates and restores shell state from a sealed checkpoint envelope.
    [[nodiscard]] gbx::foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept;

private:
    void PushHistory(std::string_view line) noexcept;
    [[nodiscard]] gbx::foundation::Expected<std::size_t>
    Dispatch(std::span<const gbx::foundation::StaticString<kMaxArgBytes>> args,
             std::span<char> outBuffer) noexcept;
    [[nodiscard]] gbx::foundation::Expected<std::size_t>
    HandlePathCmd(std::string_view cmd, std::string_view arg, std::span<char> outBuffer) noexcept;
    [[nodiscard]] gbx::foundation::Expected<std::size_t>
    HandleSystemCmd(std::string_view cmd, std::span<char> outBuffer) const noexcept;

    std::array<gbx::foundation::StaticString<kMaxCommandBytes>, kMaxHistory> m_history{};
    std::size_t m_historyStart{0U};
    std::size_t m_historyCount{0U};
    std::size_t m_historyCursor{0U};
    gbx::foundation::StaticString<kMaxPathBytes> m_cwd{};
    gbx::foundation::StaticString<24U> m_activeProfile{};
    gbx::foundation::StaticString<24U> m_activeRadio{};
    std::uint64_t m_uptimeMs{0U};
    std::uint32_t m_sramFreeBytes{262144U};
    std::uint32_t m_psramFreeBytes{5242880U};
    bool m_clearRequested{false};
};

} // namespace gbx::apps::shell
