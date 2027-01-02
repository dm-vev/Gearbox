// Gearbox6 OS | BookReader | RFC 1951 DEFLATE and RFC 1952 Gzip.
#pragma once

#include "DeflateWindow.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Crc32.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::book_reader
{

/// @brief Zero-heap RFC 1951 DEFLATE and RFC 1952 Gzip inflater.
class EpubDeflate
{
public:
    /// @brief Inflates a raw RFC 1951 DEFLATE stream directly into `out`.
    [[nodiscard]] static foundation::Expected<std::size_t>
    InflateRaw(std::span<const std::uint8_t> compressed, std::span<std::uint8_t> out,
               std::size_t* outConsumed = nullptr) noexcept
    {
        return InflateStream({compressed}, {out, out.size()}, outConsumed);
    }
    [[nodiscard]] static foundation::Expected<std::size_t>
    InflateStream(DeflateInput input, DeflateWindow out,
                  std::size_t* outConsumed = nullptr) noexcept
    {
        BitReader br{input};
        std::size_t outPos = 0U;
        std::uint32_t bfinal = 0U, btype = 0U;
        do
        {
            if (!br.ReadBits(1U, bfinal) || !br.ReadBits(2U, btype))
            {
                return Fail(foundation::StatusCode::MalformedPayload);
            }
            const auto st = (btype == 0U)   ? InflateStored(br, out, outPos)
                            : (btype == 1U) ? InflateFixed(br, out, outPos)
                            : (btype == 2U) ? InflateDynamic(br, out, outPos)
                                            : foundation::StatusCode::MalformedPayload;
            if (!st.is_ok())
            {
                return foundation::unexpected(st);
            }
        } while (bfinal == 0U);
        outConsumed != nullptr ? (*outConsumed = br.pos - (br.bits / 8U)) : 0U;
        return outPos;
    }

    /// @brief Inflates an RFC 1952 Gzip container into `out`, verifying CRC-32 and ISIZE.
    [[nodiscard]] static foundation::Expected<std::size_t>
    InflateGzip(std::span<const std::uint8_t> gz, std::span<std::uint8_t> out) noexcept
    {
        std::size_t hdrEnd = 0U, consumed = 0U;
        const auto hst = ParseGzipHeader(gz, hdrEnd);
        const auto inf =
            hst.is_ok() ? InflateRaw(gz.subspan(hdrEnd, gz.size() - hdrEnd - 8U), out, &consumed)
                        : foundation::unexpected(hst);
        if (!inf.has_value() || (hdrEnd + consumed + 8U) > gz.size())
        {
            return !inf.has_value() ? inf : Fail(foundation::StatusCode::MalformedPayload);
        }
        const std::size_t trl = hdrEnd + consumed;
        const bool ok = foundation::Crc32::Compute(out.subspan(0U, inf.value())) ==
                            foundation::read_little_endian_u32(gz.data() + trl) &&
                        static_cast<std::uint32_t>(inf.value()) ==
                            foundation::read_little_endian_u32(gz.data() + trl + 4U);
        return ok ? inf : Fail(foundation::StatusCode::CheckpointCorrupt);
    }

private:
    static constexpr std::uint32_t kMaxBits = 15U;
    static constexpr std::size_t kMaxLit = 288U, kMaxDist = 32U, kMaxCl = 19U;
    [[nodiscard]] static foundation::Expected<std::size_t> Fail(foundation::StatusCode c) noexcept
    {
        return foundation::unexpected(foundation::Status{c});
    }
    struct BitReader
    {
        DeflateInput data{};
        std::size_t pos{0U};
        std::uint64_t buf{0U};
        std::uint32_t bits{0U};

        [[nodiscard]] bool ReadBits(std::uint32_t n, std::uint32_t& out) noexcept
        {
            std::uint8_t byte{};
            while (bits < n && data.Read(pos, byte))
            {
                buf |= static_cast<std::uint64_t>(byte) << bits;
                ++pos;
                bits += 8U;
            }
            if (bits < n)
            {
                return false;
            }
            out = (n == 0U) ? 0U : static_cast<std::uint32_t>(buf & ((1ULL << n) - 1ULL));
            return (buf >>= n, bits -= n, true);
        }

        [[nodiscard]] bool ReadByte(std::uint8_t& b) noexcept
        {
            return (bits >= 8U)
                       ? (b = static_cast<std::uint8_t>(buf & 0xFFU), buf >>= 8U, bits -= 8U, true)
                       : (data.Read(pos, b) && (++pos, true));
        }
    };

    template <std::size_t MaxSyms> struct HuffmanTable
    {
        std::array<std::uint16_t, kMaxBits + 1U> counts{};
        std::array<std::uint16_t, MaxSyms> syms{};

        [[nodiscard]] bool Build(std::span<const std::uint8_t> lens) noexcept
        {
            counts.fill(0U);
            for (const std::uint8_t l : lens)
            {
                if (l > kMaxBits)
                {
                    return false;
                }
                ++counts[l];
            }
            std::int32_t left = 1;
            std::array<std::uint16_t, kMaxBits + 1U> offs{};
            for (std::uint32_t b = 1U; b <= kMaxBits; ++b)
            {
                left = (left << 1) - static_cast<std::int32_t>(counts[b]);
                if (left < 0)
                {
                    return false;
                }
                offs[b] =
                    (b == 1U) ? 0U : static_cast<std::uint16_t>(offs[b - 1U] + counts[b - 1U]);
            }
            for (std::size_t s = 0U; s < lens.size(); ++s)
            {
                if (lens[s] != 0U)
                {
                    syms[offs[lens[s]]++] = static_cast<std::uint16_t>(s);
                }
            }
            return true;
        }

        [[nodiscard]] bool Decode(BitReader& br, std::uint16_t& outSym) const noexcept
        {
            std::int32_t code = 0, first = 0;
            std::size_t idx = 0U;
            for (std::uint32_t len = 1U, bit = 0U; len <= kMaxBits && br.ReadBits(1U, bit); ++len)
            {
                code |= static_cast<std::int32_t>(bit);
                const std::int32_t cnt = counts[len];
                if ((code - cnt) < first)
                {
                    return (outSym = syms[idx + static_cast<std::size_t>(code - first)], true);
                }
                idx += static_cast<std::size_t>(cnt);
                first = (first + cnt) << 1, code <<= 1;
            }
            return false;
        }
    };

    [[nodiscard]] static foundation::Status InflateStored(BitReader& br, const DeflateWindow& out,
                                                          std::size_t& outPos) noexcept
    {
        const std::uint32_t skip = br.bits & 7U;
        br.buf >>= skip, br.bits -= skip;
        std::array<std::uint8_t, 4U> h{};
        std::size_t hn = 0U;
        for (; hn < 4U && br.ReadByte(h[hn]); ++hn)
        {
        }
        const auto len = (hn == 4U) ? foundation::read_little_endian_u16(h.data()) : 0U;
        const auto nlen = (hn == 4U) ? foundation::read_little_endian_u16(h.data() + 2U) : 0U;
        if (hn != 4U || static_cast<std::uint16_t>(len ^ nlen) != 0xFFFFU ||
            len > out.limit - outPos)
        {
            return (hn == 4U && static_cast<std::uint16_t>(len ^ nlen) == 0xFFFFU)
                       ? foundation::StatusCode::BufferTooSmall
                       : foundation::StatusCode::MalformedPayload;
        }
        for (std::uint16_t i = 0U; i < len; ++i)
        {
            std::uint8_t byte{};
            if (!br.ReadByte(byte) || !out.Put(outPos++, byte))
            {
                return foundation::StatusCode::MalformedPayload;
            }
        }
        return foundation::Status::ok();
    }

    [[nodiscard]] static foundation::Status
    InflateCodes(BitReader& br, const HuffmanTable<kMaxLit>& lt, const HuffmanTable<kMaxDist>& dt,
                 const DeflateWindow& out, std::size_t& outPos) noexcept
    {
        // clang-format off
        static constexpr std::array<std::uint16_t, 29U> kLb{3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
        static constexpr std::array<std::uint8_t, 29U> kLe{0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
        static constexpr std::array<std::uint16_t, 30U> kDb{1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
        static constexpr std::array<std::uint8_t, 30U> kDe{0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
        // clang-format on
        std::uint16_t sym = 0U, dsym = 0U;
        std::uint32_t ex = 0U, dex = 0U;
        while (lt.Decode(br, sym))
        {
            if (sym == 256U)
            {
                return foundation::Status::ok();
            }
            if (sym < 256U)
            {
                if (!out.Put(outPos++, static_cast<std::uint8_t>(sym)))
                {
                    return foundation::StatusCode::BufferTooSmall;
                }

                continue;
            }
            if (sym > 285U || !br.ReadBits(kLe[sym - 257U], ex) || !dt.Decode(br, dsym) ||
                dsym > 29U || !br.ReadBits(kDe[dsym], dex))
            {
                return foundation::StatusCode::MalformedPayload;
            }
            const std::size_t len = kLb[sym - 257U] + ex, dist = kDb[dsym] + dex;
            if (dist == 0U || dist > outPos || len > out.limit - outPos)
            {
                return (dist == 0U || dist > outPos) ? foundation::StatusCode::MalformedPayload
                                                     : foundation::StatusCode::BufferTooSmall;
            }
            for (std::size_t i = 0U; i < len; ++i)
            {
                if (!out.Put(outPos, out.Previous(outPos - dist)))
                    return foundation::StatusCode::BufferTooSmall;
                ++outPos;
            }
        }
        return foundation::StatusCode::MalformedPayload;
    }

    [[nodiscard]] static foundation::Status InflateFixed(BitReader& br, const DeflateWindow& out,
                                                         std::size_t& outPos) noexcept
    {
        std::array<std::uint8_t, kMaxLit> ll{};
        std::array<std::uint8_t, kMaxDist> dl{};
        for (std::size_t i = 0U; i < kMaxLit; ++i)
        {
            ll[i] = (i < 144U) ? 8U : (i < 256U) ? 9U : (i < 280U) ? 7U : 8U;
        }
        dl.fill(5U);
        HuffmanTable<kMaxLit> lt{};
        HuffmanTable<kMaxDist> dt{};
        return (lt.Build(ll) && dt.Build(dl)) ? InflateCodes(br, lt, dt, out, outPos)
                                              : foundation::StatusCode::MalformedPayload;
    }

    [[nodiscard]] static foundation::Status InflateDynamic(BitReader& br, const DeflateWindow& out,
                                                           std::size_t& outPos) noexcept
    {
        // clang-format off
        static constexpr std::array<std::uint8_t, kMaxCl> kOrd{16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
        // clang-format on
        std::uint32_t nl = 0U, nd = 0U, nc = 0U, v = 0U;
        if (!br.ReadBits(5U, nl) || !br.ReadBits(5U, nd) || !br.ReadBits(4U, nc) || nl > 29U ||
            nd > 29U || nc > 15U)
        {
            return foundation::StatusCode::MalformedPayload;
        }
        nl += 257U, nd += 1U, nc += 4U;
        std::array<std::uint8_t, kMaxCl> cl{};
        HuffmanTable<kMaxCl> ct{};
        std::array<std::uint8_t, kMaxLit + kMaxDist> lens{};
        std::uint16_t sym = 0U;
        std::uint32_t ci = 0U;
        for (; ci < nc && br.ReadBits(3U, v); ++ci)
        {
            cl[kOrd[ci]] = static_cast<std::uint8_t>(v);
        }
        if (ci != nc || !ct.Build(cl))
        {
            return foundation::StatusCode::MalformedPayload;
        }
        for (std::size_t idx = 0U; idx < (nl + nd);)
        {
            if (!ct.Decode(br, sym))
            {
                return foundation::StatusCode::MalformedPayload;
            }
            if (sym < 16U)
            {
                lens[idx++] = static_cast<std::uint8_t>(sym);
                continue;
            }
            const std::uint32_t eb = (sym == 16U) ? 2U : (sym == 17U) ? 3U : 7U;
            const std::size_t rep = (sym == 18U) ? 11U : 3U;
            if (sym > 18U || (sym == 16U && idx == 0U) || !br.ReadBits(eb, v) ||
                (idx + rep + v) > (nl + nd))
            {
                return foundation::StatusCode::MalformedPayload;
            }
            const std::uint8_t val = (sym == 16U) ? lens[idx - 1U] : 0U;
            for (std::size_t k = 0U; k < (rep + v); ++k)
            {
                lens[idx++] = val;
            }
        }
        HuffmanTable<kMaxLit> lt{};
        HuffmanTable<kMaxDist> dt{};
        return (lens[256U] != 0U && lt.Build({lens.data(), nl}) && dt.Build({lens.data() + nl, nd}))
                   ? InflateCodes(br, lt, dt, out, outPos)
                   : foundation::StatusCode::MalformedPayload;
    }

    [[nodiscard]] static foundation::Status ParseGzipHeader(std::span<const std::uint8_t> gz,
                                                            std::size_t& outOff) noexcept
    {
        if (gz.size() < 18U || gz[0] != 0x1FU || gz[1] != 0x8BU || gz[2] != 0x08U ||
            (gz[3] & 0xE0U) != 0U)
        {
            return foundation::StatusCode::MalformedPayload;
        }
        std::size_t off = ((gz[3] & 0x04U) != 0U)
                              ? (12U + foundation::read_little_endian_u16(gz.data() + 10U))
                              : 10U;
        for (const std::uint8_t bit : {std::uint8_t{0x08U}, std::uint8_t{0x10U}})
        {
            while ((gz[3] & bit) != 0U && off < gz.size() && gz[off] != 0U)
            {
                ++off;
            }
            off += ((gz[3] & bit) != 0U && off < gz.size()) ? 1U : 0U;
        }
        off += ((gz[3] & 0x02U) != 0U) ? 2U : 0U;
        return (off + 8U <= gz.size()) ? (outOff = off, foundation::Status::ok())
                                       : foundation::StatusCode::MalformedPayload;
    }
};

} // namespace gbx::apps::book_reader
