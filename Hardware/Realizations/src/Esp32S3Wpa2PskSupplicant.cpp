/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Wpa2PskSupplicant.cpp
 *
 * Zero-heap IEEE 802.11i WPA2-PSK 4-way EAPOL-Key handshake state machine
 * (`WaitM1 -> WaitM3 -> Installed`) with constant-time MIC checks, GTK KDE
 * extraction, and key installation callbacks for ESP32-S3 radio blobs.
 */

#include "gbx/Hardware/Realizations/Esp32S3Wpa2PskSupplicant.hpp"

#include <cstring>

namespace gbx::hardware::realizations
{
namespace
{

void SecureZeroBytes(void* ptr, std::size_t len) noexcept
{
    auto* p = static_cast<volatile std::uint8_t*>(ptr);
    for (std::size_t i = 0U; i < len; ++i)
    {
        p[i] = 0U;
    }
}

constexpr std::uint16_t kKeyInfoPairwise = (1U << 3U);
constexpr std::uint16_t kKeyInfoInstall = (1U << 6U);
constexpr std::uint16_t kKeyInfoAck = (1U << 7U);
constexpr std::uint16_t kKeyInfoMic = (1U << 8U);
constexpr std::uint16_t kKeyInfoSecure = (1U << 9U);
constexpr std::uint16_t kKeyInfoEncData = (1U << 12U);
constexpr std::uint16_t kKeyInfoVersion2 = 2U;

constexpr std::size_t kReplayOffset = 9U;
constexpr std::size_t kNonceOffset = 17U;
constexpr std::size_t kRscOffset = 65U;
constexpr std::size_t kMicOffset = 81U;
constexpr std::size_t kKeyDataLenOffset = 97U;
constexpr std::size_t kKeyDataOffset = 99U;

[[nodiscard]] std::uint16_t ReadBe16(const std::uint8_t* p) noexcept
{
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8U) | p[1]);
}

void WriteBe16(std::uint8_t* p, std::uint16_t v) noexcept
{
    p[0] = static_cast<std::uint8_t>((v >> 8U) & 0xFFU);
    p[1] = static_cast<std::uint8_t>(v & 0xFFU);
}

bool ExtractGtkKde(std::span<const std::uint8_t> keyData,
                   std::array<std::uint8_t, 16>& outGtk) noexcept
{
    std::size_t off = 0U;
    while ((off + 2U) <= keyData.size())
    {
        const std::uint8_t elemId = keyData[off];
        const std::uint8_t elemLen = keyData[off + 1U];
        if (elemId == 0xDD && elemLen >= 22U && (off + 2U + elemLen) <= keyData.size())
        {
            const std::uint8_t* p = &keyData[off + 2U];
            if (p[0] == 0x00U && p[1] == 0x0FU && p[2] == 0xACU && p[3] == 0x01U)
            {
                std::memcpy(outGtk.data(), p + 6U, outGtk.size());
                return true;
            }
        }
        off += 2U + elemLen;
    }
    return false;
}

} // namespace

void Esp32S3Wpa2PskSupplicant::Reset() noexcept
{
    SecureZeroBytes(m_config.pmk.data(), m_config.pmk.size());
    SecureZeroBytes(m_ptk.data(), m_ptk.size());
    SecureZeroBytes(m_gtk.data(), m_gtk.size());
    SecureZeroBytes(m_anonce.data(), m_anonce.size());
    m_state = Wpa2SupplicantState::Idle;
}

foundation::Status Esp32S3Wpa2PskSupplicant::BeginHandshake(const Wpa2PskConfig& config) noexcept
{
    Reset();
    m_config = config;
    m_state = Wpa2SupplicantState::WaitM1;
    return foundation::Status::ok();
}

foundation::Status Esp32S3Wpa2PskSupplicant::ProcessEapolKey(std::span<const std::uint8_t> frame,
                                                             std::span<std::uint8_t> outReply,
                                                             std::size_t& outReplyLen) noexcept
{
    outReplyLen = 0U;
    if (frame.size() < kEapolKeyHeaderBytes || frame[1] != 0x03U || frame[4] != 0x02U)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    const std::uint16_t keyInfo = ReadBe16(&frame[5]);
    if ((keyInfo & kKeyInfoPairwise) == 0U || (keyInfo & kKeyInfoAck) == 0U)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    if ((keyInfo & kKeyInfoMic) == 0U && m_state == Wpa2SupplicantState::WaitM1)
    {
        return HandleMessage1(frame, outReply, outReplyLen);
    }
    if ((keyInfo & kKeyInfoMic) != 0U && (keyInfo & kKeyInfoInstall) != 0U &&
        m_state == Wpa2SupplicantState::WaitM3)
    {
        return HandleMessage3(frame, outReply, outReplyLen);
    }
    return foundation::StatusCode::InvalidState;
}

foundation::Status Esp32S3Wpa2PskSupplicant::HandleMessage1(std::span<const std::uint8_t> frame,
                                                            std::span<std::uint8_t> outReply,
                                                            std::size_t& outReplyLen) noexcept
{
    const std::size_t replySize = kEapolKeyHeaderBytes + m_config.rsnIe.size();
    if (outReply.size() < replySize)
    {
        return foundation::StatusCode::BufferTooSmall;
    }
    std::memcpy(m_anonce.data(), &frame[kNonceOffset], kNonceBytes);
    DerivePtkPrf384(m_config.pmk, m_config.bssid, m_config.staMac, m_anonce, m_config.snonce,
                    m_ptk);

    std::memset(outReply.data(), 0, replySize);
    outReply[0] = 0x02U;
    outReply[1] = 0x03U;
    WriteBe16(&outReply[2], static_cast<std::uint16_t>(replySize - kEapolHdrBytes));
    outReply[4] = 0x02U;
    WriteBe16(&outReply[5], kKeyInfoVersion2 | kKeyInfoPairwise | kKeyInfoMic);
    WriteBe16(&outReply[7], 16U);
    std::memcpy(&outReply[kReplayOffset], &frame[kReplayOffset], 8U);
    std::memcpy(&outReply[kNonceOffset], m_config.snonce.data(), kNonceBytes);
    WriteBe16(&outReply[kKeyDataLenOffset], static_cast<std::uint16_t>(m_config.rsnIe.size()));
    std::memcpy(&outReply[kKeyDataOffset], m_config.rsnIe.data(), m_config.rsnIe.size());
    SignEapolMic(outReply.subspan(0U, replySize));

    outReplyLen = replySize;
    m_state = Wpa2SupplicantState::WaitM3;
    return foundation::Status::ok();
}

foundation::Status Esp32S3Wpa2PskSupplicant::HandleMessage3(std::span<const std::uint8_t> frame,
                                                            std::span<std::uint8_t> outReply,
                                                            std::size_t& outReplyLen) noexcept
{
    if (!VerifyEapolMic(frame) ||
        std::memcmp(&frame[kNonceOffset], m_anonce.data(), kNonceBytes) != 0)
    {
        return foundation::StatusCode::AuthenticationFailed;
    }
    if (outReply.size() < kEapolKeyHeaderBytes)
    {
        return foundation::StatusCode::BufferTooSmall;
    }
    const std::uint16_t keyInfo = ReadBe16(&frame[5]);
    const std::uint16_t keyDataLen = ReadBe16(&frame[kKeyDataLenOffset]);
    if ((kKeyDataOffset + keyDataLen) > frame.size())
    {
        return foundation::StatusCode::MalformedPayload;
    }
    if ((keyInfo & kKeyInfoEncData) != 0U && keyDataLen >= 24U && keyDataLen <= 80U)
    {
        std::array<std::uint8_t, kKekBytes> kek{};
        std::memcpy(kek.data(), &m_ptk[kKckBytes], kKekBytes);
        std::array<std::uint8_t, 72> unwrapped{};
        const std::span<std::uint8_t> plain{unwrapped.data(), keyDataLen - 8U};
        if (!Aes128KeyUnwrap(kek, frame.subspan(kKeyDataOffset, keyDataLen), plain).is_ok() ||
            !ExtractGtkKde(plain, m_gtk))
        {
            return foundation::StatusCode::AuthenticationFailed;
        }
    }

    std::memset(outReply.data(), 0, kEapolKeyHeaderBytes);
    outReply[0] = 0x02U;
    outReply[1] = 0x03U;
    WriteBe16(&outReply[2], static_cast<std::uint16_t>(kEapolKeyFixedBytes));
    outReply[4] = 0x02U;
    WriteBe16(&outReply[5], kKeyInfoVersion2 | kKeyInfoPairwise | kKeyInfoMic | kKeyInfoSecure);
    std::memcpy(&outReply[kReplayOffset], &frame[kReplayOffset], 8U);
    SignEapolMic(outReply.subspan(0U, kEapolKeyHeaderBytes));
    outReplyLen = kEapolKeyHeaderBytes;

    if (m_callbacks.setStaKey != nullptr)
    {
        m_callbacks.setStaKey(m_callbacks.ctx, kAlgCcmp, m_config.bssid.data(), 0, 1, nullptr, 0U,
                              &m_ptk[kKckBytes + kKekBytes], kTkBytes);
        m_callbacks.setStaKey(m_callbacks.ctx, kAlgCcmp, nullptr, 1, 0, &frame[kRscOffset], 6U,
                              m_gtk.data(), kGtkBytes);
    }
    if (m_callbacks.authDone != nullptr)
    {
        m_callbacks.authDone(m_callbacks.ctx);
    }
    m_state = Wpa2SupplicantState::Installed;
    return foundation::Status::ok();
}

void Esp32S3Wpa2PskSupplicant::SignEapolMic(std::span<std::uint8_t> frame) const noexcept
{
    std::memset(&frame[kMicOffset], 0, kMicBytes);
    std::array<std::uint8_t, 20> mac{};
    HmacSha1(std::span<const std::uint8_t>{m_ptk.data(), kKckBytes}, frame, mac);
    std::memcpy(&frame[kMicOffset], mac.data(), kMicBytes);
}

bool Esp32S3Wpa2PskSupplicant::VerifyEapolMic(std::span<const std::uint8_t> frame) const noexcept
{
    std::array<std::uint8_t, 256> copy{};
    if (frame.size() > copy.size())
    {
        return false;
    }
    std::memcpy(copy.data(), frame.data(), frame.size());
    std::memset(&copy[kMicOffset], 0, kMicBytes);
    std::array<std::uint8_t, 20> mac{};
    HmacSha1(std::span<const std::uint8_t>{m_ptk.data(), kKckBytes},
             std::span<const std::uint8_t>{copy.data(), frame.size()}, mac);
    std::uint8_t diff = 0U;
    for (std::size_t i = 0U; i < kMicBytes; ++i)
    {
        diff |= static_cast<std::uint8_t>(mac[i] ^ frame[kMicOffset + i]);
    }
    return diff == 0U;
}

} // namespace gbx::hardware::realizations
