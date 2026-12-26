/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3WifiOsiTable.hpp
 *
 * Static C-compatible trampoline table bridging Espressif radio-blob
 * `wifi_osi_funcs_t` callbacks to a bound `Esp32S3WifiOsiAdapter` instance.
 *
 * Invariants:
 *   - Zero heap allocation; all backing pools live in `Esp32S3WifiOsiAdapter`.
 *   - Status callbacks return 1 on success and 0 on failure or unbound state.
 */

#pragma once

#include <cstddef>
#include <cstdint>

#include "gbx/Hardware/Realizations/Esp32S3WifiOsiAdapter.hpp"

namespace gbx::hardware::realizations
{

/// @brief C-compatible timer callback invoked by the Wi-Fi OSI trampoline layer.
using WifiOsiTimerCb = void (*)(void* context) noexcept;

/// @brief C-compatible function-pointer table mirroring Espressif `wifi_osi_funcs_t`.
///
/// Status-returning callbacks follow the Espressif convention: `1` = ok, `0` = failure/unbound.
struct GbxWifiOsiFuncsTable
{
    void* (*malloc)(std::size_t sizeBytes) noexcept;
    void* (*realloc)(void* pointer, std::size_t newSizeBytes) noexcept;
    void (*free)(void* pointer) noexcept;
    void* (*semphrCreate)(std::uint32_t maxCount, std::uint32_t initialCount) noexcept;
    std::int32_t (*semphrTake)(void* semaphore, std::uint32_t blockTimeTicks) noexcept;
    std::int32_t (*semphrGive)(void* semaphore) noexcept;
    void* (*mutexCreate)() noexcept;
    void (*mutexDelete)(void* mutex) noexcept;
    std::int32_t (*mutexLock)(void* mutex) noexcept;
    std::int32_t (*mutexUnlock)(void* mutex) noexcept;
    void* (*queueCreate)(std::uint32_t queueLength, std::uint32_t itemSizeBytes) noexcept;
    std::int32_t (*queueSend)(void* queue, const void* item, std::uint32_t blockTimeTicks) noexcept;
    std::int32_t (*queueRecv)(void* queue, void* outItem, std::uint32_t blockTimeTicks) noexcept;
    void* (*timerCreate)(WifiOsiTimerCb callback, void* context) noexcept;
    std::int32_t (*timerArm)(void* timer, std::uint64_t periodUs, bool periodic) noexcept;
    std::uint32_t (*enterCritical)() noexcept;
    void (*exitCritical)(std::uint32_t savedState) noexcept;
    std::uint64_t (*getTimeUs)() noexcept;
};

/// @brief Binds (or clears when `nullptr`) the adapter backing `GetWifiOsiFuncsTable()`.
void BindWifiOsiAdapter(Esp32S3WifiOsiAdapter* adapter) noexcept;

/// @brief Returns the static C-compatible Wi-Fi OSI trampoline table.
[[nodiscard]] const GbxWifiOsiFuncsTable* GetWifiOsiFuncsTable() noexcept;

} // namespace gbx::hardware::realizations
