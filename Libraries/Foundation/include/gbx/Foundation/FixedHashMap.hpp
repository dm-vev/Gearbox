/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   FixedHashMap.hpp
 *
 * Zero-heap open-addressing hash map with power-of-two capacity, tombstone deletion, and
 * a 75% load-factor guard to keep linear probing bounded. Caller must synchronize
 * concurrent mutations.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "gbx/Foundation/Hash.hpp"

namespace gbx::foundation
{

/// @brief Zero-heap open-addressing hash map (power-of-two capacity, <= 75% load factor).
template <typename Key, typename Value, std::size_t Capacity, typename Hasher = DefaultHasher<Key>>
class FixedHashMap
{
    static_assert(Capacity >= 4 && ((Capacity & (Capacity - 1)) == 0),
                  "FixedHashMap Capacity must be a power of two >= 4");

public:
    constexpr FixedHashMap() noexcept = default;

    [[nodiscard]] std::size_t size() const noexcept { return active_count_; }
    [[nodiscard]] static constexpr std::size_t capacity() noexcept { return Capacity; }
    [[nodiscard]] bool empty() const noexcept { return active_count_ == 0; }

    [[nodiscard]] Value* find(const Key& key) noexcept
    {
        const std::size_t idx = find_slot(key);
        return (idx != kNotFound) ? &slots_[idx].value : nullptr;
    }

    [[nodiscard]] const Value* find(const Key& key) const noexcept
    {
        const std::size_t idx = find_slot(key);
        return (idx != kNotFound) ? &slots_[idx].value : nullptr;
    }

    /// @brief Inserts or updates `key`; returns false if load factor would exceed 75%.
    bool insert_or_assign(const Key& key, Value value) noexcept
    {
        // Keep load factor <= 75% to guarantee fast probing.
        if (active_count_ * 4 >= Capacity * 3 && find_slot(key) == kNotFound)
        {
            return false;
        }
        const std::size_t start = static_cast<std::size_t>(Hasher::hash(key)) & kMask;
        std::size_t first_tombstone = kNotFound;

        for (std::size_t step = 0; step < Capacity; ++step)
        {
            const std::size_t idx = (start + step) & kMask;
            auto& slot = slots_[idx];
            if (slot.state == SlotState::Occupied)
            {
                if (slot.key == key)
                {
                    slot.value = std::move(value);
                    return true;
                }
            }
            else if (slot.state == SlotState::Tombstone)
            {
                if (first_tombstone == kNotFound)
                {
                    first_tombstone = idx;
                }
            }
            else
            {
                const std::size_t target = (first_tombstone != kNotFound) ? first_tombstone : idx;
                slots_[target].key = key;
                slots_[target].value = std::move(value);
                slots_[target].state = SlotState::Occupied;
                ++active_count_;
                return true;
            }
        }
        if (first_tombstone != kNotFound)
        {
            slots_[first_tombstone].key = key;
            slots_[first_tombstone].value = std::move(value);
            slots_[first_tombstone].state = SlotState::Occupied;
            ++active_count_;
            return true;
        }
        return false;
    }

    /// @brief Marks the slot for `key` as a tombstone; returns false if absent.
    bool erase(const Key& key) noexcept
    {
        const std::size_t idx = find_slot(key);
        if (idx == kNotFound)
        {
            return false;
        }
        slots_[idx].state = SlotState::Tombstone;
        slots_[idx].value = Value{};
        --active_count_;
        return true;
    }

    void clear() noexcept
    {
        for (auto& slot : slots_)
        {
            slot.state = SlotState::Empty;
            slot.value = Value{};
        }
        active_count_ = 0;
    }

private:
    enum class SlotState : std::uint8_t
    {
        Empty = 0,
        Occupied = 1,
        Tombstone = 2
    };

    struct Slot
    {
        Key key{};
        Value value{};
        SlotState state{SlotState::Empty};
    };

    static constexpr std::size_t kMask = Capacity - 1;
    static constexpr std::size_t kNotFound = static_cast<std::size_t>(-1);

    [[nodiscard]] std::size_t find_slot(const Key& key) const noexcept
    {
        const std::size_t start = static_cast<std::size_t>(Hasher::hash(key)) & kMask;
        for (std::size_t step = 0; step < Capacity; ++step)
        {
            const std::size_t idx = (start + step) & kMask;
            const auto& slot = slots_[idx];
            if (slot.state == SlotState::Empty)
            {
                return kNotFound;
            }
            if (slot.state == SlotState::Occupied && slot.key == key)
            {
                return idx;
            }
        }
        return kNotFound;
    }

    std::array<Slot, Capacity> slots_{};
    std::size_t active_count_{0};
};

} // namespace gbx::foundation
