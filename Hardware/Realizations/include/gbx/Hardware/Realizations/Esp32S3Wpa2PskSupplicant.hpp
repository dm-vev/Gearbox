/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Wpa2PskSupplicant.hpp
 *
 * Compact zero-heap IEEE 802.11i WPA2-PSK (CCMP / HMAC-SHA1) 4-way EAPOL-Key
 * supplicant for Espressif's ESP32-S3 radio blobs. Derives PMK via PBKDF2-SHA1,
 * PTK via PRF-384, verifies M1/M3 MICs in constant time, unwraps GTK via
 * RFC 3394 AES-128 Key Unwrap, and installs keys via injected callbacks.
 *
 * Invariants:
 *   - Layer 1 pure (zero Layer 2 `Api/` includes); reuses `Esp32S3CryptoAccel`
 *     AES tables and `Foundation` secure scrubbing.
 *   - Zero dynamic heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Status.hpp"

namespace gbx::hardware::realizations
{

enum class Wpa2SupplicantState : std::uint8_t
{
    Idle = 0U,
    WaitM1 = 1U,
    WaitM3 = 2U,
    Installed = 3U,
};

struct Wpa2KeyInstallCallbacks
{
    void* ctx{nullptr};
    int (*setStaKey)(void* ctx, std::uint8_t alg, const std::uint8_t* addr, int keyIdx, int setTx,
                     const std::uint8_t* seq, std::size_t seqLen, const std::uint8_t* key,
                     std::size_t keyLen) noexcept {nullptr};
    int (*authDone)(void* ctx) noexcept {nullptr};
};

struct EspWpaIeData
{
    int proto{0};              // +0:  0x01=WPA, 0x02=RSN
    int pairwiseCipher{0};     // +4:  net80211 cipher enum
    int groupCipher{0};        // +8:  net80211 cipher enum
    int keyMgmt{0};            // +12: bitmask (0x01=1X, 0x02=PSK, 0x40=FT_PSK, 0x100=SHA256, 0x400=SAE)
    int capabilities{0};       // +16: uint16 RSN caps (0x40=MFPR, 0x80=MFPC)
    std::uint32_t numPmkid{0}; // +20
    std::uint32_t pmkidPtr{0}; // +24
    int mgmtGroupCipher{0};    // +28: 0 or 9 (CMAC128)
    int reserved{0};           // +32
};
static_assert(sizeof(EspWpaIeData) == 36U && offsetof(EspWpaIeData, capabilities) == 16U,
              "EspWpaIeData ABI must be 36 bytes");

struct Wpa2PskConfig
{
    std::array<std::uint8_t, 6> staMac{};
    std::array<std::uint8_t, 6> bssid{};
    std::array<std::uint8_t, 32> pmk{};
    std::array<std::uint8_t, 32> snonce{};
    std::array<std::uint8_t, 22> rsnIe{};
};

// Minimal IEEE 802.11i WPA2-PSK (AKM 00-0F-AC:2, CCMP-128) supplicant.
class Esp32S3Wpa2PskSupplicant
{
public:
    static constexpr std::size_t kPmkBytes = 32U;
    static constexpr std::size_t kPtkBytes = 48U;
    static constexpr std::size_t kKckBytes = 16U;
    static constexpr std::size_t kKekBytes = 16U;
    static constexpr std::size_t kTkBytes = 16U;
    static constexpr std::size_t kGtkBytes = 16U;
    static constexpr std::size_t kMicBytes = 16U;
    static constexpr std::size_t kNonceBytes = 32U;
    static constexpr std::size_t kEapolHdrBytes = 4U;
    static constexpr std::size_t kEapolKeyFixedBytes = 95U;
    static constexpr std::size_t kEapolKeyHeaderBytes = kEapolHdrBytes + kEapolKeyFixedBytes;
    static constexpr std::uint8_t kAlgCcmp = 3U;

    Esp32S3Wpa2PskSupplicant() noexcept = default;
    ~Esp32S3Wpa2PskSupplicant() noexcept { Reset(); }

    void Reset() noexcept;
    void SetCallbacks(const Wpa2KeyInstallCallbacks& callbacks) noexcept
    {
        m_callbacks = callbacks;
    }

    [[nodiscard]] foundation::Status BeginHandshake(const Wpa2PskConfig& config) noexcept;
    [[nodiscard]] foundation::Status ProcessEapolKey(std::span<const std::uint8_t> eapolFrame,
                                                     std::span<std::uint8_t> outReply,
                                                     std::size_t& outReplyLen,
                                                     bool deferKeyInstall = false) noexcept;
    [[nodiscard]] bool HasPendingKeyInstall() const noexcept { return m_pendingKeyInstall; }
    void CommitPendingKeys() noexcept;

    [[nodiscard]] Wpa2SupplicantState State() const noexcept { return m_state; }
    [[nodiscard]] const std::array<std::uint8_t, kPtkBytes>& DerivedPtk() const noexcept
    {
        return m_ptk;
    }
    [[nodiscard]] const std::array<std::uint8_t, kGtkBytes>& InstalledGtk() const noexcept
    {
        return m_gtk;
    }

    [[nodiscard]] static int ParseWpaRsnIe(const std::uint8_t* ie, std::size_t ieLen,
                                           void* outData) noexcept;

    // Freestanding cryptographic primitives exposed for deterministic KAT unit tests.
    static void Sha1Digest(std::span<const std::uint8_t> data,
                           std::array<std::uint8_t, 20>& outDigest) noexcept;
    static void HmacSha1(std::span<const std::uint8_t> key, std::span<const std::uint8_t> data,
                         std::array<std::uint8_t, 20>& outMac) noexcept;
    [[nodiscard]] static foundation::Status Pbkdf2Sha1(std::span<const std::uint8_t> passphrase,
                                                       std::span<const std::uint8_t> salt,
                                                       std::uint32_t iterations,
                                                       std::span<std::uint8_t> outKey) noexcept;
    static void DerivePtkPrf384(const std::array<std::uint8_t, kPmkBytes>& pmk,
                                const std::array<std::uint8_t, 6>& addrA,
                                const std::array<std::uint8_t, 6>& addrB,
                                const std::array<std::uint8_t, kNonceBytes>& nonceA,
                                const std::array<std::uint8_t, kNonceBytes>& nonceB,
                                std::array<std::uint8_t, kPtkBytes>& outPtk) noexcept;
    [[nodiscard]] static foundation::Status
    Aes128KeyUnwrap(const std::array<std::uint8_t, kKekBytes>& kek,
                    std::span<const std::uint8_t> wrapped,
                    std::span<std::uint8_t> outPlain) noexcept;

private:
    [[nodiscard]] foundation::Status HandleMessage1(std::span<const std::uint8_t> frame,
                                                    std::span<std::uint8_t> outReply,
                                                    std::size_t& outReplyLen) noexcept;
    [[nodiscard]] foundation::Status HandleMessage3(std::span<const std::uint8_t> frame,
                                                    std::span<std::uint8_t> outReply,
                                                    std::size_t& outReplyLen,
                                                    bool deferKeyInstall) noexcept;
    void SignEapolMic(std::span<std::uint8_t> frame) const noexcept;
    [[nodiscard]] bool VerifyEapolMic(std::span<const std::uint8_t> frame) const noexcept;

    Wpa2SupplicantState m_state{Wpa2SupplicantState::Idle};
    Wpa2KeyInstallCallbacks m_callbacks{};
    Wpa2PskConfig m_config{};
    std::array<std::uint8_t, kNonceBytes> m_anonce{};
    std::array<std::uint8_t, kPtkBytes> m_ptk{};
    std::array<std::uint8_t, kGtkBytes> m_gtk{};
    std::array<std::uint8_t, 6> m_pendingRsc{};
    std::uint8_t m_gtkKeyId{1U};
    bool m_pendingKeyInstall{false};
};

} // namespace gbx::hardware::realizations
