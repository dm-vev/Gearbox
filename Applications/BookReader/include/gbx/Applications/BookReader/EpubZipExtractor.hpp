/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: BookReader
 * File:   EpubZipExtractor.hpp
 *
 * Zero-heap ZIP EOCD / Central Directory / Local File Header parser plus
 * `META-INF/container.xml` and OPF `<spine>` XHTML chapter extractor using
 * `EpubDeflate.hpp` (STORE and DEFLATE with IEEE CRC-32 verification).
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/BookReader/EpubDeflate.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Crc32.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::book_reader
{

/// @brief Zero-heap ZIP archive and EPUB OPF spine chapter extractor.
class EpubZipExtractor
{
public:
    static constexpr std::size_t kMaxPathBytes = 128U;
    static constexpr std::size_t kMaxContainerBytes = 512U;
    static constexpr std::size_t kMaxOpfBytes = 2048U;

    /// @brief Returns true when `bytes` starts with ZIP local file header `PK\x03\x04`.
    [[nodiscard]] static bool IsZipArchive(std::span<const std::uint8_t> b) noexcept
    {
        return b.size() >= 4U && b[0] == 0x50U && b[1] == 0x4BU && b[2] == 0x03U && b[3] == 0x04U;
    }

    /// @brief Extracts a named entry from a ZIP archive into `out`, verifying CRC-32.
    [[nodiscard]] static foundation::Expected<std::size_t>
    ExtractEntry(std::span<const std::uint8_t> zip, std::string_view entryPath,
                 std::span<std::uint8_t> out) noexcept
    {
        std::size_t cdOff = 0U, cdSz = 0U, dataOff = 0U;
        ZipEntryMeta meta{};
        if (!FindEocd(zip, cdOff, cdSz))
        {
            return Fail(foundation::StatusCode::MalformedPayload);
        }
        if (!FindCentralEntry(zip, cdOff, cdSz, entryPath, meta))
        {
            return Fail(foundation::StatusCode::NotFound);
        }
        if (!LocateLocalData(zip, meta.localOff, dataOff) || meta.compSz > (zip.size() - dataOff))
        {
            return Fail(foundation::StatusCode::MalformedPayload);
        }
        const auto payload = zip.subspan(dataOff, meta.compSz);
        foundation::Expected<std::size_t> res = Fail(foundation::StatusCode::NotSupported);
        if (meta.method == 0U)
        {
            if (payload.size() > out.size())
            {
                return Fail(foundation::StatusCode::BufferTooSmall);
            }
            std::copy_n(payload.data(), payload.size(), out.data());
            res = payload.size();
        }
        else if (meta.method == 8U)
        {
            res = EpubDeflate::InflateRaw(payload, out);
        }
        if (!res.has_value())
        {
            return res;
        }
        return (foundation::Crc32::Compute(out.subspan(0U, res.value())) == meta.crc32)
                   ? res
                   : Fail(foundation::StatusCode::CheckpointCorrupt);
    }

    /// @brief Extracts the `chapterIndex`-th OPF `<spine>` XHTML document into `outXhtml`.
    [[nodiscard]] static foundation::Expected<std::size_t>
    ExtractChapterXhtml(std::span<const std::uint8_t> epub, std::span<std::uint8_t> outXhtml,
                        std::size_t chapterIndex = 0U) noexcept
    {
        std::array<std::uint8_t, kMaxContainerBytes> cBuf{};
        std::array<std::uint8_t, kMaxOpfBytes> oBuf{};
        std::array<char, kMaxPathBytes> opfPathBuf{}, chPathBuf{};
        auto cLen = ExtractEntry(epub, "META-INF/container.xml", cBuf);
        if (!cLen.has_value())
        {
            return cLen;
        }
        const std::size_t opfLen = ParseContainerOpfPath(
            {reinterpret_cast<const char*>(cBuf.data()), cLen.value()}, opfPathBuf);
        if (opfLen == 0U)
        {
            return Fail(foundation::StatusCode::MalformedPayload);
        }
        const std::string_view opfPath{opfPathBuf.data(), opfLen};
        auto oLen = ExtractEntry(epub, opfPath, oBuf);
        if (!oLen.has_value())
        {
            return oLen;
        }
        const std::size_t chLen =
            ResolveSpineChapterPath({reinterpret_cast<const char*>(oBuf.data()), oLen.value()},
                                    opfPath, chapterIndex, chPathBuf);
        return (chLen == 0U) ? Fail(foundation::StatusCode::NotFound)
                             : ExtractEntry(epub, {chPathBuf.data(), chLen}, outXhtml);
    }

private:
    friend class EpubStreamReader;
    struct ZipEntryMeta
    {
        std::uint16_t method{0U};
        std::uint32_t crc32{0U}, compSz{0U}, localOff{0U};
    };

    [[nodiscard]] static foundation::Expected<std::size_t> Fail(foundation::StatusCode c) noexcept
    {
        return foundation::unexpected(foundation::Status{c});
    }

    [[nodiscard]] static bool FindEocd(std::span<const std::uint8_t> zip, std::size_t& outOff,
                                       std::size_t& outSz) noexcept
    {
        if (zip.size() < 22U)
        {
            return false;
        }
        const std::size_t minOff = zip.size() - std::min<std::size_t>(zip.size(), 65557U);
        for (std::size_t i = zip.size() - 22U;; --i)
        {
            if (foundation::read_little_endian_u32(zip.data() + i) == 0x06054B50U)
            {
                const std::uint32_t cdSz = foundation::read_little_endian_u32(zip.data() + i + 12U);
                const std::uint32_t cdOf = foundation::read_little_endian_u32(zip.data() + i + 16U);
                const std::uint16_t cm = foundation::read_little_endian_u16(zip.data() + i + 20U);
                if (cm <= (zip.size() - i) && (zip.size() - i - cm) >= 22U && cdOf <= i &&
                    cdSz <= (i - cdOf))
                {
                    return (outOff = cdOf, outSz = cdSz, true);
                }
            }
            if (i == minOff)
            {
                break;
            }
        }
        return false;
    }

    [[nodiscard]] static std::string_view StripDotSlash(std::string_view p) noexcept
    {
        while (p.starts_with("./"))
        {
            p.remove_prefix(2U);
        }
        return p;
    }

    [[nodiscard]] static bool FindCentralEntry(std::span<const std::uint8_t> zip, std::size_t cdOff,
                                               std::size_t cdSz, std::string_view target,
                                               ZipEntryMeta& out) noexcept
    {
        const std::string_view normTarget = StripDotSlash(target);
        for (std::size_t p = cdOff, end = cdOff + cdSz; (p + 46U) <= end;)
        {
            if (foundation::read_little_endian_u32(zip.data() + p) != 0x02014B50U)
            {
                return false;
            }
            const std::uint16_t nLen = foundation::read_little_endian_u16(zip.data() + p + 28U);
            const std::uint16_t eLen = foundation::read_little_endian_u16(zip.data() + p + 30U);
            const std::uint16_t cLen = foundation::read_little_endian_u16(zip.data() + p + 32U);
            const std::size_t next = p + 46U + nLen + eLen + cLen;
            if (next > end)
            {
                return false;
            }
            if (StripDotSlash({reinterpret_cast<const char*>(zip.data() + p + 46U), nLen}) ==
                normTarget)
            {
                out.method = foundation::read_little_endian_u16(zip.data() + p + 10U);
                out.crc32 = foundation::read_little_endian_u32(zip.data() + p + 16U);
                out.compSz = foundation::read_little_endian_u32(zip.data() + p + 20U);
                out.localOff = foundation::read_little_endian_u32(zip.data() + p + 42U);
                return true;
            }
            p = next;
        }
        return false;
    }

    [[nodiscard]] static bool LocateLocalData(std::span<const std::uint8_t> zip, std::size_t off,
                                              std::size_t& outDataOff) noexcept
    {
        if (off > zip.size() || (zip.size() - off) < 30U ||
            foundation::read_little_endian_u32(zip.data() + off) != 0x04034B50U)
        {
            return false;
        }
        const std::size_t hdr = 30U + foundation::read_little_endian_u16(zip.data() + off + 26U) +
                                foundation::read_little_endian_u16(zip.data() + off + 28U);
        return (hdr <= (zip.size() - off)) ? (outDataOff = off + hdr, true) : false;
    }

    [[nodiscard]] static std::string_view ReadXmlAttr(std::string_view tag,
                                                      std::string_view attr) noexcept
    {
        for (std::size_t pos = 0U; (pos = tag.find(attr, pos)) != std::string_view::npos;
             pos += attr.size())
        {
            const bool ws = (pos > 0U) && (tag[pos - 1U] == ' ' || tag[pos - 1U] == '\t' ||
                                           tag[pos - 1U] == '\r' || tag[pos - 1U] == '\n');
            const std::size_t eq = pos + attr.size();
            if (ws && (eq + 1U) < tag.size() && tag[eq] == '=' &&
                (tag[eq + 1U] == '"' || tag[eq + 1U] == '\''))
            {
                const char q = tag[eq + 1U];
                const std::size_t end = tag.find(q, eq + 2U);
                return (end == std::string_view::npos) ? std::string_view{}
                                                       : tag.substr(eq + 2U, end - (eq + 2U));
            }
        }
        return {};
    }

    [[nodiscard]] static std::size_t ParseContainerOpfPath(std::string_view xml,
                                                           std::span<char> out) noexcept
    {
        for (std::size_t rf = 0U; (rf = xml.find("<rootfile", rf)) != std::string_view::npos;
             rf += 9U)
        {
            const char next = ((rf + 9U) < xml.size()) ? xml[rf + 9U] : '\0';
            if (next != ' ' && next != '\t' && next != '\r' && next != '\n')
            {
                continue;
            }
            const std::size_t cl = xml.find('>', rf);
            if (cl == std::string_view::npos)
            {
                return 0U;
            }
            const std::string_view val = ReadXmlAttr(xml.substr(rf, cl - rf), "full-path");
            return (val.empty() || val.size() > out.size())
                       ? 0U
                       : (std::copy_n(val.data(), val.size(), out.data()), val.size());
        }
        return 0U;
    }

    [[nodiscard]] static std::size_t JoinRelativePath(std::string_view baseFile,
                                                      std::string_view relHref,
                                                      std::span<char> out) noexcept
    {
        const std::size_t sl = baseFile.rfind('/');
        std::string_view dir =
            (sl == std::string_view::npos) ? std::string_view{} : baseFile.substr(0U, sl);
        std::string_view href = StripDotSlash(relHref);
        while (href.starts_with("../"))
        {
            if (dir.empty())
            {
                return 0U;
            }
            href.remove_prefix(3U);
            const std::size_t ps = dir.rfind('/');
            dir = (ps == std::string_view::npos) ? std::string_view{} : dir.substr(0U, ps);
        }
        const std::size_t need = (dir.empty() ? 0U : (dir.size() + 1U)) + href.size();
        if (href.empty() || need > out.size())
        {
            return 0U;
        }
        std::size_t pos = 0U;
        if (!dir.empty())
        {
            std::copy_n(dir.data(), dir.size(), out.data());
            pos = dir.size();
            out[pos++] = '/';
        }
        std::copy_n(href.data(), href.size(), out.data() + pos);
        return pos + href.size();
    }

    [[nodiscard]] static std::size_t ResolveSpineChapterPath(std::string_view opf,
                                                             std::string_view opfPath,
                                                             std::size_t chIdx,
                                                             std::span<char> out) noexcept
    {
        std::size_t cur = opf.find("<spine");
        if (cur == std::string_view::npos)
        {
            return 0U;
        }
        std::string_view idref{};
        for (std::size_t idx = 0U; idx <= chIdx; ++idx)
        {
            const std::size_t ir = opf.find("<itemref", cur);
            const std::size_t cl = (ir == std::string_view::npos) ? ir : opf.find('>', ir);
            if (cl == std::string_view::npos)
            {
                return 0U;
            }
            idref = ReadXmlAttr(opf.substr(ir, cl - ir), "idref");
            cur = cl + 1U;
        }
        for (std::size_t mp = 0U;
             !idref.empty() && (mp = opf.find("<item", mp)) != std::string_view::npos;)
        {
            const char next = ((mp + 5U) < opf.size()) ? opf[mp + 5U] : '\0';
            if (next != ' ' && next != '\t' && next != '\r' && next != '\n')
            {
                mp += 5U;
                continue;
            }
            const std::size_t cl = opf.find('>', mp);
            if (cl == std::string_view::npos)
            {
                break;
            }
            const std::string_view tag = opf.substr(mp, cl - mp);
            if (ReadXmlAttr(tag, "id") == idref)
            {
                return JoinRelativePath(opfPath, ReadXmlAttr(tag, "href"), out);
            }
            mp = cl + 1U;
        }
        return 0U;
    }
};

} // namespace gbx::apps::book_reader
