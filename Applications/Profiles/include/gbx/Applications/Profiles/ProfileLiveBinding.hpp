/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: Profiles
 * File:   ProfileLiveBinding.hpp
 *
 * Applies live Nokia profile policy (`ProfilePolicy`: audio alerts, vibration,
 * LoRa RX/TX, Wi-Fi auto-sync/burst, backlight percent, sync interval) to a
 * real platform policy target and persists the active profile to
 * `/sd/sys/profile.ckpt`.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Zero static mutable `.bss`/`.data`.
 *   - Timed silent expiry automatically re-applies fallback profile policy.
 *
 * Concurrency:
 *   - Single-threaded app-loop ownership.
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/Profiles/ProfileSwitcherModel.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::profiles
{

/// @brief Platform target receiving real audio, radio, backlight, and sync policy updates.
class IProfilePolicyTarget
{
public:
    virtual ~IProfilePolicyTarget() noexcept = default;

    [[nodiscard]] virtual foundation::Status ApplyPolicy(const ProfilePolicy& policy) noexcept = 0;

    [[nodiscard]] virtual foundation::Status
    WriteState(std::string_view path, std::span<const std::uint8_t> data) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ReadState(std::string_view path, std::span<std::uint8_t> outData) noexcept = 0;
};

/// @brief Connects `ProfileSwitcherModel` to live hardware policy and `/sd/sys/profile.ckpt`.
class ProfileLiveBinding
{
public:
    static constexpr std::string_view kStatePath = "/sd/sys/profile.ckpt";

    ProfileLiveBinding(ProfileSwitcherModel& model, IProfilePolicyTarget& target) noexcept
        : m_model(model)
        , m_target(target)
    {
    }

    /// @brief Selects `id` and immediately pushes its policy to audio/radio/backlight services.
    [[nodiscard]] foundation::Status ApplyProfile(ProfileId id) noexcept
    {
        m_model.SetProfile(id);
        m_cursor = static_cast<std::size_t>(id);
        return m_target.ApplyPolicy(m_model.ActivePolicy());
    }

    /// @brief Activates timed Silent override and applies Silent policy immediately.
    [[nodiscard]] foundation::Status ActivateTimedSilent(std::uint64_t nowMs,
                                                         std::uint64_t durationMs) noexcept
    {
        if (const auto st = m_model.ActivateTimedSilent(nowMs, durationMs); !st.is_ok())
        {
            return st;
        }
        return m_target.ApplyPolicy(m_model.ActivePolicy());
    }

    /// @brief Advances timed overrides and re-applies fallback profile policy on expiry.
    [[nodiscard]] foundation::Status Tick(std::uint64_t nowMs) noexcept
    {
        if (m_model.Tick(nowMs))
        {
            m_cursor = static_cast<std::size_t>(m_model.ActiveProfile());
            return m_target.ApplyPolicy(m_model.ActivePolicy());
        }
        return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Status SaveState(std::span<std::uint8_t> envScratch) noexcept
    {
        const auto n = m_model.SaveCheckpoint(envScratch);
        if (!n.has_value())
        {
            return n.error();
        }
        return m_target.WriteState(kStatePath,
                                   envScratch.subspan(0U, std::min(n.value(), envScratch.size())));
    }

    [[nodiscard]] foundation::Status LoadState(std::span<std::uint8_t> envScratch) noexcept
    {
        const auto n = m_target.ReadState(kStatePath, envScratch);
        if (!n.has_value())
        {
            return n.error();
        }
        if (const auto st = m_model.RestoreCheckpoint(
                envScratch.subspan(0U, std::min(n.value(), envScratch.size())));
            !st.is_ok())
        {
            return st;
        }
        m_cursor = static_cast<std::size_t>(m_model.ActiveProfile());
        return m_target.ApplyPolicy(m_model.ActivePolicy());
    }

    void MoveCursor(std::int32_t delta) noexcept
    {
        m_cursor = static_cast<std::size_t>(std::clamp<std::int64_t>(
            static_cast<std::int64_t>(m_cursor) + delta, 0,
            static_cast<std::int64_t>(ProfileSwitcherModel::kProfileCount - 1U)));
    }

    [[nodiscard]] std::size_t CursorIndex() const noexcept { return m_cursor; }

private:
    ProfileSwitcherModel& m_model;
    IProfilePolicyTarget& m_target;
    std::size_t m_cursor{0U};
};

} // namespace gbx::apps::profiles
