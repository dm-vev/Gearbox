/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   ShellCheckpoint.cpp
 *
 * Sealed checkpoint serialization and atomic validation/restore for
 * `ShellCommandRunner` state (cwd, labels, uptime, and history ring).
 */

#include "gbx/Applications/Shell/ShellCommandRunner.hpp"

#include <array>

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::apps::shell
{
using namespace gbx::foundation;

namespace
{
constexpr std::array<std::string_view, 7U> kKnownDirs = {"/",    "/sd",  "/sd/apps", "/flash",
                                                         "/sys", "/dev", "/srv"};

[[nodiscard]] bool IsKnownDir(std::string_view path) noexcept
{
    for (const auto d : kKnownDirs)
    {
        if (d == path)
        {
            return true;
        }
    }
    return false;
}
} // namespace

Expected<std::size_t>
ShellCommandRunner::SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    std::array<std::uint8_t, kMaxPayloadBytes> payload{};
    BinaryWriter w{payload};
    bool ok = w.WriteLengthPrefixedString(m_cwd.view()).is_ok() &&
              w.WriteLengthPrefixedString(m_activeProfile.view()).is_ok() &&
              w.WriteLengthPrefixedString(m_activeRadio.view()).is_ok() &&
              w.WriteU64(m_uptimeMs).is_ok() &&
              w.WriteU16(static_cast<std::uint16_t>(m_historyCount)).is_ok();
    for (std::size_t i = 0U; i < m_historyCount && ok; ++i)
    {
        ok = w.WriteLengthPrefixedString(HistoryAt(i)).is_ok();
    }
    if (!ok)
    {
        return unexpected(w.GetStatus());
    }
    return CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion, w.WrittenSpan(),
                                    destination);
}

Status ShellCommandRunner::RestoreCheckpoint(std::span<const std::uint8_t> env) noexcept
{
    const auto p = CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchemaVersion, env);
    if (!p.has_value())
    {
        return p.error();
    }
    BinaryReader r{p.value()};
    const auto cwd = r.ReadLengthPrefixedString();
    const auto prof = r.ReadLengthPrefixedString();
    const auto radio = r.ReadLengthPrefixedString();
    const auto up = r.ReadU64();
    const auto cnt = r.ReadU16();
    if (!cwd || !prof || !radio || !up || !cnt)
    {
        return Status{StatusCode::CheckpointCorrupt};
    }
    if (cnt.value() > kMaxHistory || !IsKnownDir(cwd.value()) ||
        cwd.value().size() > kMaxPathBytes || prof.value().size() > 24U ||
        radio.value().size() > 24U)
    {
        return Status{StatusCode::MalformedPayload};
    }
    // Stage decoded history locally so trailing/corrupt bytes never overwrite live state.
    std::array<StaticString<kMaxCommandBytes>, kMaxHistory> nextHist{};
    for (std::uint16_t i = 0U; i < cnt.value(); ++i)
    {
        const auto item = r.ReadLengthPrefixedString();
        if (!item.has_value())
        {
            return Status{StatusCode::CheckpointCorrupt};
        }
        if (item.value().size() > kMaxCommandBytes || !nextHist[i].assign(item.value()))
        {
            return Status{StatusCode::MalformedPayload};
        }
    }
    if (!r.IsAtEnd())
    {
        return Status{StatusCode::CheckpointCorrupt};
    }
    if (prof.value().size() > 24U || radio.value().size() > 24U)
    {
        return Status{StatusCode::MalformedPayload};
    }
    (void)m_cwd.assign(cwd.value());
    (void)m_activeProfile.assign(prof.value());
    (void)m_activeRadio.assign(radio.value());
    m_uptimeMs = up.value();
    m_history = nextHist;
    m_historyStart = 0U;
    m_historyCount = cnt.value();
    m_historyCursor = m_historyCount;
    return Status::ok();
}

} // namespace gbx::apps::shell
