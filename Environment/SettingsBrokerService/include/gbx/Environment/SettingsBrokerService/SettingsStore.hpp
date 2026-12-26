/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   SettingsStore.hpp
 *
 * Bounded key/value settings store with namespace scopes, observer dirty
 * flags, and atomic CRC-32 CheckpointEnvelope serialization. Zero heap.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::foundation
{
class BinaryReader;
class BinaryWriter;
} // namespace gbx::foundation

namespace gbx::environment::settings_broker_service
{

/// Isolation namespace scope for settings keys and observer subscriptions.
enum class SettingsScope : std::uint8_t
{
    System = 1U,
    User = 2U,
    App = 3U,
};

/// Fixed-capacity key/value record stored in SettingsStore.
struct SettingEntry
{
    static constexpr std::size_t kMaxKeyBytes = 48U;
    static constexpr std::size_t kMaxValueBytes = 96U;

    bool occupied{false};
    SettingsScope scope{SettingsScope::System};
    std::uint8_t keyLen{0U};
    std::uint8_t valueLen{0U};
    std::array<char, kMaxKeyBytes> key{};
    std::array<char, kMaxValueBytes> value{};

    [[nodiscard]] std::string_view KeyView() const noexcept
    {
        return std::string_view{key.data(), keyLen};
    }

    [[nodiscard]] std::string_view ValueView() const noexcept
    {
        return std::string_view{value.data(), valueLen};
    }
};

/// Registered scope/prefix watcher notified via a dirty flag on mutation.
struct SettingsObserverSlot
{
    bool registered{false};
    bool dirty{false};
    SettingsScope scope{SettingsScope::System};
    std::uint8_t prefixLen{0U};
    std::array<char, SettingEntry::kMaxKeyBytes> prefix{};

    [[nodiscard]] std::string_view PrefixView() const noexcept
    {
        return std::string_view{prefix.data(), prefixLen};
    }
};

/// Bounded key/value settings store with namespace scopes, observer dirty flags,
/// and atomic CRC-32 CheckpointEnvelope serialization.
class SettingsStore
{
public:
    static constexpr std::size_t kMaxEntries = 32U;
    static constexpr std::size_t kMaxObservers = 8U;
    static constexpr std::uint32_t kCheckpointMagic = 0x54455347U;
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;
    static constexpr std::size_t kPayloadHeaderBytes = 12U;
    static constexpr std::size_t kEntryWireOverheadBytes = 3U;
    static constexpr std::size_t kMaxSerializedPayloadBytes =
        kPayloadHeaderBytes + kMaxEntries * (kEntryWireOverheadBytes + SettingEntry::kMaxKeyBytes +
                                             SettingEntry::kMaxValueBytes);
    static constexpr std::size_t kMaxCheckpointBytes =
        foundation::CheckpointHeader::kEncodedBytes + kMaxSerializedPayloadBytes;

    [[nodiscard]] static constexpr bool IsValidScope(std::uint8_t rawScope) noexcept
    {
        switch (static_cast<SettingsScope>(rawScope))
        {
        case SettingsScope::System:
        case SettingsScope::User:
        case SettingsScope::App:
            return true;
        }
        return false;
    }

    [[nodiscard]] static bool IsValidKey(std::string_view key) noexcept
    {
        const std::string_view trimmed = foundation::AsciiText::TrimWhitespace(key);
        if (trimmed.empty() || trimmed.size() > SettingEntry::kMaxKeyBytes ||
            IsSeparatorChar(trimmed.front()) || IsSeparatorChar(trimmed.back()))
        {
            return false;
        }
        bool prevSep = false;
        for (const char ch : trimmed)
        {
            if (!IsAllowedKeyChar(ch) || (prevSep && IsSeparatorChar(ch)))
            {
                return false;
            }
            prevSep = IsSeparatorChar(ch);
        }
        return true;
    }

    [[nodiscard]] static bool IsValidPrefix(std::string_view prefix) noexcept
    {
        std::string_view check = foundation::AsciiText::TrimWhitespace(prefix);
        if (check.empty())
        {
            return true;
        }
        if (check.size() > SettingEntry::kMaxKeyBytes)
        {
            return false;
        }
        if (IsSeparatorChar(check.back()))
        {
            check.remove_suffix(1U);
        }
        return IsValidKey(check);
    }

    [[nodiscard]] static bool MatchesPrefix(std::string_view prefix, std::string_view key) noexcept
    {
        const std::string_view p = foundation::AsciiText::TrimWhitespace(prefix);
        const std::string_view k = foundation::AsciiText::TrimWhitespace(key);
        if (p.empty())
        {
            return true;
        }
        if (k.size() < p.size() ||
            !foundation::AsciiText::EqualsIgnoreCase(p, k.substr(0U, p.size())))
        {
            return false;
        }
        return k.size() == p.size() || IsSeparatorChar(p.back()) || IsSeparatorChar(k[p.size()]);
    }

    [[nodiscard]] foundation::Status Set(SettingsScope scope, std::string_view key,
                                         std::string_view value) noexcept;
    [[nodiscard]] foundation::Expected<std::string_view> Get(SettingsScope scope,
                                                             std::string_view key) const noexcept;
    [[nodiscard]] foundation::Status Remove(SettingsScope scope, std::string_view key) noexcept;
    [[nodiscard]] bool Contains(SettingsScope scope, std::string_view key) const noexcept
    {
        return Get(scope, key).has_value();
    }

    [[nodiscard]] foundation::Expected<std::size_t>
    RegisterObserver(SettingsScope scope, std::string_view prefix) noexcept;
    [[nodiscard]] foundation::Status UnregisterObserver(std::size_t observerId) noexcept;
    [[nodiscard]] bool IsObserverDirty(std::size_t observerId) const noexcept
    {
        return observerId > 0U && observerId <= kMaxObservers &&
               m_observers[observerId - 1U].registered && m_observers[observerId - 1U].dirty;
    }
    [[nodiscard]] bool ConsumeObserverDirty(std::size_t observerId) noexcept
    {
        if (!IsObserverDirty(observerId))
        {
            return false;
        }
        m_observers[observerId - 1U].dirty = false;
        return true;
    }

    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination,
                   std::span<std::uint8_t> scratch) const noexcept;
    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept;

    void MarkClean() noexcept { m_dirty = false; }
    void Clear() noexcept
    {
        m_entries.fill(SettingEntry{});
        for (SettingsObserverSlot& obs : m_observers)
        {
            obs.dirty = false;
        }
        m_count = 0U;
        m_revision = 0ULL;
        m_dirty = false;
    }

    [[nodiscard]] std::size_t Count() const noexcept { return m_count; }
    [[nodiscard]] std::size_t CountInScope(SettingsScope scope) const noexcept
    {
        std::size_t total = 0U;
        for (const SettingEntry& entry : m_entries)
        {
            total += (entry.occupied && entry.scope == scope) ? 1U : 0U;
        }
        return total;
    }
    [[nodiscard]] std::uint64_t Revision() const noexcept { return m_revision; }
    [[nodiscard]] bool IsDirty() const noexcept { return m_dirty; }

private:
    [[nodiscard]] static constexpr bool IsSeparatorChar(char ch) noexcept
    {
        return ch == '.' || ch == '/';
    }

    [[nodiscard]] static constexpr bool IsAllowedKeyChar(char ch) noexcept
    {
        const bool alnum =
            (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
        return alnum || ch == '_' || ch == '-' || IsSeparatorChar(ch);
    }

    [[nodiscard]] std::size_t FindIndex(SettingsScope scope, std::string_view key) const noexcept;
    [[nodiscard]] std::size_t FindFreeSlot() const noexcept;
    void MarkObserversDirty(SettingsScope scope, std::string_view key) noexcept;
    [[nodiscard]] foundation::Status
    SerializePayload(foundation::BinaryWriter& writer) const noexcept;
    [[nodiscard]] static foundation::Status DecodeEntry(foundation::BinaryReader& reader,
                                                        SettingEntry& outEntry) noexcept;
    [[nodiscard]] static foundation::Status
    DecodePayload(std::span<const std::uint8_t> payload,
                  std::array<SettingEntry, kMaxEntries>& outEntries, std::uint64_t& outRevision,
                  std::uint32_t& outCount) noexcept;

    std::array<SettingEntry, kMaxEntries> m_entries{};
    std::array<SettingsObserverSlot, kMaxObservers> m_observers{};
    std::size_t m_count{0U};
    std::uint64_t m_revision{0ULL};
    bool m_dirty{false};
};

} // namespace gbx::environment::settings_broker_service
