/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   KeymasterPersistence.cpp
 *
 * Hardware eFuse HMAC device-binding hook, verifier checkpoint persistence
 * (`/flash/sys/keymaster.bin`), and real persistent Panic Wipe orchestration for
 * `KeymasterStore`.
 *
 * Invariants:
 *   - Strict 4-layer boundary: zero direct `Hardware/` or `Kernel/` includes.
 *   - Keeps `libGbxEnvironment.a` linkable without host runtime shims by using
 *     injected `KeymasterStorageHooks` (wired to `Api/Storage` via
 *     `KeymasterVfsHooks.hpp` at OS/service composition time).
 *   - All temporary key material and checkpoint buffers live on bounded stack
 *     frames and are zeroized before return.
 */

#include "gbx/Environment/SecurityVaultService/KeymasterStore.hpp"

#include <cstring>

namespace gbx::environment::security_vault_service
{
using api::security::ScopedMemoryZeroizer;
using foundation::Status;
using foundation::StatusCode;

void KeymasterStore::BindHardwareHmac(DeviceHmacBindFn callback, void* userContext) noexcept
{
    m_hwHmacFn = callback;
    m_hwHmacCtx = userContext;
}

Status KeymasterStore::ComputePinKeyInput(std::span<const std::uint8_t> salt,
                                          std::string_view rawPin,
                                          std::span<std::uint8_t, kKeyBytes> outKeyInput,
                                          bool& outUsedHwBinding) const noexcept
{
    if (m_hwHmacFn == nullptr)
    {
        outUsedHwBinding = false;
        return Status::ok();
    }
    std::array<std::uint8_t, kSaltBytes + kMaxPinBytes> bindingMsg{};
    ScopedMemoryZeroizer guard{std::span<std::uint8_t>{bindingMsg}};
    if (salt.size() > kSaltBytes || rawPin.size() > kMaxPinBytes)
    {
        outUsedHwBinding = false;
        return StatusCode::InvalidArgument;
    }
    std::memcpy(bindingMsg.data(), salt.data(), salt.size());
    if (!rawPin.empty())
    {
        std::memcpy(bindingMsg.data() + salt.size(), rawPin.data(), rawPin.size());
    }
    const Status st =
        m_hwHmacFn(m_hwHmacCtx, {bindingMsg.data(), salt.size() + rawPin.size()}, outKeyInput);
    outUsedHwBinding = st.is_ok();
    return st;
}

Status KeymasterStore::PersistToFlash(std::string_view path) const noexcept
{
    if (m_storageHooks.writeFile == nullptr)
    {
        return StatusCode::NotSupported;
    }
    std::array<std::uint8_t, kMaxCheckpointBytes> envelope{};
    std::array<std::uint8_t, kCheckpointPayloadBytes> scratch{};
    ScopedMemoryZeroizer envGuard{std::span<std::uint8_t>{envelope}};
    ScopedMemoryZeroizer scratchGuard{std::span<std::uint8_t>{scratch}};

    const auto written = SaveVerifierCheckpoint(envelope, scratch);
    if (!written.has_value())
    {
        return written.error();
    }
    return m_storageHooks.writeFile(m_storageHooks.userContext, path,
                                    {envelope.data(), written.value()});
}

Status KeymasterStore::LoadFromFlash(std::string_view path) noexcept
{
    if (m_storageHooks.readFile == nullptr)
    {
        return StatusCode::NotSupported;
    }
    std::array<std::uint8_t, kMaxCheckpointBytes> envelope{};
    ScopedMemoryZeroizer envGuard{std::span<std::uint8_t>{envelope}};

    const auto readRes = m_storageHooks.readFile(m_storageHooks.userContext, path, envelope);
    if (!readRes.has_value())
    {
        return readRes.error();
    }
    return LoadVerifierCheckpoint({envelope.data(), readRes.value()});
}

Status KeymasterStore::ExecutePanicStorageWipe() noexcept
{
    m_panicWipeDone = true;
    Status firstErr = Status::ok();
    const std::array<std::string_view, 3U> secretFiles{
        kDefaultPersistPath,
        kFlashVerifiersPath,
        kSdVaultPath,
    };

    if (m_storageHooks.scrubFile != nullptr)
    {
        for (const std::string_view path : secretFiles)
        {
            const Status st = m_storageHooks.scrubFile(m_storageHooks.userContext, path);
            if (!st.is_ok() && st.code() != StatusCode::NotFound && firstErr.is_ok())
            {
                firstErr = st;
            }
        }
    }

    if (m_storageHooks.purgeDir != nullptr)
    {
        const Status st = m_storageHooks.purgeDir(m_storageHooks.userContext, kSdCacheDir);
        if (!st.is_ok() && st.code() != StatusCode::NotFound && firstErr.is_ok())
        {
            firstErr = st;
        }
    }
    return firstErr;
}

} // namespace gbx::environment::security_vault_service
