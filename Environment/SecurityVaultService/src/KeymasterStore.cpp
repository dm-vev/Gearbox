/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   KeymasterStore.cpp
 *
 * Constant-time PIN evaluation, HKDF session key derivation, key slot AEAD/HMAC
 * operations, and verifier checkpoint persistence for KeymasterStore.
 */
#include "gbx/Environment/SecurityVaultService/KeymasterStore.hpp"

#include <cstring>

#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"

namespace gbx::environment::security_vault_service
{

using namespace api::security;
using namespace foundation;

namespace
{

constexpr std::size_t kPrimaryIdx = 0U, kDecoyIdx = 1U, kPanicIdx = 2U;

[[nodiscard]] std::span<const std::uint8_t> TextBytes(std::string_view t) noexcept
{
    return {reinterpret_cast<const std::uint8_t*>(t.data()), t.size()};
}

[[nodiscard]] bool ValidPinLen(std::string_view p) noexcept
{
    return p.size() >= KeymasterStore::kMinPinBytes && p.size() <= KeymasterStore::kMaxPinBytes;
}

} // namespace

KeymasterStore::KeymasterStore(const KeymasterConfig& config) noexcept
    : m_config(config)
{
    m_config.pbkdf2Iterations = m_config.pbkdf2Iterations == 0U ? 1U : m_config.pbkdf2Iterations;
    if (m_config.maxCooldownMs < m_config.baseCooldownMs)
    {
        m_config.maxCooldownMs = m_config.baseCooldownMs;
    }
}

Status KeymasterStore::ProvisionPins(std::string_view primaryPin, std::string_view decoyPin,
                                     std::string_view panicPin, EntropyMonitor& entropy) noexcept
{
    if (!ValidPinLen(primaryPin) || !ValidPinLen(decoyPin) || !ValidPinLen(panicPin) ||
        constant_time_equals_text(primaryPin, decoyPin) ||
        constant_time_equals_text(primaryPin, panicPin) ||
        constant_time_equals_text(decoyPin, panicPin))
    {
        return StatusCode::InvalidArgument;
    }
    if (!entropy.IsHealthy())
    {
        return StatusCode::HardwareFault;
    }
    const std::array<std::string_view, kPinSlotCount> raw = {primaryPin, decoyPin, panicPin};
    std::array<PinVerifier, kPinSlotCount> staged{};
    for (std::size_t i = 0U; i < kPinSlotCount; ++i)
    {
        auto st = entropy.Generate(staged[i].salt);
        std::array<std::uint8_t, kKeyBytes> boundKey{};
        ScopedMemoryZeroizer boundGuard{std::span<std::uint8_t>{boundKey}};
        bool usedHw = false;
        if (st.is_ok())
        {
            st = ComputePinKeyInput(staged[i].salt, raw[i], boundKey, usedHw);
        }
        if (st.is_ok())
        {
            const auto pwSpan =
                usedHw ? std::span<const std::uint8_t>{boundKey} : TextBytes(raw[i]);
            st = HmacEngine::Pbkdf2Derive(pwSpan, staged[i].salt, m_config.pbkdf2Iterations,
                                          staged[i].hash);
        }
        if (!st.is_ok())
        {
            secure_zero_memory(staged.data(), sizeof(staged));
            return st;
        }
    }
    WipeVolatileKeys();
    m_pins = staged;
    secure_zero_memory(staged.data(), sizeof(staged));
    m_failedAttempts = 0U;
    m_cooldownUntilMs = 0ULL;
    m_panicWipeDone = false;
    m_mode = KeymasterMode::Locked;
    return Status::ok();
}

Expected<PinOutcome> KeymasterStore::SubmitPin(std::string_view pin, std::uint64_t nowMs) noexcept
{
    if (m_mode == KeymasterMode::Unprovisioned || m_mode == KeymasterMode::PanicWiped)
    {
        return Status{StatusCode::InvalidState};
    }
    if (nowMs < m_cooldownUntilMs)
    {
        return PinOutcome::CooldownActive;
    }
    std::array<std::uint8_t, kVerifierBytes> cand{};
    ScopedMemoryZeroizer candGuard{cand};
    std::array<std::uint8_t, kPinSlotCount> match{};
    // Always evaluate all 3 verifiers without early exit.
    for (std::size_t i = 0U; i < kPinSlotCount; ++i)
    {
        std::array<std::uint8_t, kKeyBytes> boundKey{};
        ScopedMemoryZeroizer boundGuard{std::span<std::uint8_t>{boundKey}};
        bool usedHw = false;
        if (const auto bst = ComputePinKeyInput(m_pins[i].salt, pin, boundKey, usedHw);
            !bst.is_ok())
        {
            return bst;
        }
        const auto pwSpan = usedHw ? std::span<const std::uint8_t>{boundKey} : TextBytes(pin);
        if (const auto st =
                HmacEngine::Pbkdf2Derive(pwSpan, m_pins[i].salt, m_config.pbkdf2Iterations, cand);
            !st.is_ok())
        {
            return st;
        }
        match[i] = constant_time_equals(cand, m_pins[i].hash) ? 1U : 0U;
    }
    if (match[kPanicIdx] != 0U)
    {
        EmergencyPanicWipe();
        return PinOutcome::PanicWiped;
    }
    if (match[kDecoyIdx] != 0U || match[kPrimaryIdx] != 0U)
    {
        const bool decoy = match[kDecoyIdx] != 0U;
        const std::size_t idx = decoy ? kDecoyIdx : kPrimaryIdx;
        WipeVolatileKeys();
        if (decoy)
        {
            NotifyWipeCallbacks(false);
        }
        if (const auto ks = HmacEngine::HkdfDerive(
                m_pins[idx].salt, m_pins[idx].hash,
                TextBytes(decoy ? "gbx-decoy-v1" : "gbx-primary-v1"), m_sessionKey);
            !ks.is_ok())
        {
            m_mode = KeymasterMode::Locked;
            return ks;
        }
        m_failedAttempts = 0U;
        m_cooldownUntilMs = 0ULL;
        m_mode = decoy ? KeymasterMode::DecoyActive : KeymasterMode::PrimaryActive;
        return decoy ? PinOutcome::DecoyUnlocked : PinOutcome::PrimaryUnlocked;
    }
    ++m_failedAttempts;
    const std::uint64_t cd = ComputeCooldownMs();
    if (cd == 0ULL)
    {
        m_cooldownUntilMs = 0ULL;
    }
    else
    {
        constexpr std::uint64_t kMaxU64 = ~std::uint64_t{0};
        m_cooldownUntilMs = (cd > kMaxU64 - nowMs) ? kMaxU64 : (nowMs + cd);
    }
    return PinOutcome::Invalid;
}

void KeymasterStore::ZeroizeAllMaterial() noexcept
{
    WipeVolatileKeys();
    for (KeySlot& s : m_slots)
    {
        s.meta = KeySlotMetadata{};
        s.isDecoy = false;
    }
    for (PinVerifier& v : m_pins)
    {
        secure_zero_bytes(v.salt);
        secure_zero_bytes(v.hash);
    }
    m_failedAttempts = 0U;
    m_cooldownUntilMs = 0ULL;
}

void KeymasterStore::EmergencyPanicWipe() noexcept
{
    ZeroizeAllMaterial();
    m_mode = KeymasterMode::PanicWiped;
    (void)ExecutePanicStorageWipe();
    NotifyWipeCallbacks(true);
}

Expected<KeySlotHandle> KeymasterStore::GenerateSlotKey(KeyDomain domain, std::string_view label,
                                                        EntropyMonitor& entropy) noexcept
{
    const std::string_view trimmed = AsciiText::TrimWhitespace(label);
    if (m_mode != KeymasterMode::PrimaryActive && m_mode != KeymasterMode::DecoyActive)
    {
        return Status{StatusCode::InvalidState};
    }
    if (static_cast<std::uint8_t>(domain) > static_cast<std::uint8_t>(KeyDomain::Backup) ||
        trimmed.empty() || trimmed.size() > KeySlotMetadata::kMaxLabelBytes)
    {
        return Status{StatusCode::InvalidArgument};
    }
    if (!entropy.IsHealthy())
    {
        return Status{StatusCode::HardwareFault};
    }
    const bool decoy = (m_mode == KeymasterMode::DecoyActive);
    std::size_t freeIdx = kMaxKeySlots;
    for (std::size_t i = 0U; i < kMaxKeySlots; ++i)
    {
        const KeySlot& s = m_slots[i];
        const bool used = s.meta.occupied && s.meta.active;
        if (used && s.meta.domain == domain && s.isDecoy == decoy &&
            AsciiText::EqualsIgnoreCase({s.meta.label.data(), s.meta.labelLen}, trimmed))
        {
            return Status{StatusCode::AlreadyExists};
        }
        freeIdx = (!used && freeIdx == kMaxKeySlots) ? i : freeIdx;
    }
    if (freeIdx == kMaxKeySlots)
    {
        return Status{StatusCode::OutOfMemory};
    }
    KeySlot& slot = m_slots[freeIdx];
    if (const auto st = entropy.Generate(slot.secret); !st.is_ok())
    {
        secure_zero_bytes(slot.secret);
        return st;
    }
    slot.meta = {domain, true, true, m_nextGeneration++, static_cast<std::uint8_t>(trimmed.size()),
                 {}};
    std::memcpy(slot.meta.label.data(), trimmed.data(), trimmed.size());
    slot.isDecoy = decoy;
    return KeySlotHandle{static_cast<std::uint8_t>(freeIdx), slot.meta.generation};
}

Status
KeymasterStore::EncryptWithSlot(KeySlotHandle h, KeyDomain dom, std::span<const std::uint8_t> nonce,
                                std::span<const std::uint8_t> aad, std::span<const std::uint8_t> pt,
                                std::span<std::uint8_t> ct,
                                std::span<std::uint8_t, Aes256Cipher::kTagBytes> tag) const noexcept
{
    const KeySlot* s = ResolveSlot(h, dom);
    Aes256Cipher c{};
    if (s == nullptr || !c.SetKey(s->secret).is_ok())
    {
        return s == nullptr ? StatusCode::AccessDenied : StatusCode::InvalidArgument;
    }
    return c.SealGcm(nonce, aad, pt, ct, tag);
}

Status KeymasterStore::DecryptWithSlot(KeySlotHandle h, KeyDomain dom,
                                       std::span<const std::uint8_t> nonce,
                                       std::span<const std::uint8_t> aad,
                                       std::span<const std::uint8_t> ct,
                                       std::span<const std::uint8_t> tag,
                                       std::span<std::uint8_t> pt) const noexcept
{
    const KeySlot* s = ResolveSlot(h, dom);
    Aes256Cipher c{};
    if (s == nullptr || !c.SetKey(s->secret).is_ok())
    {
        secure_zero_bytes(pt);
        return s == nullptr ? StatusCode::AccessDenied : StatusCode::InvalidArgument;
    }
    return c.OpenGcm(nonce, aad, ct, tag, pt);
}

Status
KeymasterStore::SignWithSlot(KeySlotHandle h, KeyDomain dom, std::span<const std::uint8_t> msg,
                             std::span<std::uint8_t, HmacEngine::kTagBytes> mac) const noexcept
{
    const KeySlot* s = ResolveSlot(h, dom);
    HmacEngine hmac{};
    if (s == nullptr || !hmac.Init(s->secret).is_ok() || !hmac.Update(msg).is_ok())
    {
        secure_zero_bytes(mac);
        return s == nullptr ? StatusCode::AccessDenied : StatusCode::CryptographicError;
    }
    return hmac.Finalize(mac);
}

Expected<std::size_t>
KeymasterStore::SaveVerifierCheckpoint(std::span<std::uint8_t> dst,
                                       std::span<std::uint8_t> scratch) const noexcept
{
    if (m_mode == KeymasterMode::Unprovisioned || m_mode == KeymasterMode::PanicWiped)
    {
        return Status{StatusCode::InvalidState};
    }
    BinaryWriter w{scratch};
    bool ok = w.WriteU32(m_config.pbkdf2Iterations).is_ok() &&
              w.WriteU32(m_failedAttempts).is_ok() && w.WriteU64(m_cooldownUntilMs).is_ok();
    for (const PinVerifier& v : m_pins)
    {
        ok = ok && w.WriteBytes(v.salt).is_ok() && w.WriteBytes(v.hash).is_ok();
    }
    return ok ? CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion,
                                         w.WrittenSpan(), dst)
              : Expected<std::size_t>{w.GetStatus().is_ok() ? Status{StatusCode::BufferTooSmall}
                                                            : w.GetStatus()};
}

Status KeymasterStore::LoadVerifierCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept
{
    const auto payload =
        CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchemaVersion, envelopeBytes);
    if (!payload.has_value() || payload.value().size() != kCheckpointPayloadBytes)
    {
        return !payload.has_value() ? payload.error() : Status{StatusCode::CheckpointCorrupt};
    }
    BinaryReader r{payload.value()};
    const auto iter = r.ReadU32();
    const auto fails = r.ReadU32();
    const auto cd = r.ReadU64();
    std::array<PinVerifier, kPinSlotCount> staged{};
    bool ok = iter.has_value() && fails.has_value() && cd.has_value() && iter.value() > 0U;
    for (PinVerifier& v : staged)
    {
        ok = ok && r.ReadBytes(v.salt).is_ok() && r.ReadBytes(v.hash).is_ok();
    }
    if (!ok)
    {
        secure_zero_memory(staged.data(), sizeof(staged));
        return StatusCode::CheckpointCorrupt;
    }
    WipeVolatileKeys();
    m_config.pbkdf2Iterations = iter.value();
    m_failedAttempts = fails.value();
    m_cooldownUntilMs = cd.value();
    m_pins = staged;
    secure_zero_memory(staged.data(), sizeof(staged));
    m_mode = KeymasterMode::Locked;
    return Status::ok();
}

} // namespace gbx::environment::security_vault_service
