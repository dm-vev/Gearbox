/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 3 — Environment Daemon (World1) | Module: GbxEnvironment
 * File:   KeymasterStore.hpp
 * Domain-isolated Keymaster store: zero raw key export, constant-time PINs,
 * exponential cooldown, volatile wipe callbacks, and verifier checkpoints.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Security/Aes256Cipher.hpp"
#include "gbx/Api/Security/EntropyMonitor.hpp"
#include "gbx/Api/Security/HmacEngine.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::security_vault_service
{

enum class KeyDomain : std::uint8_t
{
    Vault = 0U,
    Ssh = 1U,
    Tls = 2U,
    Mesh = 3U,
    Backup = 4U,
};

enum class PinOutcome : std::uint8_t
{
    Invalid = 0U,
    PrimaryUnlocked = 1U,
    DecoyUnlocked = 2U,
    PanicWiped = 3U,
    CooldownActive = 4U,
};

enum class KeymasterMode : std::uint8_t
{
    Unprovisioned = 0U,
    Locked = 1U,
    PrimaryActive = 2U,
    DecoyActive = 3U,
    PanicWiped = 4U,
};

using WipeCallback = void (*)(void* userContext, KeyDomain domain, bool isPanic) noexcept;

/// @brief Hardware-abstracted device-binding HMAC callback (e.g. ESP32-S3 eFuse HMAC_UP slot).
using DeviceHmacBindFn = foundation::Status (*)(void* userContext,
                                                std::span<const std::uint8_t> message,
                                                std::span<std::uint8_t, 32U> outDigest) noexcept;

/// @brief Optional storage backend hooks for persisting Keymaster checkpoints and panic scrubbing.
struct KeymasterStorageHooks
{
    void* userContext{nullptr};
    foundation::Status (*writeFile)(void* ctx, std::string_view path,
                                    std::span<const std::uint8_t> data) noexcept {nullptr};
    foundation::Expected<std::size_t> (*readFile)(void* ctx, std::string_view path,
                                                  std::span<std::uint8_t> dst) noexcept {nullptr};
    foundation::Status (*scrubFile)(void* ctx, std::string_view path) noexcept {nullptr};
    foundation::Status (*purgeDir)(void* ctx, std::string_view dirPath) noexcept {nullptr};
};

struct KeymasterConfig
{
    std::uint32_t pbkdf2Iterations{1000U};
    std::uint32_t freeAttemptsBeforeCooldown{3U};
    std::uint64_t baseCooldownMs{1000ULL};
    std::uint64_t maxCooldownMs{60000ULL};
};

struct KeySlotHandle
{
    std::uint8_t index{0xFFU};
    std::uint32_t generation{0U};

    [[nodiscard]] constexpr bool IsValid() const noexcept { return index != 0xFFU; }
};

struct KeySlotMetadata
{
    static constexpr std::size_t kMaxLabelBytes = 24U;

    KeyDomain domain{KeyDomain::Vault};
    bool occupied{false};
    bool active{false};
    std::uint32_t generation{0U};
    std::uint8_t labelLen{0U};
    std::array<char, kMaxLabelBytes> label{};
};

/// @brief Domain-isolated Keymaster store with zero raw key export, constant-time PINs, and wipe
/// hooks.
class KeymasterStore
{
public:
    static constexpr std::size_t kMaxKeySlots = 8U;
    static constexpr std::size_t kMaxWipeCallbacks = 8U;
    static constexpr std::size_t kKeyBytes = 32U;
    static constexpr std::size_t kSaltBytes = 16U;
    static constexpr std::size_t kVerifierBytes = 32U;
    static constexpr std::size_t kMinPinBytes = 4U;
    static constexpr std::size_t kMaxPinBytes = 32U;
    static constexpr std::size_t kPinSlotCount = 3U;
    static constexpr std::uint32_t kCheckpointMagic = 0x54534D4BU;
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;
    static constexpr std::size_t kCheckpointPayloadBytes =
        16U + kPinSlotCount * (kSaltBytes + kVerifierBytes);
    static constexpr std::size_t kMaxCheckpointBytes =
        foundation::CheckpointHeader::kEncodedBytes + kCheckpointPayloadBytes;
    static constexpr std::string_view kDefaultPersistPath = "/flash/sys/keymaster.bin";
    static constexpr std::string_view kFlashVerifiersPath = "/flash/config/vault_verifiers.bin";
    static constexpr std::string_view kSdVaultPath = "/sd/sys/vault.enc";
    static constexpr std::string_view kSdCacheDir = "/sd/sys/cache";

    explicit KeymasterStore(const KeymasterConfig& config = {}) noexcept;
    ~KeymasterStore() noexcept { ZeroizeAllMaterial(); }

    KeymasterStore(const KeymasterStore&) = delete;
    KeymasterStore& operator=(const KeymasterStore&) = delete;
    KeymasterStore(KeymasterStore&&) = delete;
    KeymasterStore& operator=(KeymasterStore&&) = delete;

    [[nodiscard]] foundation::Status ProvisionPins(std::string_view primaryPin,
                                                   std::string_view decoyPin,
                                                   std::string_view panicPin,
                                                   api::security::EntropyMonitor& entropy) noexcept;

    [[nodiscard]] foundation::Status RegisterWipeCallback(WipeCallback callback,
                                                          void* userContext) noexcept
    {
        if (callback == nullptr)
        {
            return foundation::StatusCode::InvalidArgument;
        }
        if (m_hookCount >= kMaxWipeCallbacks)
        {
            return foundation::StatusCode::QueueFull;
        }
        m_hooks[m_hookCount++] = WipeHook{callback, userContext};
        return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Expected<PinOutcome> SubmitPin(std::string_view pin,
                                                             std::uint64_t nowMs) noexcept;

    void LockSession() noexcept
    {
        WipeVolatileKeys();
        if (m_mode == KeymasterMode::PrimaryActive || m_mode == KeymasterMode::DecoyActive)
        {
            m_mode = KeymasterMode::Locked;
        }
        NotifyWipeCallbacks(false);
    }
    void EmergencyPanicWipe() noexcept;

    [[nodiscard]] foundation::Expected<KeySlotHandle>
    GenerateSlotKey(KeyDomain domain, std::string_view label,
                    api::security::EntropyMonitor& entropy) noexcept;

    [[nodiscard]] foundation::Status EncryptWithSlot(
        KeySlotHandle h, KeyDomain dom, std::span<const std::uint8_t> nonce,
        std::span<const std::uint8_t> aad, std::span<const std::uint8_t> pt,
        std::span<std::uint8_t> ct,
        std::span<std::uint8_t, api::security::Aes256Cipher::kTagBytes> tag) const noexcept;

    [[nodiscard]] foundation::Status
    DecryptWithSlot(KeySlotHandle h, KeyDomain dom, std::span<const std::uint8_t> nonce,
                    std::span<const std::uint8_t> aad, std::span<const std::uint8_t> ct,
                    std::span<const std::uint8_t> tag, std::span<std::uint8_t> pt) const noexcept;

    [[nodiscard]] foundation::Status
    SignWithSlot(KeySlotHandle h, KeyDomain dom, std::span<const std::uint8_t> msg,
                 std::span<std::uint8_t, api::security::HmacEngine::kTagBytes> mac) const noexcept;

    [[nodiscard]] foundation::Status DestroySlot(KeySlotHandle handle,
                                                 KeyDomain expectedDomain) noexcept
    {
        if (ResolveSlot(handle, expectedDomain) == nullptr)
        {
            return foundation::StatusCode::AccessDenied;
        }
        api::security::secure_zero_bytes(m_slots[handle.index].secret);
        m_slots[handle.index].meta = KeySlotMetadata{};
        m_slots[handle.index].isDecoy = false;
        return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Expected<std::size_t>
    SaveVerifierCheckpoint(std::span<std::uint8_t> dst,
                           std::span<std::uint8_t> scratch) const noexcept;

    [[nodiscard]] foundation::Status
    LoadVerifierCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept;

    /// @brief Binds an eFuse-backed hardware HMAC callback used to pepper PINs before KDF.
    void BindHardwareHmac(DeviceHmacBindFn callback, void* userContext) noexcept;
    /// @brief Returns true when an external hardware HMAC device-binding callback is attached.
    [[nodiscard]] bool HasHardwareHmacBinding() const noexcept { return m_hwHmacFn != nullptr; }
    /// @brief Installs custom VFS/storage hooks for persistence and panic wipe (defaults to VFS).
    void SetStorageHooks(const KeymasterStorageHooks& hooks) noexcept { m_storageHooks = hooks; }
    /// @brief Persists the sealed Keymaster verifier checkpoint to `/flash/sys/keymaster.bin`.
    [[nodiscard]] foundation::Status
    PersistToFlash(std::string_view path = kDefaultPersistPath) const noexcept;
    /// @brief Loads and verifies the Keymaster verifier checkpoint from `/flash/sys/keymaster.bin`.
    [[nodiscard]] foundation::Status
    LoadFromFlash(std::string_view path = kDefaultPersistPath) noexcept;
    /// @brief Scrubs Flash secrets, `/sd/sys/vault.enc`, and `/sd/sys/cache/` on panic wipe.
    [[nodiscard]] foundation::Status ExecutePanicStorageWipe() noexcept;
    /// @brief Returns true if the last `EmergencyPanicWipe()` attempted persistent storage scrub.
    [[nodiscard]] bool PanicStorageWipeExecuted() const noexcept { return m_panicWipeDone; }

    [[nodiscard]] KeymasterMode Mode() const noexcept { return m_mode; }
    [[nodiscard]] std::uint32_t FailedAttempts() const noexcept { return m_failedAttempts; }
    [[nodiscard]] std::uint64_t CooldownUntilMs() const noexcept { return m_cooldownUntilMs; }

    [[nodiscard]] std::size_t ActiveSlotCount() const noexcept
    {
        std::size_t count = 0U;
        for (const KeySlot& slot : m_slots)
        {
            count += (slot.meta.occupied && slot.meta.active) ? 1U : 0U;
        }
        return count;
    }

    [[nodiscard]] foundation::Expected<KeySlotMetadata>
    GetSlotMetadata(KeySlotHandle handle) const noexcept
    {
        if ((m_mode != KeymasterMode::PrimaryActive && m_mode != KeymasterMode::DecoyActive) ||
            !handle.IsValid() || handle.index >= kMaxKeySlots)
        {
            return foundation::Status{foundation::StatusCode::InvalidArgument};
        }
        const KeySlot& slot = m_slots[handle.index];
        if (!slot.meta.occupied || !slot.meta.active || slot.meta.generation != handle.generation ||
            slot.isDecoy != (m_mode == KeymasterMode::DecoyActive))
        {
            return foundation::Status{foundation::StatusCode::KeyNotFound};
        }
        return slot.meta;
    }

private:
    struct PinVerifier
    {
        std::array<std::uint8_t, kSaltBytes> salt{};
        std::array<std::uint8_t, kVerifierBytes> hash{};
    };

    struct KeySlot
    {
        KeySlotMetadata meta{};
        bool isDecoy{false};
        std::array<std::uint8_t, kKeyBytes> secret{};
    };

    struct WipeHook
    {
        WipeCallback callback{nullptr};
        void* userContext{nullptr};
    };

    [[nodiscard]] const KeySlot* ResolveSlot(KeySlotHandle handle,
                                             KeyDomain expectedDomain) const noexcept
    {
        if ((m_mode != KeymasterMode::PrimaryActive && m_mode != KeymasterMode::DecoyActive) ||
            !handle.IsValid() || handle.index >= kMaxKeySlots)
        {
            return nullptr;
        }
        const KeySlot& s = m_slots[handle.index];
        return (s.meta.occupied && s.meta.active && s.meta.generation == handle.generation &&
                s.meta.domain == expectedDomain &&
                s.isDecoy == (m_mode == KeymasterMode::DecoyActive))
                   ? &s
                   : nullptr;
    }
    [[nodiscard]] std::uint64_t ComputeCooldownMs() const noexcept
    {
        if (m_failedAttempts < m_config.freeAttemptsBeforeCooldown)
        {
            return 0ULL;
        }
        const std::uint32_t exp = m_failedAttempts - m_config.freeAttemptsBeforeCooldown;
        const std::uint32_t shift = exp < 10U ? exp : 10U;
        if (m_config.baseCooldownMs > (m_config.maxCooldownMs >> shift))
        {
            return m_config.maxCooldownMs;
        }
        return m_config.baseCooldownMs << shift;
    }
    void ZeroizeAllMaterial() noexcept;
    void WipeVolatileKeys() noexcept
    {
        api::security::secure_zero_bytes(m_sessionKey);
        for (KeySlot& s : m_slots)
        {
            api::security::secure_zero_bytes(s.secret);
            s.meta.active = false;
        }
    }
    void NotifyWipeCallbacks(bool isPanic) noexcept
    {
        for (std::size_t i = 0U; i < m_hookCount; ++i)
        {
            if (m_hooks[i].callback != nullptr)
            {
                m_hooks[i].callback(m_hooks[i].userContext, KeyDomain::Vault, isPanic);
            }
        }
    }

    [[nodiscard]] foundation::Status
    ComputePinKeyInput(std::span<const std::uint8_t> salt, std::string_view rawPin,
                       std::span<std::uint8_t, kKeyBytes> outKeyInput,
                       bool& outUsedHwBinding) const noexcept;

    KeymasterConfig m_config{};
    KeymasterMode m_mode{KeymasterMode::Unprovisioned};
    std::array<PinVerifier, kPinSlotCount> m_pins{};
    std::array<std::uint8_t, kKeyBytes> m_sessionKey{};
    std::array<KeySlot, kMaxKeySlots> m_slots{};
    std::array<WipeHook, kMaxWipeCallbacks> m_hooks{};
    std::size_t m_hookCount{0U};
    std::uint32_t m_nextGeneration{1U};
    std::uint32_t m_failedAttempts{0U};
    std::uint64_t m_cooldownUntilMs{0ULL};
    DeviceHmacBindFn m_hwHmacFn{nullptr};
    void* m_hwHmacCtx{nullptr};
    KeymasterStorageHooks m_storageHooks{};
    bool m_panicWipeDone{false};
};

} // namespace gbx::environment::security_vault_service
