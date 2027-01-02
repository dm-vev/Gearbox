/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer 1 — ESP32-S3 hardware realizations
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

[[nodiscard]] std::uint16_t ReadLe16(const std::uint8_t* p) noexcept
{
    return static_cast<std::uint16_t>(p[0] | (static_cast<std::uint16_t>(p[1]) << 8U));
}

[[nodiscard]] int MapSuiteCipher(std::uint8_t type) noexcept
{
    switch (type)
    {
    case 1U:
        return 1; // WIFI_CIPHER_TYPE_WEP40
    case 2U:
        return 3; // WIFI_CIPHER_TYPE_TKIP
    case 4U:
        return 4; // WIFI_CIPHER_TYPE_CCMP
    case 5U:
        return 2; // WIFI_CIPHER_TYPE_WEP104
    case 8U:
        return 8; // WIFI_CIPHER_TYPE_GCMP
    case 9U:
        return 9; // WIFI_CIPHER_TYPE_GCMP256
    default:
        return 0;
    }
}

[[nodiscard]] int MapAkmBit(std::uint8_t type) noexcept
{
    switch (type)
    {
    case 1U:
        return 0x0001; // 802.1X
    case 2U:
        return 0x0002; // PSK
    case 4U:
        return 0x0040; // FT_PSK
    case 6U:
        return 0x0100; // PSK_SHA256
    case 8U:
        return 0x0400; // SAE
    default:
        return 0;
    }
}

void ParseSuiteLists(const std::uint8_t* ie, std::size_t total, std::size_t pos, bool isRsn,
                     EspWpaIeData& out) noexcept
{
    if ((pos + 4U) <= total)
    {
        out.groupCipher = MapSuiteCipher(ie[pos + 3U]);
        pos += 4U;
    }
    if ((pos + 2U) <= total)
    {
        const std::uint16_t n = ReadLe16(&ie[pos]);
        pos += 2U;
        for (std::uint16_t i = 0U; i < n && (pos + 4U) <= total; ++i, pos += 4U)
        {
            const int c = MapSuiteCipher(ie[pos + 3U]);
            if (c == 4 || (out.pairwiseCipher == 0 && c != 0))
            {
                out.pairwiseCipher = c;
            }
        }
    }
    if ((pos + 2U) <= total)
    {
        const std::uint16_t n = ReadLe16(&ie[pos]);
        pos += 2U;
        for (std::uint16_t i = 0U; i < n && (pos + 4U) <= total; ++i, pos += 4U)
        {
            out.keyMgmt |= MapAkmBit(ie[pos + 3U]);
        }
    }
    if (isRsn && (pos + 2U) <= total)
    {
        out.capabilities = static_cast<int>(ReadLe16(&ie[pos]));
    }
}

bool ExtractGtkKde(std::span<const std::uint8_t> keyData, std::array<std::uint8_t, 16>& outGtk,
                   std::uint8_t& outKeyId) noexcept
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
                const std::uint8_t kid = static_cast<std::uint8_t>(p[4] & 0x03U);
                outKeyId = (kid == 0U) ? 1U : kid;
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
    m_pendingRsc.fill(0U);
    m_gtkKeyId = 1U;
    m_pendingKeyInstall = false;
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
                                                             std::size_t& outReplyLen,
                                                             bool deferKeyInstall) noexcept
{
    outReplyLen = 0U;
    if (frame.size() < kEapolKeyHeaderBytes || frame[1] != 0x03U || frame[4] != 0x02U)
        return foundation::StatusCode::MalformedPayload;
    const std::uint16_t keyInfo = ReadBe16(&frame[5]);
    if ((keyInfo & kKeyInfoPairwise) == 0U || (keyInfo & kKeyInfoAck) == 0U)
        return foundation::StatusCode::MalformedPayload;
    if ((keyInfo & kKeyInfoMic) == 0U &&
        (m_state == Wpa2SupplicantState::WaitM1 || m_state == Wpa2SupplicantState::WaitM3))
        return HandleMessage1(frame, outReply, outReplyLen);
    if ((keyInfo & kKeyInfoMic) != 0U && (keyInfo & kKeyInfoInstall) != 0U &&
        m_state == Wpa2SupplicantState::WaitM3)
        return HandleMessage3(frame, outReply, outReplyLen, deferKeyInstall);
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
                                                            std::size_t& outReplyLen,
                                                            bool deferKeyInstall) noexcept
{
    if (!VerifyEapolMic(frame) ||
        std::memcmp(&frame[kNonceOffset], m_anonce.data(), kNonceBytes) != 0)
        return foundation::StatusCode::AuthenticationFailed;
    if (outReply.size() < kEapolKeyHeaderBytes)
        return foundation::StatusCode::BufferTooSmall;
    const std::uint16_t keyInfo = ReadBe16(&frame[5]);
    const std::uint16_t keyDataLen = ReadBe16(&frame[kKeyDataLenOffset]);
    if ((kKeyDataOffset + keyDataLen) > frame.size())
        return foundation::StatusCode::MalformedPayload;
    if ((keyInfo & kKeyInfoEncData) != 0U && keyDataLen >= 24U && keyDataLen <= 168U)
    {
        std::array<std::uint8_t, kKekBytes> kek{};
        std::memcpy(kek.data(), &m_ptk[kKckBytes], kKekBytes);
        std::array<std::uint8_t, 168> unwrapped{};
        const std::span<std::uint8_t> plain{unwrapped.data(), keyDataLen - 8U};
        if (!Aes128KeyUnwrap(kek, frame.subspan(kKeyDataOffset, keyDataLen), plain).is_ok() ||
            !ExtractGtkKde(plain, m_gtk, m_gtkKeyId))
            return foundation::StatusCode::AuthenticationFailed;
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
    std::memcpy(m_pendingRsc.data(), &frame[kRscOffset], m_pendingRsc.size());
    m_pendingKeyInstall = true;
    if (!deferKeyInstall)
        CommitPendingKeys();
    return foundation::Status::ok();
}

void Esp32S3Wpa2PskSupplicant::CommitPendingKeys() noexcept
{
    if (!m_pendingKeyInstall)
        return;
    m_pendingKeyInstall = false;
    if (m_callbacks.setStaKey != nullptr)
    {
        static constexpr std::array<std::uint8_t, 6> kBroadcastMac{
            0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
        };
        m_callbacks.setStaKey(m_callbacks.ctx, kAlgCcmp, m_config.bssid.data(), 0, 1, nullptr, 0U,
                              &m_ptk[kKckBytes + kKekBytes], kTkBytes);
        m_callbacks.setStaKey(m_callbacks.ctx, kAlgCcmp, kBroadcastMac.data(),
                              static_cast<int>(m_gtkKeyId), 0, m_pendingRsc.data(), 6U,
                              m_gtk.data(), kGtkBytes);
    }
    if (m_callbacks.authDone != nullptr)
        m_callbacks.authDone(m_callbacks.ctx);
    m_state = Wpa2SupplicantState::Installed;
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
    std::array<std::uint8_t, 320> copy{};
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

int Esp32S3Wpa2PskSupplicant::ParseWpaRsnIe(const std::uint8_t* ie, std::size_t ieLen,
                                            void* outData) noexcept
{
    if (ie == nullptr || outData == nullptr || ieLen < 8U)
    {
        return -1;
    }
    auto* data = static_cast<EspWpaIeData*>(outData);
    *data = EspWpaIeData{};
    const std::size_t declared = static_cast<std::size_t>(ie[1]) + 2U;
    const std::size_t total = (ieLen < declared) ? ieLen : declared;
    if (ie[0] == 0x30U && total >= 8U && ie[2] == 1U && ie[3] == 0U)
    {
        data->proto = 2;
        ParseSuiteLists(ie, total, 4U, true, *data);
        return 0;
    }
    if (ie[0] == 0xDDU && total >= 12U && ie[2] == 0x00U && ie[3] == 0x50U && ie[4] == 0xF2U &&
        ie[5] == 0x01U && ie[6] == 1U && ie[7] == 0U)
    {
        data->proto = 1;
        ParseSuiteLists(ie, total, 8U, false, *data);
        return 0;
    }
    return -1;
}

} // namespace gbx::hardware::realizations
