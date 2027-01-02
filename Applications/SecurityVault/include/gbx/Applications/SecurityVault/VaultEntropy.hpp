// Layer: Applications | Security Vault
#pragma once
#include "gbx/Api/Security/CryptoBackendHook.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include <span>

namespace gbx::apps::security_vault
{
inline constexpr std::uint32_t kLiveKdfIterations = 10000U;

// Never substitute wall time or a deterministic seed for device entropy.
inline bool FillRandom(std::span<std::uint8_t> out) noexcept
{
    const auto* backend = api::security::ActiveCryptoBackend();
    std::uint32_t word{};
    for (std::size_t i = 0; i < out.size(); ++i)
    {
        if ((i % 4U) == 0U &&
            (!backend || !backend->trngWordFn || !backend->trngWordFn(backend->context, &word)))
        {
            api::security::secure_zero_bytes(out);
            return false;
        }
        out[i] = static_cast<std::uint8_t>(word);
        word >>= 8U;
    }
    return true;
}
} // namespace gbx::apps::security_vault
