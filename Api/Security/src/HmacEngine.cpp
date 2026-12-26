/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   HmacEngine.cpp
 *
 * RFC 2104 HMAC-SHA-256, RFC 5869 HKDF, and RFC 8018 PBKDF2 implementation
 * with scoped zeroization of intermediate key buffers and zero heap allocation.
 */

#include "gbx/Api/Security/HmacEngine.hpp"

#include <array>
#include <cstring>

#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::api::security
{

namespace
{

[[nodiscard]] foundation::Status
ComputeHmacParts(HmacEngine& engine, std::span<const std::uint8_t> key,
                 std::span<const std::uint8_t> partA, std::span<const std::uint8_t> partB,
                 std::span<std::uint8_t, HmacEngine::kTagBytes> out) noexcept
{
    auto status = engine.Init(key);
    if (status.is_ok() && !partA.empty())
    {
        status = engine.Update(partA);
    }
    if (status.is_ok() && !partB.empty())
    {
        status = engine.Update(partB);
    }
    if (status.is_ok())
    {
        status = engine.Finalize(out);
    }
    return status;
}

[[nodiscard]] foundation::Status
ComputePbkdf2Block(std::span<const std::uint8_t> password, std::span<const std::uint8_t> salt,
                   std::uint32_t iterations, std::uint32_t blockIndex,
                   std::span<std::uint8_t, HmacEngine::kTagBytes> out) noexcept
{
    std::array<std::uint8_t, HmacEngine::kTagBytes> u{};
    std::array<std::uint8_t, 4U> indexBytes{};
    ScopedMemoryZeroizer uGuard{std::span<std::uint8_t>{u}};
    foundation::write_big_endian_u32(indexBytes.data(), blockIndex);
    HmacEngine engine{};

    auto status = ComputeHmacParts(engine, password, salt, indexBytes, u);
    if (!status.is_ok())
    {
        return status;
    }
    std::memcpy(out.data(), u.data(), HmacEngine::kTagBytes);
    for (std::uint32_t iter = 1U; iter < iterations; ++iter)
    {
        status = ComputeHmacParts(engine, password, u, {}, u);
        if (!status.is_ok())
        {
            return status;
        }
        for (std::size_t j = 0U; j < HmacEngine::kTagBytes; ++j)
        {
            out[j] = static_cast<std::uint8_t>(out[j] ^ u[j]);
        }
    }
    return foundation::Status::ok();
}

} // namespace

HmacEngine::~HmacEngine() noexcept
{
    Wipe();
}

foundation::Status HmacEngine::Init(std::span<const std::uint8_t> key) noexcept
{
    std::array<std::uint8_t, kBlockBytes> keyBlock{};
    std::array<std::uint8_t, kBlockBytes> ipad{};
    std::array<std::uint8_t, kBlockBytes> opad{};
    ScopedMemoryZeroizer keyGuard{std::span<std::uint8_t>{keyBlock}};
    ScopedMemoryZeroizer ipadGuard{std::span<std::uint8_t>{ipad}};
    ScopedMemoryZeroizer opadGuard{std::span<std::uint8_t>{opad}};

    // Per RFC 2104, keys longer than one block are hashed down before XORing ipad/opad.
    if (key.size() > kBlockBytes)
    {
        auto hashed = Sha256Engine::Compute(key);
        ScopedMemoryZeroizer hashedGuard{std::span<std::uint8_t>{hashed}};
        std::memcpy(keyBlock.data(), hashed.data(), kTagBytes);
    }
    else if (!key.empty())
    {
        std::memcpy(keyBlock.data(), key.data(), key.size());
    }
    for (std::size_t i = 0U; i < kBlockBytes; ++i)
    {
        ipad[i] = static_cast<std::uint8_t>(keyBlock[i] ^ 0x36U);
        opad[i] = static_cast<std::uint8_t>(keyBlock[i] ^ 0x5CU);
    }
    m_inner.Reset();
    m_inner.Update(ipad);
    m_outer.Reset();
    m_outer.Update(opad);
    m_initialized = true;
    return foundation::Status::ok();
}

foundation::Status HmacEngine::Update(std::span<const std::uint8_t> data) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    m_inner.Update(data);
    return foundation::Status::ok();
}

foundation::Status HmacEngine::Finalize(std::span<std::uint8_t, kTagBytes> outTag) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    std::array<std::uint8_t, kTagBytes> innerDigest{};
    ScopedMemoryZeroizer innerGuard{std::span<std::uint8_t>{innerDigest}};
    m_inner.Finalize(innerDigest);
    m_outer.Update(innerDigest);
    m_outer.Finalize(outTag);
    m_initialized = false;
    return foundation::Status::ok();
}

void HmacEngine::Wipe() noexcept
{
    m_inner.Wipe();
    m_outer.Wipe();
    m_initialized = false;
}

foundation::Expected<Sha256Engine::Sha256Digest>
HmacEngine::Compute(std::span<const std::uint8_t> key,
                    std::span<const std::uint8_t> message) noexcept
{
    HmacEngine engine{};
    Sha256Engine::Sha256Digest tag{};
    const auto status = ComputeHmacParts(engine, key, message, {}, tag);
    if (!status.is_ok())
    {
        return status;
    }
    return tag;
}

bool HmacEngine::VerifyConstantTime(std::span<const std::uint8_t> key,
                                    std::span<const std::uint8_t> message,
                                    std::span<const std::uint8_t> expectedTag) noexcept
{
    if (expectedTag.size() != kTagBytes)
    {
        return false;
    }
    auto computed = Compute(key, message);
    if (!computed.has_value())
    {
        return false;
    }
    ScopedMemoryZeroizer computedGuard{std::span<std::uint8_t>{computed.value()}};
    return constant_time_equals(computed.value(), expectedTag);
}

foundation::Status HmacEngine::HkdfExtract(std::span<const std::uint8_t> salt,
                                           std::span<const std::uint8_t> inputKeyMaterial,
                                           std::span<std::uint8_t, kTagBytes> outPrk) noexcept
{
    static constexpr std::array<std::uint8_t, kTagBytes> kZeroSalt{};
    const auto effectiveSalt = salt.empty() ? std::span<const std::uint8_t>{kZeroSalt} : salt;
    HmacEngine engine{};
    return ComputeHmacParts(engine, effectiveSalt, inputKeyMaterial, {}, outPrk);
}

foundation::Status HmacEngine::HkdfExpand(std::span<const std::uint8_t> prk,
                                          std::span<const std::uint8_t> info,
                                          std::span<std::uint8_t> outOkm) noexcept
{
    if (prk.size() < kTagBytes)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (outOkm.size() > kMaxHkdfOutputBytes)
    {
        return foundation::StatusCode::OutOfRange;
    }
    std::array<std::uint8_t, kTagBytes> block{};
    ScopedMemoryZeroizer blockGuard{std::span<std::uint8_t>{block}};
    std::size_t blockLen = 0U;
    std::size_t produced = 0U;
    std::uint8_t counter = 1U;
    HmacEngine engine{};
    while (produced < outOkm.size())
    {
        auto status = engine.Init(prk);
        if (status.is_ok() && blockLen > 0U)
        {
            status = engine.Update(std::span<const std::uint8_t>{block.data(), blockLen});
        }
        if (status.is_ok())
        {
            status = engine.Update(info);
        }
        if (status.is_ok())
        {
            status = engine.Update(std::span<const std::uint8_t>{&counter, 1U});
        }
        if (status.is_ok())
        {
            status = engine.Finalize(block);
        }
        if (!status.is_ok())
        {
            secure_zero_bytes(outOkm);
            return status;
        }
        const std::size_t needed = outOkm.size() - produced;
        const std::size_t copyCount = needed < kTagBytes ? needed : kTagBytes;
        std::memcpy(outOkm.data() + produced, block.data(), copyCount);
        produced += copyCount;
        blockLen = kTagBytes;
        ++counter;
    }
    return foundation::Status::ok();
}

foundation::Status HmacEngine::HkdfDerive(std::span<const std::uint8_t> salt,
                                          std::span<const std::uint8_t> inputKeyMaterial,
                                          std::span<const std::uint8_t> info,
                                          std::span<std::uint8_t> outOkm) noexcept
{
    std::array<std::uint8_t, kTagBytes> prk{};
    ScopedMemoryZeroizer prkGuard{std::span<std::uint8_t>{prk}};
    const auto extractStatus = HkdfExtract(salt, inputKeyMaterial, prk);
    if (!extractStatus.is_ok())
    {
        return extractStatus;
    }
    return HkdfExpand(prk, info, outOkm);
}

foundation::Status HmacEngine::Pbkdf2Derive(std::span<const std::uint8_t> password,
                                            std::span<const std::uint8_t> salt,
                                            std::uint32_t iterations,
                                            std::span<std::uint8_t> outDerivedKey) noexcept
{
    if (iterations == 0U || outDerivedKey.empty())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const std::size_t blockCount = (outDerivedKey.size() + kTagBytes - 1U) / kTagBytes;
#if SIZE_MAX > UINT32_MAX
    if (blockCount > 0xFFFFFFFFULL)
    {
        return foundation::StatusCode::OutOfRange;
    }
#endif
    std::array<std::uint8_t, kTagBytes> acc{};
    ScopedMemoryZeroizer accGuard{std::span<std::uint8_t>{acc}};
    std::size_t written = 0U;
    for (std::size_t idx = 1U; idx <= blockCount; ++idx)
    {
        const auto status =
            ComputePbkdf2Block(password, salt, iterations, static_cast<std::uint32_t>(idx), acc);
        if (!status.is_ok())
        {
            secure_zero_bytes(outDerivedKey);
            return status;
        }
        const std::size_t remaining = outDerivedKey.size() - written;
        const std::size_t copyCount = remaining < kTagBytes ? remaining : kTagBytes;
        std::memcpy(outDerivedKey.data() + written, acc.data(), copyCount);
        written += copyCount;
    }
    return foundation::Status::ok();
}

} // namespace gbx::api::security
