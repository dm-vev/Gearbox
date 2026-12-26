/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   KdbxCodec.cpp
 *
 * Implementation of KeePass KDBX 3.x / 4.x TLV header inspection, authenticated
 * export, and verified import delegating ChaCha20/XML helpers to `KdbxXml.cpp`.
 */

#include "gbx/Applications/SecurityVault/KdbxCodec.hpp"

#include <cstring>

#include "gbx/Api/Security/HmacEngine.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/Security/Sha256Engine.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::apps::security_vault
{
namespace kdbx_detail
{
void ApplyChaCha20(std::span<const std::uint8_t, 32U> key, std::span<const std::uint8_t, 12U> nonce,
                   std::span<const std::uint8_t> in, std::span<std::uint8_t> out) noexcept;
foundation::Status SerializeVaultXml(const TotpVaultModel& vault, std::uint64_t nowMs,
                                     std::span<std::uint8_t> outXml, std::size_t& outLen) noexcept;
void ImportVaultXmlEntries(std::string_view cursor, TotpVaultModel& destVault, std::uint64_t nowMs,
                           KdbxImportReport& report) noexcept;
} // namespace kdbx_detail

using api::security::HmacEngine;
using api::security::ScopedMemoryZeroizer;
using api::security::Sha256Engine;
using foundation::BinaryReader;
using foundation::BinaryWriter;
using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;
using foundation::unexpected;

namespace
{

constexpr std::array<std::uint8_t, 16U> kChaCha20CipherUuid{
    0xD6U, 0x03U, 0x8AU, 0x2BU, 0x8BU, 0x6FU, 0x4CU, 0x9CU,
    0xA5U, 0x2AU, 0xD5U, 0xF4U, 0xEBU, 0x7DU, 0x0FU, 0x8CU,
};
constexpr std::uint8_t kFieldEnd = 0U;
constexpr std::uint8_t kFieldCipherId = 2U;
constexpr std::uint8_t kFieldCompression = 3U;
constexpr std::uint8_t kFieldMasterSeed = 4U;
constexpr std::uint8_t kFieldEncryptionIv = 7U;
constexpr std::string_view kKdbxKeyDomain = "gbx.kdbx.key.v1";
constexpr std::string_view kKdbxHmacDomain = "gbx.kdbx.hmac.v1";

void DeriveKdbxKeys(std::span<const std::uint8_t> passphrase,
                    std::span<const std::uint8_t, 32U> seed,
                    std::span<std::uint8_t, 32U> outCipherKey,
                    std::span<std::uint8_t, 32U> outHmacKey) noexcept
{
    auto passDigest = Sha256Engine::Compute(passphrase);
    ScopedMemoryZeroizer guard{std::span<std::uint8_t>{passDigest}};
    (void)HmacEngine::HkdfDerive(
        seed, passDigest,
        {reinterpret_cast<const std::uint8_t*>(kKdbxKeyDomain.data()), kKdbxKeyDomain.size()},
        outCipherKey);
    (void)HmacEngine::HkdfDerive(
        seed, passDigest,
        {reinterpret_cast<const std::uint8_t*>(kKdbxHmacDomain.data()), kKdbxHmacDomain.size()},
        outHmacKey);
}

[[nodiscard]] bool WriteTlv(BinaryWriter& w, std::uint8_t id, std::uint16_t verMajor,
                            std::span<const std::uint8_t> val) noexcept
{
    const bool okId = w.WriteU8(id).is_ok();
    const bool okLen = (verMajor >= 4U)
                           ? w.WriteU32(static_cast<std::uint32_t>(val.size())).is_ok()
                           : w.WriteU16(static_cast<std::uint16_t>(val.size())).is_ok();
    return okId && okLen && (val.empty() || w.WriteBytes(val).is_ok());
}

[[nodiscard]] Expected<std::uint32_t> ReadFieldLen(BinaryReader& r, std::uint16_t ver) noexcept
{
    if (ver >= 4U)
    {
        return r.ReadU32();
    }
    const auto len16 = r.ReadU16();
    if (!len16.has_value())
    {
        return unexpected(len16.error());
    }
    return static_cast<std::uint32_t>(len16.value());
}

} // namespace

Expected<KdbxMetadata> KdbxCodec::InspectHeader(std::span<const std::uint8_t> kdbxBytes) noexcept
{
    if (kdbxBytes.size() < kPreambleBytes)
    {
        return unexpected(Status{StatusCode::BufferTooSmall});
    }
    BinaryReader r{kdbxBytes};
    const auto s1 = r.ReadU32();
    const auto s2 = r.ReadU32();
    const auto minor = r.ReadU16();
    const auto major = r.ReadU16();
    if (!s1.has_value() || !s2.has_value() || s1.value() != kSignature1 ||
        s2.value() != kSignature2)
    {
        return unexpected(Status{StatusCode::MalformedPayload});
    }
    if (major.value() != kVersionKdbx3 && major.value() != kVersionKdbx4)
    {
        return unexpected(Status{StatusCode::SchemaVersionMismatch});
    }
    KdbxMetadata meta{};
    meta.versionMajor = major.value();
    meta.versionMinor = minor.value();
    bool gotSeed = false;
    bool gotNonce = false;
    while (true)
    {
        const auto id = r.ReadU8();
        const auto flen = ReadFieldLen(r, meta.versionMajor);
        const auto val = flen.has_value() ? r.SliceBytes(flen.value())
                                          : Expected<std::span<const std::uint8_t>>{
                                                unexpected(Status{StatusCode::MalformedPayload})};
        if (!id.has_value() || !val.has_value())
        {
            return unexpected(Status{StatusCode::MalformedPayload});
        }
        if (id.value() == kFieldEnd)
        {
            meta.headerLengthBytes = r.BytesRead();
            break;
        }
        if (id.value() == kFieldCipherId && val.value().size() == 16U)
        {
            meta.isChaCha20 =
                (std::memcmp(val.value().data(), kChaCha20CipherUuid.data(), 16U) == 0);
        }
        else if (id.value() == kFieldCompression && val.value().size() == 4U)
        {
            meta.compressionFlags = foundation::read_little_endian_u32(val.value().data());
        }
        else if (id.value() == kFieldMasterSeed && val.value().size() == kMasterSeedBytes)
        {
            std::memcpy(meta.masterSeed.data(), val.value().data(), kMasterSeedBytes);
            gotSeed = true;
        }
        else if (id.value() == kFieldEncryptionIv && val.value().size() == kChaChaNonceBytes)
        {
            std::memcpy(meta.chachaNonce.data(), val.value().data(), kChaChaNonceBytes);
            gotNonce = true;
        }
    }
    return (meta.isChaCha20 && gotSeed && gotNonce)
               ? Expected<KdbxMetadata>{meta}
               : Expected<KdbxMetadata>{unexpected(Status{StatusCode::MalformedPayload})};
}

Expected<std::size_t>
KdbxCodec::ExportVault(const TotpVaultModel& vault, std::span<const std::uint8_t> passphrase,
                       std::span<const std::uint8_t, kMasterSeedBytes> masterSeed,
                       std::span<const std::uint8_t, kChaChaNonceBytes> nonce,
                       std::span<std::uint8_t> outBuffer, std::uint64_t nowMs,
                       std::uint16_t versionMajor) noexcept
{
    if (vault.State() != VaultState::Unlocked || passphrase.empty() ||
        (versionMajor != kVersionKdbx3 && versionMajor != kVersionKdbx4))
    {
        return unexpected(Status{StatusCode::InvalidArgument});
    }
    std::array<std::uint8_t, kMaxXmlBytes> xml{};
    ScopedMemoryZeroizer xmlGuard{std::span<std::uint8_t>{xml}};
    std::size_t xmlLen = 0U;
    if (const Status st = kdbx_detail::SerializeVaultXml(vault, nowMs, xml, xmlLen); !st.is_ok())
    {
        return unexpected(st);
    }
    BinaryWriter w{outBuffer};
    const std::array<std::uint8_t, 4U> compZero{};
    const std::array<std::uint8_t, 4U> endMarker{0x0DU, 0x0AU, 0x0DU, 0x0AU};
    bool ok = w.WriteU32(kSignature1).is_ok() && w.WriteU32(kSignature2).is_ok() &&
              w.WriteU16(0U).is_ok() && w.WriteU16(versionMajor).is_ok() &&
              WriteTlv(w, kFieldCipherId, versionMajor, kChaCha20CipherUuid) &&
              WriteTlv(w, kFieldCompression, versionMajor, compZero) &&
              WriteTlv(w, kFieldMasterSeed, versionMajor, masterSeed) &&
              WriteTlv(w, kFieldEncryptionIv, versionMajor, nonce) &&
              WriteTlv(w, kFieldEnd, versionMajor, endMarker);
    if (!ok)
    {
        return unexpected(Status{StatusCode::BufferTooSmall});
    }
    const std::size_t headerLen = w.BytesWritten();
    std::array<std::uint8_t, 32U> cipherKey{};
    std::array<std::uint8_t, 32U> hmacKey{};
    ScopedMemoryZeroizer g1{std::span<std::uint8_t>{cipherKey}};
    ScopedMemoryZeroizer g2{std::span<std::uint8_t>{hmacKey}};
    DeriveKdbxKeys(passphrase, masterSeed, cipherKey, hmacKey);
    const auto hdrHash = Sha256Engine::Compute({outBuffer.data(), headerLen});
    const auto hdrHmac = HmacEngine::Compute(hmacKey, {outBuffer.data(), headerLen});
    if (!hdrHmac.has_value() || !w.WriteBytes(hdrHash).is_ok() ||
        (versionMajor >= 4U && !w.WriteBytes(hdrHmac.value()).is_ok()) ||
        w.BytesWritten() + xmlLen > outBuffer.size())
    {
        return unexpected(Status{StatusCode::BufferTooSmall});
    }
    const std::size_t bodyOff = w.BytesWritten();
    if (bodyOff + xmlLen + 32U > outBuffer.size())
    {
        return unexpected(Status{StatusCode::BufferTooSmall});
    }
    std::span<std::uint8_t> ctSlot = outBuffer.subspan(bodyOff, xmlLen);
    kdbx_detail::ApplyChaCha20(cipherKey, nonce, {xml.data(), xmlLen}, ctSlot);
    const auto bodyHmac = HmacEngine::Compute(hmacKey, ctSlot);
    if (!bodyHmac.has_value())
    {
        return unexpected(bodyHmac.error());
    }
    std::memcpy(outBuffer.data() + bodyOff + xmlLen, bodyHmac.value().data(), 32U);
    return bodyOff + xmlLen + 32U;
}

Expected<KdbxImportReport> KdbxCodec::ImportVault(std::span<const std::uint8_t> kdbxBytes,
                                                  std::span<const std::uint8_t> passphrase,
                                                  TotpVaultModel& destVault,
                                                  std::uint64_t nowMs) noexcept
{
    if (destVault.State() != VaultState::Unlocked || passphrase.empty())
    {
        return unexpected(Status{StatusCode::InvalidArgument});
    }
    const auto metaRes = InspectHeader(kdbxBytes);
    if (!metaRes.has_value())
    {
        return unexpected(metaRes.error());
    }
    const KdbxMetadata& meta = metaRes.value();
    std::array<std::uint8_t, 32U> cipherKey{};
    std::array<std::uint8_t, 32U> hmacKey{};
    ScopedMemoryZeroizer g1{std::span<std::uint8_t>{cipherKey}};
    ScopedMemoryZeroizer g2{std::span<std::uint8_t>{hmacKey}};
    DeriveKdbxKeys(passphrase, meta.masterSeed, cipherKey, hmacKey);
    std::size_t off = meta.headerLengthBytes;
    const auto hdrSpan = kdbxBytes.subspan(0U, meta.headerLengthBytes);
    if (off + 32U > kdbxBytes.size() ||
        !api::security::constant_time_equals(Sha256Engine::Compute(hdrSpan),
                                             kdbxBytes.subspan(off, 32U)))
    {
        return unexpected(Status{StatusCode::CheckpointCorrupt});
    }
    off += 32U;
    if (meta.versionMajor >= 4U)
    {
        if (off + 32U > kdbxBytes.size() ||
            !HmacEngine::VerifyConstantTime(hmacKey, hdrSpan, kdbxBytes.subspan(off, 32U)))
        {
            return unexpected(Status{StatusCode::AuthenticationFailed});
        }
        off += 32U;
    }
    if (off + 32U > kdbxBytes.size())
    {
        return unexpected(Status{StatusCode::MalformedPayload});
    }
    const std::size_t ctLen = kdbxBytes.size() - off - 32U;
    const auto ctSpan = kdbxBytes.subspan(off, ctLen);
    if (ctLen > kMaxXmlBytes ||
        !HmacEngine::VerifyConstantTime(hmacKey, ctSpan, kdbxBytes.subspan(off + ctLen, 32U)))
    {
        return unexpected(Status{StatusCode::AuthenticationFailed});
    }
    std::array<std::uint8_t, kMaxXmlBytes> xml{};
    ScopedMemoryZeroizer xmlGuard{std::span<std::uint8_t>{xml}};
    kdbx_detail::ApplyChaCha20(cipherKey, meta.chachaNonce, ctSpan, {xml.data(), ctLen});
    KdbxImportReport report{};
    report.sourceVersionMajor = meta.versionMajor;
    kdbx_detail::ImportVaultXmlEntries({reinterpret_cast<const char*>(xml.data()), ctLen},
                                       destVault, nowMs, report);
    return report;
}

} // namespace gbx::apps::security_vault
