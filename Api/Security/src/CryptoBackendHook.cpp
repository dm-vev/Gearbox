/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   CryptoBackendHook.cpp
 *
 * Lock-free atomic storage for the optional process-wide hardware crypto
 * backend hook pointer using acquire/release ordering.
 */

#include "gbx/Api/Security/CryptoBackendHook.hpp"

#include <atomic>

namespace gbx::api::security
{

namespace
{

std::atomic<const CryptoHardwareBackend*> g_activeBackend{nullptr};

} // namespace

void RegisterCryptoBackend(const CryptoHardwareBackend* backend) noexcept
{
    g_activeBackend.store(backend, std::memory_order_release);
}

const CryptoHardwareBackend* ActiveCryptoBackend() noexcept
{
    return g_activeBackend.load(std::memory_order_acquire);
}

} // namespace gbx::api::security
