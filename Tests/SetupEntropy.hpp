// Host-only deterministic entropy for enrollment and vault integration tests.
#pragma once

#include "gbx/Api/Security/CryptoBackendHook.hpp"

namespace gbx::tests
{
class SetupEntropy
{
public:
    SetupEntropy() noexcept { api::security::RegisterCryptoBackend(&m_backend); }
    ~SetupEntropy() noexcept { api::security::RegisterCryptoBackend(m_previous); }
    SetupEntropy(const SetupEntropy&) = delete;
    SetupEntropy& operator=(const SetupEntropy&) = delete;

private:
    static bool NextWord(void* context, std::uint32_t* out) noexcept
    {
        *out = ++*static_cast<std::uint32_t*>(context);
        return true;
    }
    std::uint32_t m_word{};
    const api::security::CryptoHardwareBackend* m_previous{api::security::ActiveCryptoBackend()};
    const api::security::CryptoHardwareBackend m_backend{nullptr, nullptr, NextWord, &m_word};
};
} // namespace gbx::tests
