/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   OtaUpdateManager.hpp
 *
 * Streaming A/B OTA updater writing network stream or microSD update
 * payloads to the inactive `kernel_a`/`kernel_b` slot in 4 KB flash sectors
 * with watchdog feeding, SHA-256 + Ed25519 signature verification,
 * `image_version_code` anti-rollback enforcement, and atomic `BootOtaMetadata`
 * flip to `PendingVerify(attempts = 3)`.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Zero internal static `.bss`/`.data` buffers: caller supplies the 4 KB sector
 *     staging buffer span.
 *   - Never erases or writes the currently active running slot.
 *   - Fails closed when `LockdownState::ProductionLockdown` or `requireSignature`
 *     is set and the owner key, verifier callback, or signature is missing/invalid.
 */

#pragma once

#include <span>

#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootCrypto.hpp"
#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::bootloader
{

/// @brief Callback invoked before each 4 KB sector erase/write to keep hardware WDTs fed.
using OtaWatchdogFeedFn = void (*)(void* userContext) noexcept;

/// @brief Optional callback receiving streaming byte progress updates.
using OtaProgressFn = void (*)(void* userContext, u32 writtenBytes, u32 totalBytes) noexcept;

/// @brief Callback pulling sequential update bytes from a network stream or microSD.
using OtaStreamReadFn = usize (*)(void* userContext, u8* dst, usize maxBytes) noexcept;

/// @brief Optional hooks attached to an `OtaUpdateManager` session.
struct OtaUpdateHooks
{
    void* userContext{nullptr};
    OtaWatchdogFeedFn feedWatchdog{nullptr};
    OtaProgressFn onProgress{nullptr};
    bool requireEmbeddedVersion{false};
};

/// @brief Summary returned after `OtaUpdateManager::Finalize()` commits the new slot.
struct OtaCommitResult
{
    BootSlotId targetSlot{BootSlotId::SlotB};
    u32 imageVersionCode{0U};
    u32 payloadBytes{0U};
    u32 payloadCrc32{0U};
    Sha256Digest payloadSha256{};
    u8 bootAttempts{kDefaultMaxBootAttempts};
};

/// @brief Streaming A/B OTA writer with SHA-256, Ed25519, anti-rollback, and 3-boot rollback.
class OtaUpdateManager
{
public:
    static constexpr usize kChunkBytes = kDefaultFlashSectorBytes;
    static constexpr u8 kTrialBootAttempts = kDefaultMaxBootAttempts;

    /// @brief Constructs an OTA updater bound to flash storage and a caller-owned 4 KB buffer.
    OtaUpdateManager(IBootFlashStorage& flash, std::span<u8, kChunkBytes> sectorBuffer,
                     OtaUpdateHooks hooks = {}) noexcept;

    /// @brief Begins streaming a new image into the inactive A/B kernel slot.
    [[nodiscard]] Status Begin(u32 targetVersionCode, u32 expectedTotalBytes,
                               u32 minAntiRollbackVersion = 0U,
                               const Sha256Digest* expectedSha256 = nullptr) noexcept;

    /// @brief Feeds arbitrary-sized update chunks, flushing 4 KB sectors with WDT feeds.
    [[nodiscard]] Status WriteChunk(std::span<const u8> chunk) noexcept;

    /// @brief Verifies SHA-256, trailer Ed25519 signature, anti-rollback, and flips metadata.
    [[nodiscard]] Status Finalize(const BootControlBlock& bcb, Ed25519VerifyFn verifier,
                                  bool requireSignature, OtaCommitResult& outResult) noexcept;

    /// @brief Convenience helper streaming from any pull source (network or microSD).
    [[nodiscard]] Status ApplyFromStream(OtaStreamReadFn readFn, void* readCtx,
                                         u32 targetVersionCode, u32 expectedTotalBytes,
                                         u32 minAntiRollbackVersion, const BootControlBlock& bcb,
                                         Ed25519VerifyFn verifier, bool requireSignature,
                                         OtaCommitResult& outResult) noexcept;

    /// @brief Stops a stream. A partially programmed slot remains ineligible for boot.
    void Abort() noexcept;

    /// @brief Selects the inactive peer slot opposite `activeSlot`.
    [[nodiscard]] static BootSlotId InactiveSlotFor(BootSlotId activeSlot) noexcept;

    /// @brief Marks the currently active OTA slot `ConfirmedHealthy` after self-checks pass.
    [[nodiscard]] static Status ConfirmHealthyBoot(IBootFlashStorage& flash) noexcept;

    /// @brief Resolves whether a signed trailer envelope matches the flashed payload.
    [[nodiscard]] static SignatureCheckResult
    VerifyFlashedTrailer(IBootFlashStorage& flash, u32 slotOffset, u32 totalBytes,
                         const BootControlBlock& bcb, Ed25519VerifyFn verifier,
                         usize& outPayloadLen, Sha256Digest& outPayloadSha256,
                         OtaUpdateHooks hooks = {}) noexcept;

    [[nodiscard]] bool IsActive() const noexcept { return m_active; }
    [[nodiscard]] BootSlotId TargetSlot() const noexcept { return m_targetSlot; }
    [[nodiscard]] u32 BytesWritten() const noexcept { return m_totalWritten; }

private:
    /// @brief Flushes the accumulated sector buffer to flash (erasing first) and feeds WDT.
    [[nodiscard]] Status FlushSector(bool padTrailingFf) noexcept;

    IBootFlashStorage& m_flash;
    std::span<u8, kChunkBytes> m_sectorBuf;
    OtaUpdateHooks m_hooks{};
    BootMetadataStore m_store;
    BootOtaMetadata m_meta{};
    Sha256 m_sha{};
    Sha256Digest m_expectedSha{};
    bool m_hasExpectedSha{false};
    BootSlotId m_targetSlot{BootSlotId::SlotB};
    u32 m_targetOffset{0U};
    u32 m_targetMaxSize{0U};
    u32 m_targetVersionCode{0U};
    u32 m_expectedTotalBytes{0U};
    u32 m_totalWritten{0U};
    u32 m_sectorOffset{0U};
    usize m_bufUsed{0U};
    [[nodiscard]] Status PrepareSlot() noexcept;
    bool m_active{false};
};

} // namespace gbx::bootloader
