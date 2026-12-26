/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   FlacSubframe.cpp
 *
 * FLAC subframe decoders supporting `CONSTANT`, `VERBATIM`, `FIXED` (order 0..4),
 * quantized `LPC` (order 1..12), and Rice/Golomb residual partitioning.
 */

#include "FlacInternal.hpp"

namespace gbx::environment::audio_mixer_service::flac_detail
{
namespace
{

[[nodiscard]] bool DecodeRiceResiduals(FlacBitReader& br, std::size_t blockSize, std::size_t order,
                                       std::span<std::int32_t> out) noexcept
{
    std::uint32_t method = 0U, partOrder = 0U;
    if (!br.ReadUnsigned(2U, method) || method > 1U || !br.ReadUnsigned(4U, partOrder))
    {
        return false;
    }
    const std::size_t partitions = 1ULL << partOrder;
    const std::uint32_t paramBits = (method == 0U) ? 4U : 5U;
    const std::uint32_t escapeParam = (method == 0U) ? 15U : 31U;
    const std::size_t baseSamples = blockSize >> partOrder;
    if ((blockSize & (partitions - 1U)) != 0U || baseSamples < order)
    {
        return false;
    }

    std::size_t pos = order;
    for (std::size_t p = 0U; p < partitions; ++p)
    {
        const std::size_t count = (p == 0U) ? (baseSamples - order) : baseSamples;
        std::uint32_t riceParam = 0U;
        if (!br.ReadUnsigned(paramBits, riceParam))
        {
            return false;
        }
        if (riceParam == escapeParam)
        {
            std::uint32_t rawBits = 0U;
            if (!br.ReadUnsigned(5U, rawBits))
            {
                return false;
            }
            for (std::size_t i = 0U; i < count; ++i)
            {
                if (!br.ReadSigned(rawBits, out[pos++]))
                {
                    return false;
                }
            }
            continue;
        }
        for (std::size_t i = 0U; i < count; ++i)
        {
            std::uint32_t quotient = 0U, bit = 0U;
            while (true)
            {
                if (!br.ReadBit(bit))
                {
                    return false;
                }
                if (bit == 1U)
                {
                    break;
                }
                if (++quotient > 65536U)
                {
                    return false;
                }
            }
            std::uint32_t rem = 0U;
            if (riceParam > 0U && !br.ReadUnsigned(riceParam, rem))
            {
                return false;
            }
            const std::uint32_t zz = (quotient << riceParam) | rem;
            out[pos++] = ((zz & 1U) != 0U) ? -static_cast<std::int32_t>((zz >> 1U) + 1U)
                                           : static_cast<std::int32_t>(zz >> 1U);
        }
    }
    return true;
}

[[nodiscard]] bool DecodeFixedSubframe(FlacBitReader& br, std::size_t blockSize, std::size_t order,
                                       std::uint32_t bps, std::span<std::int32_t> out) noexcept
{
    if (order > 4U || order > blockSize)
    {
        return false;
    }
    for (std::size_t i = 0U; i < order; ++i)
    {
        if (!br.ReadSigned(bps, out[i]))
        {
            return false;
        }
    }
    if (!DecodeRiceResiduals(br, blockSize, order, out))
    {
        return false;
    }
    for (std::size_t i = order; i < blockSize; ++i)
    {
        std::int64_t pred = 0;
        switch (order)
        {
        case 0U:
            pred = 0;
            break;
        case 1U:
            pred = out[i - 1U];
            break;
        case 2U:
            pred = (2LL * out[i - 1U]) - out[i - 2U];
            break;
        case 3U:
            pred = (3LL * out[i - 1U]) - (3LL * out[i - 2U]) + out[i - 3U];
            break;
        case 4U:
            pred = (4LL * out[i - 1U]) - (6LL * out[i - 2U]) + (4LL * out[i - 3U]) - out[i - 4U];
            break;
        default:
            break;
        }
        out[i] = static_cast<std::int32_t>(pred + out[i]);
    }
    return true;
}

[[nodiscard]] bool DecodeLpcSubframe(FlacBitReader& br, std::size_t blockSize, std::size_t order,
                                     std::uint32_t bps, std::span<std::int32_t> out) noexcept
{
    if (order == 0U || order > 12U || order > blockSize)
    {
        return false;
    }
    for (std::size_t i = 0U; i < order; ++i)
    {
        if (!br.ReadSigned(bps, out[i]))
        {
            return false;
        }
    }
    std::uint32_t prec = 0U;
    std::int32_t shift = 0;
    if (!br.ReadUnsigned(4U, prec) || prec == 15U || !br.ReadSigned(5U, shift) || shift < 0)
    {
        return false;
    }
    prec += 1U;
    std::int32_t coeffs[12]{};
    for (std::size_t j = 0U; j < order; ++j)
    {
        if (!br.ReadSigned(prec, coeffs[j]))
        {
            return false;
        }
    }
    if (!DecodeRiceResiduals(br, blockSize, order, out))
    {
        return false;
    }
    for (std::size_t i = order; i < blockSize; ++i)
    {
        std::int64_t acc = 0;
        for (std::size_t j = 0U; j < order; ++j)
        {
            acc += static_cast<std::int64_t>(coeffs[j]) * out[i - 1U - j];
        }
        out[i] = static_cast<std::int32_t>((acc >> shift) + out[i]);
    }
    return true;
}

} // namespace

bool DecodeSubframe(FlacBitReader& br, std::size_t blockSize, std::uint32_t bps,
                    std::span<std::int32_t> out) noexcept
{
    std::uint32_t pad = 0U, type = 0U, wastedFlag = 0U;
    if (!br.ReadBit(pad) || pad != 0U || !br.ReadUnsigned(6U, type) || !br.ReadBit(wastedFlag))
    {
        return false;
    }
    std::uint32_t wasted = 0U;
    if (wastedFlag != 0U)
    {
        std::uint32_t b = 0U;
        do
        {
            if (!br.ReadBit(b))
            {
                return false;
            }
            wasted += 1U;
        } while (b == 0U && wasted < 32U);
    }
    const std::uint32_t effBps = bps - wasted;
    bool ok = false;
    if (type == 0U)
    {
        std::int32_t c = 0;
        ok = br.ReadSigned(effBps, c);
        for (std::size_t i = 0U; ok && i < blockSize; ++i)
        {
            out[i] = c;
        }
    }
    else if (type == 1U)
    {
        ok = true;
        for (std::size_t i = 0U; ok && i < blockSize; ++i)
        {
            ok = br.ReadSigned(effBps, out[i]);
        }
    }
    else if (type >= 8U && type <= 12U)
    {
        ok = DecodeFixedSubframe(br, blockSize, type - 8U, effBps, out);
    }
    else if (type >= 32U)
    {
        ok = DecodeLpcSubframe(br, blockSize, (type - 32U) + 1U, effBps, out);
    }
    if (ok && wasted > 0U)
    {
        for (std::size_t i = 0U; i < blockSize; ++i)
        {
            out[i] <<= wasted;
        }
    }
    return ok;
}

} // namespace gbx::environment::audio_mixer_service::flac_detail
