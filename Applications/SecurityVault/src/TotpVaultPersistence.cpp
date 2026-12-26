/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   TotpVaultPersistence.cpp
 *
 * Implementation of RFC 6238 SHA-1/SHA-256/SHA-512 TOTP backed by real Wall
 * Clock Unix epoch and encrypted `/sd/sys/vault.enc` persistence.
 */

#include "gbx/Applications/SecurityVault/TotpVaultPersistence.hpp"

#include "gbx/Api/Security/HmacEngine.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/Security/Sha1Engine.hpp"
#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::apps::security_vault
{
using api::security::ScopedMemoryZeroizer;
using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;
using foundation::unexpected;

namespace
{

[[nodiscard]] std::uint32_t DynamicTruncate(std::span<const std::uint8_t> mac,
                                            std::uint8_t digits) noexcept
{
    const std::size_t off = static_cast<std::size_t>(mac[mac.size() - 1U] & 0x0FU);
    const std::uint32_t bin = (static_cast<std::uint32_t>(mac[off] & 0x7FU) << 24U) |
                              (static_cast<std::uint32_t>(mac[off + 1U]) << 16U) |
                              (static_cast<std::uint32_t>(mac[off + 2U]) << 8U) |
                              static_cast<std::uint32_t>(mac[off + 3U]);
    const std::uint32_t mod =
        (digits == 8U) ? 100'000'000U : ((digits == 7U) ? 10'000'000U : 1'000'000U);
    return bin % mod;
}

[[nodiscard]] Status DefaultWriteFile(std::string_view path,
                                      std::span<const std::uint8_t> data) noexcept
{
    const auto parsed = api::storage::Path::parse_normalized(path);
    if (!parsed.has_value())
    {
        return parsed.error();
    }
    auto file = api::storage::File::open(parsed.value(),
                                         api::storage::OpenOptions::write_create_truncate());
    if (!file.has_value())
    {
        return file.error();
    }
    Status st = file.value().write_all_at(0ULL, data);
    if (st.is_ok())
    {
        st = file.value().sync_all();
    }
    const Status closeSt = file.value().close();
    return st.is_ok() ? closeSt : st;
}

[[nodiscard]] Expected<std::size_t> DefaultReadFile(std::string_view path,
                                                    std::span<std::uint8_t> dst) noexcept
{
    const auto parsed = api::storage::Path::parse_normalized(path);
    if (!parsed.has_value())
    {
        return unexpected(parsed.error());
    }
    auto file = api::storage::File::open(parsed.value(), api::storage::OpenOptions::read_only());
    if (!file.has_value())
    {
        return unexpected(file.error());
    }
    const auto attr = file.value().attributes();
    const std::uint64_t size = attr.has_value() ? attr.value().size_bytes : 0ULL;
    if (size == 0ULL || size > dst.size())
    {
        (void)file.value().close();
        return unexpected(
            Status{size == 0ULL ? StatusCode::CheckpointCorrupt : StatusCode::BufferTooSmall});
    }
    const auto target = dst.subspan(0U, static_cast<std::size_t>(size));
    const auto readRes = file.value().read_at(0ULL, target);
    (void)file.value().close();
    if (!readRes.has_value())
    {
        return unexpected(readRes.error());
    }
    if (readRes.value() != target.size())
    {
        return unexpected(Status{StatusCode::CheckpointCorrupt});
    }
    return readRes.value();
}

[[nodiscard]] Status DefaultScrubFile(std::string_view path) noexcept
{
    const auto parsed = api::storage::Path::parse_normalized(path);
    if (!parsed.has_value())
    {
        return parsed.error();
    }
    auto opened = api::storage::File::open(parsed.value(),
                                           api::storage::OpenOptions{}.read(true).write(true));
    if (opened.has_value())
    {
        const auto attr = opened.value().attributes();
        const std::uint64_t total = attr.has_value() ? attr.value().size_bytes : 0ULL;
        std::array<std::uint8_t, 256U> zeros{};
        std::uint64_t off = 0ULL;
        while (off < total)
        {
            const std::size_t step = static_cast<std::size_t>(
                (total - off < zeros.size()) ? (total - off) : zeros.size());
            if (!opened.value().write_all_at(off, {zeros.data(), step}).is_ok())
            {
                break;
            }
            off += step;
        }
        (void)opened.value().sync_all();
        (void)opened.value().close();
    }
    return api::storage::Directory::remove_file(parsed.value());
}

} // namespace

Expected<std::uint32_t> TotpVaultPersistence::GenerateTotp(std::span<const std::uint8_t> secret,
                                                           std::uint64_t unixSeconds,
                                                           TotpHashAlgorithm algorithm,
                                                           std::uint32_t periodSeconds,
                                                           std::uint8_t digits) noexcept
{
    if (secret.empty() || periodSeconds == 0U || digits < 6U || digits > 8U)
    {
        return unexpected(Status{StatusCode::InvalidArgument});
    }
    std::array<std::uint8_t, 8U> counter{};
    foundation::write_big_endian_u64(counter.data(), unixSeconds / periodSeconds);

    if (algorithm == TotpHashAlgorithm::Sha1)
    {
        auto mac = api::security::Sha1Engine::ComputeHmac(secret, counter);
        if (!mac.has_value())
        {
            return unexpected(mac.error());
        }
        ScopedMemoryZeroizer guard{std::span<std::uint8_t>{mac.value()}};
        return DynamicTruncate(mac.value(), digits);
    }
    if (algorithm == TotpHashAlgorithm::Sha256)
    {
        auto mac = api::security::HmacEngine::Compute(secret, counter);
        if (!mac.has_value())
        {
            return unexpected(mac.error());
        }
        ScopedMemoryZeroizer guard{std::span<std::uint8_t>{mac.value()}};
        return DynamicTruncate(mac.value(), digits);
    }
    if (algorithm == TotpHashAlgorithm::Sha512)
    {
        auto mac = detail::ComputeHmacSha512(secret, counter);
        if (!mac.has_value())
        {
            return unexpected(mac.error());
        }
        ScopedMemoryZeroizer guard{std::span<std::uint8_t>{mac.value()}};
        return DynamicTruncate(mac.value(), digits);
    }
    return unexpected(Status{StatusCode::NotSupported});
}

Expected<std::uint32_t> TotpVaultPersistence::GenerateTotpNow(std::span<const std::uint8_t> secret,
                                                              TotpHashAlgorithm algorithm,
                                                              std::uint32_t periodSeconds,
                                                              std::uint8_t digits) noexcept
{
    const auto nowUtc = api::system::SystemClock::now_utc();
    if (!nowUtc.has_value())
    {
        return unexpected(nowUtc.error());
    }
    if (nowUtc.value().unix_seconds < kMinPlausibleUnixSeconds)
    {
        return unexpected(Status{StatusCode::InvalidState});
    }
    return GenerateTotp(secret, static_cast<std::uint64_t>(nowUtc.value().unix_seconds), algorithm,
                        periodSeconds, digits);
}

Expected<std::uint32_t>
TotpVaultPersistence::ComputeEntryTotpNow(TotpVaultModel& vault, std::size_t slotIndex,
                                          std::uint64_t nowMs, TotpHashAlgorithm algorithm) noexcept
{
    CredentialRecord rec{};
    if (const Status st = vault.ReadEntry(slotIndex, rec, nowMs); !st.is_ok())
    {
        return unexpected(st);
    }
    if (!rec.hasTotp)
    {
        rec.Clear();
        return unexpected(Status{StatusCode::NotFound});
    }
    const auto code =
        GenerateTotpNow(std::span<const std::uint8_t>{rec.totpSecret.data(), rec.totpSecretLen},
                        algorithm, rec.totpPeriodSeconds, rec.totpDigits);
    rec.Clear();
    return code;
}

Status TotpVaultPersistence::SaveToFile(const TotpVaultModel& vault, std::string_view path,
                                        const VaultFileHooks* hooks) noexcept
{
    std::array<std::uint8_t, kMaxEnvelopeBytes> env{};
    ScopedMemoryZeroizer guard{std::span<std::uint8_t>{env}};
    const auto saved = vault.SaveCheckpoint(env);
    if (!saved.has_value())
    {
        return saved.error();
    }
    const std::span<const std::uint8_t> payload{env.data(), saved.value()};
    if (hooks != nullptr && hooks->writeFile != nullptr)
    {
        return hooks->writeFile(hooks->userContext, path, payload);
    }
    return DefaultWriteFile(path, payload);
}

Status TotpVaultPersistence::LoadFromFile(TotpVaultModel& vault, std::string_view path,
                                          const VaultFileHooks* hooks) noexcept
{
    std::array<std::uint8_t, kMaxEnvelopeBytes> env{};
    ScopedMemoryZeroizer guard{std::span<std::uint8_t>{env}};
    const auto readRes = (hooks != nullptr && hooks->readFile != nullptr)
                             ? hooks->readFile(hooks->userContext, path, env)
                             : DefaultReadFile(path, env);
    if (!readRes.has_value())
    {
        return readRes.error();
    }
    return vault.RestoreCheckpoint({env.data(), readRes.value()});
}

Status TotpVaultPersistence::ScrubFile(std::string_view path, const VaultFileHooks* hooks) noexcept
{
    if (hooks != nullptr && hooks->scrubFile != nullptr)
    {
        return hooks->scrubFile(hooks->userContext, path);
    }
    return DefaultScrubFile(path);
}

} // namespace gbx::apps::security_vault
