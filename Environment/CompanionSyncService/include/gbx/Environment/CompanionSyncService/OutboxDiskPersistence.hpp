/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   OutboxDiskPersistence.hpp
 *
 * Atomic /sd/outbox queue persistence, pairing state checkpoint, and TLS bridge transport.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Networking/TlsRecordSession.hpp"
#include "gbx/Environment/CompanionSyncService/OfflineOutboxStore.hpp"
#include "gbx/Environment/CompanionSyncService/SyncSessionClient.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::companion_sync_service
{

// Abstract atomic file persistence boundary for /sd/outbox/ and service caches.
class ISyncFileStore
{
public:
    virtual ~ISyncFileStore() = default;

    [[nodiscard]] virtual foundation::Status
    WriteFileAtomic(std::string_view path, std::span<const std::uint8_t> bytes) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ReadFile(std::string_view path, std::span<std::uint8_t> destination) noexcept = 0;
};

// CompanionBridge pairing record stored alongside /sd/outbox/.
struct BridgePairingRecord
{
    static constexpr std::uint32_t kCheckpointMagic = 0x52494150U; // "PAIR"
    static constexpr std::uint32_t kCheckpointSchema = 1U;

    foundation::StaticString<64U> host{};
    std::uint16_t port{8443U};
    foundation::StaticString<96U> bearerToken{};
    std::array<std::uint8_t, 32U> spkiPinSha256{};
};

// Persists OfflineOutboxStore and BridgePairingRecord atomically to /sd/outbox/.
class OutboxDiskPersistence
{
public:
    static constexpr std::string_view kOutboxPath = "/sd/outbox/queue.gbx";
    static constexpr std::string_view kPairingPath = "/sd/outbox/pairing.gbx";

    explicit OutboxDiskPersistence(ISyncFileStore& store) noexcept;

    [[nodiscard]] foundation::Status SaveOutbox(const OfflineOutboxStore& outbox,
                                                std::span<std::uint8_t> envelopeBuf,
                                                std::span<std::uint8_t> scratchBuf) noexcept;

    [[nodiscard]] foundation::Status LoadOutbox(OfflineOutboxStore& outbox,
                                                std::span<std::uint8_t> readBuf) noexcept;

    [[nodiscard]] foundation::Status SavePairing(const BridgePairingRecord& pairing,
                                                 std::span<std::uint8_t> envelopeBuf,
                                                 std::span<std::uint8_t> scratchBuf) noexcept;

    [[nodiscard]] foundation::Status LoadPairing(BridgePairingRecord& outPairing,
                                                 std::span<std::uint8_t> readBuf) noexcept;

private:
    ISyncFileStore& m_store;
};

// Wraps an underlying raw transport with RFC 8446 TLS 1.3 AEAD record encryption
// using caller-supplied PSRAM-compatible record buffers (zero static DRAM bloat).
class TlsBridgeTransport final : public ISyncTransport
{
public:
    TlsBridgeTransport(ISyncTransport& rawTransport, api::networking::TlsRecordSession& tlsSession,
                       std::span<std::uint8_t> txRecordBuf,
                       std::span<std::uint8_t> rxRecordBuf) noexcept;

    [[nodiscard]] foundation::Status
    Send(std::span<const std::uint8_t> frameBytes) noexcept override;

    [[nodiscard]] foundation::Expected<std::size_t>
    Receive(std::span<std::uint8_t> destination) noexcept override;

    [[nodiscard]] std::uint64_t RecordsSealed() const noexcept { return m_recordsSealed; }
    [[nodiscard]] std::uint64_t RecordsOpened() const noexcept { return m_recordsOpened; }

private:
    ISyncTransport& m_raw;
    api::networking::TlsRecordSession& m_tls;
    std::span<std::uint8_t> m_txRecordBuf{};
    std::span<std::uint8_t> m_rxRecordBuf{};
    std::uint64_t m_recordsSealed{0ULL};
    std::uint64_t m_recordsOpened{0ULL};
};

} // namespace gbx::environment::companion_sync_service
