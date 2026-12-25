#include "gbx/Api/Security/CryptoBackendHook.hpp"

#include <atomic>

namespace gbx::api::security
{

namespace
{

std::atomic<const CryptoHardwareBackend*> g_activeBackend{nullptr};

} // namespace

void RegisterCryptoBackend(const CryptoHardwareBackend* backend) noexcept
{
    g_activeBackend.store(backend, std::memory_order_release);
}

const CryptoHardwareBackend* ActiveCryptoBackend() noexcept
{
    return g_activeBackend.load(std::memory_order_acquire);
}

} // namespace gbx::api::security
