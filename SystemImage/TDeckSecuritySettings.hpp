// Layer: System Image | Device PIN verifier and vault policy in the settings checkpoint
#pragma once
#include "TDeckStorageClock.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellLiveContext.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include <algorithm>

namespace gbx::system_image::detail
{
namespace security_settings
{
using namespace environment::settings_broker_service;
using namespace apps::desktop_shell;
constexpr auto kScope = SettingsScope::System;
constexpr std::string_view kVerifier = "auth.verifier";
constexpr std::string_view kPolicy = "auth.policy";

inline bool Decode(std::string_view bytes, DevicePins& dest) noexcept
{
    foundation::BinaryReader reader{
        {reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()}};
    const auto version = reader.ReadU8();
    const auto panic = reader.ReadU8();
    DevicePins pins{};
    if (!version || *version != 1 || !panic || *panic > 1 || !reader.ReadBytes(pins.salt).is_ok() ||
        !reader.ReadBytes(pins.unlock).is_ok() || !reader.ReadBytes(pins.panic).is_ok() ||
        !reader.IsAtEnd())
        return false;
    pins.configured = true;
    pins.panicEnabled = *panic != 0;
    dest = pins;
    return true;
}

inline bool StorePins(SettingsStore& store, const DevicePins& pins) noexcept
{
    if (!pins.configured)
        return true;
    std::array<std::uint8_t, SettingEntry::kMaxValueBytes> buf{};
    foundation::BinaryWriter w{buf};
    if (!w.WriteU8(1).is_ok() || !w.WriteU8(pins.panicEnabled ? 1 : 0).is_ok() ||
        !w.WriteBytes(pins.salt).is_ok() || !w.WriteBytes(pins.unlock).is_ok() ||
        !w.WriteBytes(pins.panic).is_ok() ||
        !store.Set(kScope, kVerifier, {reinterpret_cast<const char*>(buf.data()), w.BytesWritten()})
             .is_ok())
        return false;
    (void)store.Remove(kScope, "auth.unlock_pin");
    (void)store.Remove(kScope, "auth.panic_pin");
    return true;
}

inline void Load(TDeckStorageClock& clock, LiveSettingsSnapshot& snap) noexcept
{
    auto& repo = clock.Settings();
    auto& store = repo.Store();
    const auto policy = store.Get(kScope, kPolicy);
    if (policy && policy->size() == 3U)
    {
        const SecurityPolicy parsed{static_cast<std::uint8_t>((*policy)[0]),
                                    static_cast<std::uint8_t>((*policy)[1]),
                                    static_cast<std::uint8_t>((*policy)[2])};
        if (parsed.Valid())
            snap.policy = parsed;
    }
    const auto verifier = store.Get(kScope, kVerifier);
    if (verifier)
    {
        (void)Decode(*verifier, snap.pins);
        return;
    }
    const auto old = store.Get(kScope, "auth.unlock_pin");
    // Legacy panic credentials were prefilled. Never arm a destructive action from them.
    if (old && snap.pins.Enroll(*old, {}) && StorePins(store, snap.pins))
        (void)repo.SaveFlashState(clock.Storage());
}

// Stage just the two security keys. A rejected save cannot poison later preference writes.
class Update
{
public:
    explicit Update(SettingsStore& store) noexcept
        : m_store(store)
    {
        SavePrevious(kPolicy, m_oldPolicy);
        SavePrevious(kVerifier, m_oldVerifier);
    }
    bool Apply(const LiveSettingsSnapshot& snap) noexcept
    {
        const auto p = snap.policy;
        const char bytes[]{static_cast<char>(p.lockMinutes), static_cast<char>(p.clipboardSeconds),
                           static_cast<char>(p.wipeFailures)};
        return p.Valid() && m_store.Set(kScope, kPolicy, {bytes, sizeof(bytes)}).is_ok() &&
               StorePins(m_store, snap.pins);
    }
    void Commit() noexcept { m_committed = true; }
    ~Update() noexcept
    {
        if (!m_committed)
        {
            Restore(kPolicy, m_oldPolicy);
            Restore(kVerifier, m_oldVerifier);
        }
    }

private:
    struct Previous
    {
        std::array<char, SettingEntry::kMaxValueBytes> bytes{};
        std::size_t size{};
    };
    void SavePrevious(std::string_view key, Previous& prior) noexcept
    {
        if (const auto v = m_store.Get(kScope, key); v)
        {
            prior.size = v->size();
            std::copy_n(v->data(), prior.size, prior.bytes.data());
        }
    }
    void Restore(std::string_view key, const Previous& prior) noexcept
    {
        if (prior.size)
            (void)m_store.Set(kScope, key, {prior.bytes.data(), prior.size});
        else
            (void)m_store.Remove(kScope, key);
    }
    SettingsStore& m_store;
    Previous m_oldPolicy{}, m_oldVerifier{};
    bool m_committed{};
};
} // namespace security_settings
} // namespace gbx::system_image::detail
