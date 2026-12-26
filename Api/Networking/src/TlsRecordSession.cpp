/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   TlsRecordSession.cpp
 *
 * RFC 8446 TLS 1.3 AEAD record layer implementation using AES-256-GCM and
 * HKDF-Expand-Label with scoped zeroization of ephemeral secrets and nonces.
 */

#include "gbx/Api/Networking/TlsRecordSession.hpp"

#include <cstring>
#include <string_view>

#include "gbx/Api/Security/HmacEngine.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::api::networking
{

using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;
using security::Aes256Cipher;
using security::HmacEngine;
using security::ScopedMemoryZeroizer;

namespace
{

constexpr std::string_view kTls13Prefix = "tls13 ";
constexpr std::size_t kMaxHkdfLabelBytes = 2U + 1U + 6U + 16U + 1U;

[[nodiscard]] Status HkdfExpandLabel(std::span<const std::uint8_t> secret, std::string_view label,
                                     std::span<std::uint8_t> out) noexcept
{
    const std::size_t fullLabelLen = kTls13Prefix.size() + label.size();
    const std::size_t infoLen = 2U + 1U + fullLabelLen + 1U;
    if (out.size() > 0xFFFFU || infoLen > kMaxHkdfLabelBytes ||
        fullLabelLen >= kMaxHkdfLabelBytes - 3U)
    {
        return StatusCode::InvalidArgument;
    }

    std::array<std::uint8_t, kMaxHkdfLabelBytes> info{};
    foundation::write_big_endian_u16(info.data(), static_cast<std::uint16_t>(out.size()));
    info[2U] = static_cast<std::uint8_t>(fullLabelLen);
    std::memcpy(info.data() + 3U, kTls13Prefix.data(), kTls13Prefix.size());
    std::memcpy(info.data() + 3U + kTls13Prefix.size(), label.data(), label.size());
    info[3U + fullLabelLen] = 0U;

    return HmacEngine::HkdfExpand(secret, std::span<const std::uint8_t>{info.data(), infoLen}, out);
}

void WriteRecordHeader(std::span<std::uint8_t, TlsRecordSession::kHeaderBytes> header,
                       std::size_t payloadLength) noexcept
{
    header[0U] = TlsRecordSession::kCompatRecordType;
    header[1U] = TlsRecordSession::kCompatVersionMajor;
    header[2U] = TlsRecordSession::kCompatVersionMinor;
    foundation::write_big_endian_u16(header.data() + 3U, static_cast<std::uint16_t>(payloadLength));
}

} // namespace

TlsRecordSession::~TlsRecordSession() noexcept
{
    Wipe();
}

Status TlsRecordSession::DeriveKeyIv(std::span<const std::uint8_t> secret, Aes256Cipher& outCipher,
                                     std::span<std::uint8_t, kIvBytes> outIv) noexcept
{
    std::array<std::uint8_t, kKeyBytes> key{};
    ScopedMemoryZeroizer keyGuard{key};

    if (const Status st = HkdfExpandLabel(secret, "key", key); !st.is_ok())
    {
        return st;
    }
    if (const Status st = HkdfExpandLabel(secret, "iv", outIv); !st.is_ok())
    {
        security::secure_zero_bytes(outIv);
        return st;
    }
    if (const Status st = outCipher.SetKey(key); !st.is_ok())
    {
        security::secure_zero_bytes(outIv);
        return st;
    }
    return Status::ok();
}

Status TlsRecordSession::RotateDirection(std::array<std::uint8_t, kSecretBytes>& secret,
                                         Aes256Cipher& cipher,
                                         std::array<std::uint8_t, kIvBytes>& iv,
                                         std::uint64_t& sequence) noexcept
{
    std::array<std::uint8_t, kSecretBytes> nextSecret{};
    ScopedMemoryZeroizer secretGuard{nextSecret};

    if (const Status st = HkdfExpandLabel(secret, "traffic upd", nextSecret); !st.is_ok())
    {
        return st;
    }
    if (const Status st = DeriveKeyIv(nextSecret, cipher, iv); !st.is_ok())
    {
        return st;
    }
    std::memcpy(secret.data(), nextSecret.data(), kSecretBytes);
    sequence = 0ULL;
    return Status::ok();
}

void TlsRecordSession::BuildNonce(std::span<const std::uint8_t, kIvBytes> staticIv,
                                  std::uint64_t sequence,
                                  std::span<std::uint8_t, kIvBytes> outNonce) noexcept
{
    std::array<std::uint8_t, kIvBytes> seqBytes{};
    foundation::write_big_endian_u64(seqBytes.data() + 4U, sequence);
    for (std::size_t i = 0U; i < kIvBytes; ++i)
    {
        outNonce[i] = static_cast<std::uint8_t>(staticIv[i] ^ seqBytes[i]);
    }
}

Status TlsRecordSession::Initialize(std::span<const std::uint8_t> clientTrafficSecret,
                                    std::span<const std::uint8_t> serverTrafficSecret,
                                    bool isClient) noexcept
{
    Wipe();
    if (clientTrafficSecret.size() != kSecretBytes || serverTrafficSecret.size() != kSecretBytes)
    {
        return StatusCode::InvalidArgument;
    }

    const auto sendSrc = isClient ? clientTrafficSecret : serverTrafficSecret;
    const auto recvSrc = isClient ? serverTrafficSecret : clientTrafficSecret;
    std::memcpy(m_sendSecret.data(), sendSrc.data(), kSecretBytes);
    std::memcpy(m_recvSecret.data(), recvSrc.data(), kSecretBytes);

    if (const Status st = DeriveKeyIv(m_sendSecret, m_sendCipher, m_sendIv); !st.is_ok())
    {
        Wipe();
        return st;
    }
    if (const Status st = DeriveKeyIv(m_recvSecret, m_recvCipher, m_recvIv); !st.is_ok())
    {
        Wipe();
        return st;
    }

    m_sendSeq = 0ULL;
    m_recvSeq = 0ULL;
    m_initialized = true;
    return Status::ok();
}

Expected<std::size_t> TlsRecordSession::SealRecord(TlsContentType contentType,
                                                   std::span<const std::uint8_t> plaintext,
                                                   std::span<std::uint8_t> outRecord) noexcept
{
    if (!m_initialized)
    {
        return Status{StatusCode::InvalidState};
    }
    if (m_sendSeq >= kMaxSequence)
    {
        return Status{StatusCode::OutOfRange};
    }
    if (contentType == TlsContentType::Invalid || plaintext.size() > kMaxPlaintextBytes)
    {
        return Status{StatusCode::InvalidArgument};
    }

    const std::size_t innerLen = plaintext.size() + 1U;
    const std::size_t recordPayloadLen = innerLen + kTagBytes;
    const std::size_t totalLen = kHeaderBytes + recordPayloadLen;
    if (outRecord.size() < totalLen)
    {
        return Status{StatusCode::BufferTooSmall};
    }

    const std::span<std::uint8_t, kHeaderBytes> header{outRecord.data(), kHeaderBytes};
    const std::span<std::uint8_t> body = outRecord.subspan(kHeaderBytes, innerLen);
    const std::span<std::uint8_t, kTagBytes> tag{outRecord.data() + kHeaderBytes + innerLen,
                                                 kTagBytes};

    WriteRecordHeader(header, recordPayloadLen);
    if (!plaintext.empty())
    {
        std::memmove(body.data(), plaintext.data(), plaintext.size());
    }
    body[plaintext.size()] = static_cast<std::uint8_t>(contentType);

    std::array<std::uint8_t, kIvBytes> nonce{};
    ScopedMemoryZeroizer nonceGuard{nonce};
    BuildNonce(m_sendIv, m_sendSeq, nonce);

    const Status st = m_sendCipher.SealGcm(nonce, header, body, body, tag);
    if (!st.is_ok())
    {
        security::secure_zero_bytes(outRecord.subspan(0U, totalLen));
        return st;
    }

    ++m_sendSeq;
    return totalLen;
}

Expected<std::size_t> TlsRecordSession::OpenRecord(std::span<const std::uint8_t> record,
                                                   TlsContentType& outContentType,
                                                   std::span<std::uint8_t> outPlaintext) noexcept
{
    outContentType = TlsContentType::Invalid;
    if (!m_initialized)
    {
        security::secure_zero_bytes(outPlaintext);
        return Status{StatusCode::InvalidState};
    }
    if (m_recvSeq >= kMaxSequence)
    {
        security::secure_zero_bytes(outPlaintext);
        return Status{StatusCode::OutOfRange};
    }
    if (record.size() < kHeaderBytes + 1U + kTagBytes)
    {
        security::secure_zero_bytes(outPlaintext);
        return Status{StatusCode::MalformedPayload};
    }
    if (record[0U] != kCompatRecordType || record[1U] != kCompatVersionMajor ||
        record[2U] != kCompatVersionMinor)
    {
        security::secure_zero_bytes(outPlaintext);
        return Status{StatusCode::ProtocolError};
    }

    const std::size_t declaredLen = foundation::read_big_endian_u16(record.data() + 3U);
    if (declaredLen != record.size() - kHeaderBytes ||
        declaredLen > kMaxPlaintextBytes + 1U + kTagBytes)
    {
        security::secure_zero_bytes(outPlaintext);
        return Status{StatusCode::MalformedPayload};
    }

    const std::size_t innerLen = declaredLen - kTagBytes;
    if (outPlaintext.size() < innerLen)
    {
        security::secure_zero_bytes(outPlaintext);
        return Status{StatusCode::BufferTooSmall};
    }

    const std::span<const std::uint8_t> header = record.subspan(0U, kHeaderBytes);
    const std::span<const std::uint8_t> ciphertext = record.subspan(kHeaderBytes, innerLen);
    const std::span<const std::uint8_t> tag = record.subspan(kHeaderBytes + innerLen, kTagBytes);

    std::array<std::uint8_t, kIvBytes> nonce{};
    ScopedMemoryZeroizer nonceGuard{nonce};
    BuildNonce(m_recvIv, m_recvSeq, nonce);

    const Status st = m_recvCipher.OpenGcm(nonce, header, ciphertext, tag, outPlaintext);
    if (!st.is_ok())
    {
        security::secure_zero_bytes(outPlaintext);
        return st;
    }

    // Strip trailing zero padding bytes to locate the inner TLS 1.3 content type (RFC 8446 §5.4).
    std::size_t pos = innerLen;
    while (pos > 0U && outPlaintext[pos - 1U] == 0U)
    {
        --pos;
    }
    if (pos == 0U)
    {
        security::secure_zero_bytes(outPlaintext);
        return Status{StatusCode::ProtocolError};
    }

    const std::size_t plaintextLen = pos - 1U;
    outContentType = static_cast<TlsContentType>(outPlaintext[plaintextLen]);
    security::secure_zero_bytes(outPlaintext.subspan(plaintextLen, innerLen - plaintextLen));
    ++m_recvSeq;
    return plaintextLen;
}

Status TlsRecordSession::KeyUpdate(bool updateSend, bool updateRecv) noexcept
{
    if (!m_initialized)
    {
        return StatusCode::InvalidState;
    }
    if (updateSend)
    {
        if (const Status st = RotateDirection(m_sendSecret, m_sendCipher, m_sendIv, m_sendSeq);
            !st.is_ok())
        {
            return st;
        }
    }
    if (updateRecv)
    {
        if (const Status st = RotateDirection(m_recvSecret, m_recvCipher, m_recvIv, m_recvSeq);
            !st.is_ok())
        {
            return st;
        }
    }
    return Status::ok();
}

void TlsRecordSession::Wipe() noexcept
{
    security::secure_zero_bytes(m_sendSecret);
    security::secure_zero_bytes(m_recvSecret);
    security::secure_zero_bytes(m_sendIv);
    security::secure_zero_bytes(m_recvIv);
    m_sendCipher.Wipe();
    m_recvCipher.Wipe();
    m_sendSeq = 0ULL;
    m_recvSeq = 0ULL;
    m_initialized = false;
}

} // namespace gbx::api::networking
