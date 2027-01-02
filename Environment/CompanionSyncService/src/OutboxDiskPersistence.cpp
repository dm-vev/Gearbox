/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   OutboxDiskPersistence.cpp
 *
 * Atomic /sd/outbox queue persistence, pairing state checkpoint, and TLS bridge transport.
 */

#include "gbx/Environment/CompanionSyncService/OutboxDiskPersistence.hpp"

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::environment::companion_sync_service
{
namespace fnd = foundation;

OutboxDiskPersistence::OutboxDiskPersistence(ISyncFileStore& store) noexcept
    : m_store(store)
{
}

fnd::Status OutboxDiskPersistence::SaveOutbox(const OfflineOutboxStore& outbox,
                                              std::span<std::uint8_t> envelopeBuf,
                                              std::span<std::uint8_t> scratchBuf) noexcept
{
    const auto len = outbox.SaveCheckpoint(envelopeBuf, scratchBuf);
    if (!len.has_value())
    {
        return len.error();
    }
    return m_store.WriteFileAtomic(kOutboxPath,
                                   std::span<const std::uint8_t>{envelopeBuf.data(), *len});
}

fnd::Status OutboxDiskPersistence::LoadOutbox(OfflineOutboxStore& outbox,
                                              std::span<std::uint8_t> readBuf) noexcept
{
    const auto len = m_store.ReadFile(kOutboxPath, readBuf);
    if (!len.has_value())
    {
        return len.error();
    }
    if (*len > readBuf.size())
        return fnd::StatusCode::CheckpointCorrupt;
    return outbox.RestoreCheckpoint(readBuf.first(*len));
}

fnd::Status OutboxDiskPersistence::SavePairing(const BridgePairingRecord& pairing,
                                               std::span<std::uint8_t> envelopeBuf,
                                               std::span<std::uint8_t> scratchBuf) noexcept
{
    if (pairing.host.empty() || pairing.port == 0U || pairing.bearerToken.empty())
    {
        return fnd::StatusCode::InvalidArgument;
    }
    fnd::BinaryWriter w{scratchBuf};
    const bool ok = w.WriteLengthPrefixedString(pairing.host.view()).is_ok() &&
                    w.WriteU16(pairing.port).is_ok() &&
                    w.WriteLengthPrefixedString(pairing.bearerToken.view()).is_ok() &&
                    w.WriteBytes(pairing.spkiPinSha256).is_ok();
    if (!ok)
    {
        return w.GetStatus();
    }
    const auto sealed = fnd::CheckpointEnvelope::Seal(BridgePairingRecord::kCheckpointMagic,
                                                      BridgePairingRecord::kCheckpointSchema,
                                                      w.WrittenSpan(), envelopeBuf);
    if (!sealed.has_value())
    {
        return sealed.error();
    }
    return m_store.WriteFileAtomic(kPairingPath,
                                   std::span<const std::uint8_t>{envelopeBuf.data(), *sealed});
}

fnd::Status OutboxDiskPersistence::LoadPairing(BridgePairingRecord& outPairing,
                                               std::span<std::uint8_t> readBuf) noexcept
{
    const auto len = m_store.ReadFile(kPairingPath, readBuf);
    if (!len.has_value())
    {
        return len.error();
    }
    const auto payload = fnd::CheckpointEnvelope::Verify(
        BridgePairingRecord::kCheckpointMagic, BridgePairingRecord::kCheckpointSchema,
        std::span<const std::uint8_t>{readBuf.data(), *len});
    if (!payload.has_value())
    {
        return payload.error();
    }
    fnd::BinaryReader r{*payload};
    const auto host = r.ReadLengthPrefixedString();
    const auto port = r.ReadU16();
    const auto tok = r.ReadLengthPrefixedString();
    BridgePairingRecord staged{};
    if (!host || !port || !tok || !staged.host.assign(*host) || !staged.bearerToken.assign(*tok) ||
        !r.ReadBytes(staged.spkiPinSha256).is_ok() || !r.IsAtEnd())
    {
        return fnd::StatusCode::CheckpointCorrupt;
    }
    staged.port = *port;
    outPairing = staged;
    return fnd::StatusCode::Ok;
}

TlsBridgeTransport::TlsBridgeTransport(ISyncTransport& rawTransport,
                                       api::networking::TlsRecordSession& tlsSession,
                                       std::span<std::uint8_t> txRecordBuf,
                                       std::span<std::uint8_t> rxRecordBuf) noexcept
    : m_raw(rawTransport)
    , m_tls(tlsSession)
    , m_txRecordBuf(txRecordBuf)
    , m_rxRecordBuf(rxRecordBuf)
{
}

fnd::Status TlsBridgeTransport::Send(std::span<const std::uint8_t> frameBytes) noexcept
{
    const auto sealedLen = m_tls.SealRecord(api::networking::TlsContentType::ApplicationData,
                                            frameBytes, m_txRecordBuf);
    if (!sealedLen.has_value())
    {
        return sealedLen.error();
    }
    if (const auto st = m_raw.Send(m_txRecordBuf.subspan(0U, *sealedLen)); !st.is_ok())
    {
        return st;
    }
    ++m_recordsSealed;
    return fnd::StatusCode::Ok;
}

fnd::Expected<std::size_t> TlsBridgeTransport::Receive(std::span<std::uint8_t> destination) noexcept
{
    const auto rawLen = m_raw.Receive(m_rxRecordBuf);
    if (!rawLen.has_value())
    {
        return fnd::unexpected(rawLen.error());
    }
    api::networking::TlsContentType ct = api::networking::TlsContentType::Invalid;
    const auto ptLen = m_tls.OpenRecord(m_rxRecordBuf.subspan(0U, *rawLen), ct, destination);
    if (!ptLen.has_value())
    {
        return fnd::unexpected(ptLen.error());
    }
    if (ct != api::networking::TlsContentType::ApplicationData)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::ProtocolError});
    }
    ++m_recordsOpened;
    return *ptLen;
}

} // namespace gbx::environment::companion_sync_service
