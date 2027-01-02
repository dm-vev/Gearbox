// Gearbox6 OS — CompanionBridge endpoint configuration and TLS client setup.
#pragma once
#include "TDeckBridgeSyncPump.hpp"
#include "gbx/Api/Security/CryptoBackendHook.hpp"
namespace gbx::system_image::bridge
{
namespace net = api::networking;
namespace sec = api::security;
[[nodiscard]] inline bool ParsePort(std::string_view text, std::uint16_t& outPort) noexcept
{
    std::uint32_t value = 0U;
    for (const char c : text)
    {
        if (c < '0' || c > '9')
        {
            return false;
        }
        value = (value * 10U) + static_cast<std::uint32_t>(c - '0');
    }
    if (text.empty() || text.size() > 5U || value == 0U || value > 65535U)
    {
        return false;
    }
    outPort = static_cast<std::uint16_t>(value);
    return true;
}

inline void FillTrngBytes(std::uint64_t hostSeed, std::span<std::uint8_t> dst) noexcept
{
    const auto* backend = sec::ActiveCryptoBackend();
    std::size_t off = 0U;
    while (off < dst.size() && backend != nullptr && backend->trngWordFn != nullptr)
    {
        std::uint32_t word = 0U;
        if (!backend->trngWordFn(backend->context, &word))
        {
            break;
        }
        for (std::size_t b = 0U; b < 4U && off < dst.size(); ++b)
        {
            dst[off++] = static_cast<std::uint8_t>((word >> (b * 8U)) & 0xFFU);
        }
    }
    std::uint64_t state = hostSeed ^ 0x9E3779B97F4A7C15ULL;
    while (off < dst.size())
    {
        state ^= state << 13U;
        state ^= state >> 7U;
        state ^= state << 17U;
        dst[off++] = static_cast<std::uint8_t>(state & 0xFFU);
    }
}

[[nodiscard]] inline int DecodeBase64Char(char c) noexcept
{
    if (c >= 'A' && c <= 'Z')
    {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z')
    {
        return (c - 'a') + 26;
    }
    if (c >= '0' && c <= '9')
    {
        return (c - '0') + 52;
    }
    return (c == '+') ? 62 : ((c == '/') ? 63 : -1);
}

inline bool ParseIpv4(std::string_view text, net::Ipv4Address& outIp) noexcept
{
    std::array<std::uint8_t, 4U> octets{};
    std::size_t idx = 0U;
    std::uint32_t val = 0U;
    bool hasDigit = false;
    for (const char c : text)
    {
        if (c >= '0' && c <= '9')
        {
            hasDigit = true;
            val = (val * 10U) + static_cast<std::uint32_t>(c - '0');
            if (val > 255U)
            {
                return false;
            }
        }
        else if (c == '.' && hasDigit && idx < 3U)
        {
            octets[idx++] = static_cast<std::uint8_t>(val);
            val = 0U;
            hasDigit = false;
        }
        else
        {
            return false;
        }
    }
    octets[3] = static_cast<std::uint8_t>(val);
    outIp = net::Ipv4Address{octets[0], octets[1], octets[2], octets[3]};
    return hasDigit && (idx == 3U);
}

inline bool DecodeSpkiPinBase64(std::string_view b64, net::SpkiSha256Digest& outDigest) noexcept
{
    if (b64.size() != 44U || b64[43] != '=')
    {
        return false;
    }
    std::size_t outPos = 0U;
    for (std::size_t i = 0U; i < b64.size(); i += 4U)
    {
        const int a = DecodeBase64Char(b64[i]);
        const int b = DecodeBase64Char(b64[i + 1U]);
        const int c = (b64[i + 2U] == '=') ? 0 : DecodeBase64Char(b64[i + 2U]);
        const int d = (b64[i + 3U] == '=') ? 0 : DecodeBase64Char(b64[i + 3U]);
        if (a < 0 || b < 0 || c < 0 || d < 0)
        {
            return false;
        }
        const std::uint32_t t =
            (static_cast<std::uint32_t>(a) << 18U) | (static_cast<std::uint32_t>(b) << 12U) |
            (static_cast<std::uint32_t>(c) << 6U) | static_cast<std::uint32_t>(d);
        const std::array<std::uint8_t, 3U> tri{static_cast<std::uint8_t>((t >> 16U) & 0xFFU),
                                               static_cast<std::uint8_t>((t >> 8U) & 0xFFU),
                                               static_cast<std::uint8_t>(t & 0xFFU)};
        const std::size_t emit = (b64[i + 2U] == '=') ? 1U : ((b64[i + 3U] == '=') ? 2U : 3U);
        for (std::size_t k = 0U; k < emit && outPos < outDigest.size(); ++k)
        {
            outDigest[outPos++] = tri[k];
        }
    }
    return outPos == outDigest.size();
}

inline bool RestoreEndpoint(TDeckBridgeSyncPump& pump, TDeckStorageClock& clock,
                            const apps::desktop_shell::DesktopShellLiveContext& ctx) noexcept
{
    constexpr auto scope = environment::settings_broker_service::SettingsScope::System;
    auto& store = clock.Settings().Store();
    const auto token = store.Get(scope, "bridge.token");
    const auto host = store.Get(scope, "bridge.host");
    const auto fallback = ctx.bridgeStatus.endpoint.empty() ? pump.kDefaultHostPort
                                                            : ctx.bridgeStatus.endpoint.view();
    return pump.Initialize().is_ok() &&
           pump.ConfigureEndpoint(host && !host->empty() ? *host : fallback,
                                  token ? *token : std::string_view{})
               .is_ok();
}
} // namespace gbx::system_image::bridge
