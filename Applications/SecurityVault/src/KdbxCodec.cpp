// Layer: Applications | KDBX interchange and bounded caller-owned workspace
#include "gbx/Applications/SecurityVault/KdbxCodec.hpp"

#include <algorithm>
#include <cstring>

#include "../../BookReader/include/gbx/Applications/BookReader/EpubDeflate.hpp"
#include "gbx/Api/Security/HmacEngine.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::apps::security_vault
{
namespace kdbx_detail
{
void ApplyChaCha20(std::span<const std::uint8_t, 32U> key, std::span<const std::uint8_t, 12U> nonce,
                   std::span<const std::uint8_t> in, std::span<std::uint8_t> out) noexcept;
foundation::Status SerializeVaultXml(const TotpVaultModel& vault, std::uint64_t nowMs,
                                     std::span<std::uint8_t> outXml, std::size_t& outLen) noexcept;
void ImportVaultXmlEntries(std::string_view cursor, TotpVaultModel& destVault, std::uint64_t nowMs,
                           KdbxImportReport& report) noexcept;
} // namespace kdbx_detail

using api::security::constant_time_equals;
using api::security::HmacEngine;
using api::security::ScopedMemoryZeroizer;
using api::security::Sha256Engine;
using namespace foundation;

namespace
{
// clang-format off
constexpr std::array<std::uint8_t, 16U> kChaChaUuid{0xD6,0x03,0x8A,0x2B,0x8B,0x6F,0x4C,0x9C,0xA5,0x2A,0xD5,0xF4,0xEB,0x7D,0x0F,0x8C};
constexpr std::array<std::uint8_t, 16U> kAesCbcUuid{0x31,0xC1,0xF2,0xE6,0xBF,0x71,0x43,0x50,0xBE,0x58,0x05,0x21,0x6A,0xFC,0x5A,0xFF};
// clang-format on
constexpr std::string_view kKeyDom = "gbx.kdbx.key.v1", kMacDom = "gbx.kdbx.hmac.v1";

template <typename T> [[nodiscard]] Expected<T> Fail(StatusCode c) noexcept
{
    return unexpected(Status{c});
}

void DeriveKeys(std::span<const std::uint8_t> pass, std::span<const std::uint8_t, 32U> seed,
                std::span<std::uint8_t, 32U> ck, std::span<std::uint8_t, 32U> hk) noexcept
{
    auto dig = Sha256Engine::Compute(pass);
    ScopedMemoryZeroizer g{dig};
    (void)HmacEngine::HkdfDerive(
        seed, dig, {reinterpret_cast<const std::uint8_t*>(kKeyDom.data()), kKeyDom.size()}, ck);
    (void)HmacEngine::HkdfDerive(
        seed, dig, {reinterpret_cast<const std::uint8_t*>(kMacDom.data()), kMacDom.size()}, hk);
}

[[nodiscard]] Expected<std::size_t> Decompress(std::uint32_t flags,
                                               std::span<const std::uint8_t> in,
                                               std::span<std::uint8_t> out) noexcept
{
    if (flags == 1U)
    {
        return book_reader::EpubDeflate::InflateGzip(in, out);
    }
    return (flags != 0U || in.size() > out.size())
               ? Fail<std::size_t>((flags != 0U) ? StatusCode::NotSupported
                                                 : StatusCode::BufferTooSmall)
               : (std::memcpy(out.data(), in.data(), in.size()), Expected<std::size_t>{in.size()});
}

[[nodiscard]] bool ReadTlvEntry(BinaryReader& r, bool len32, std::uint8_t& outId,
                                std::span<const std::uint8_t>& outVal) noexcept
{
    const auto id = r.ReadU8();
    const auto sz = len32 ? r.ReadU32() : [&]() -> Expected<std::uint32_t>
    {
        const auto v = r.ReadU16();
        return v.has_value() ? Expected<std::uint32_t>{v.value()}
                             : Fail<std::uint32_t>(v.error().code());
    }();
    const auto sl = sz.has_value()
                        ? r.SliceBytes(sz.value())
                        : Fail<std::span<const std::uint8_t>>(StatusCode::MalformedPayload);
    return (id.has_value() && sl.has_value()) ? (outId = id.value(), outVal = sl.value(), true)
                                              : false;
}

[[nodiscard]] bool WriteTlv(BinaryWriter& w, std::uint8_t id, std::uint16_t ver,
                            std::span<const std::uint8_t> v) noexcept
{
    const bool okId = w.WriteU8(id).is_ok();
    return okId &&
           ((ver >= 4U) ? w.WriteU32(static_cast<std::uint32_t>(v.size())).is_ok()
                        : w.WriteU16(static_cast<std::uint16_t>(v.size())).is_ok()) &&
           (v.empty() || w.WriteBytes(v).is_ok());
}

void CopyField(std::uint8_t id, std::span<const std::uint8_t> v, KdbxMetadata& m,
               std::uint8_t& f) noexcept
{
    const auto put = [&](auto& dst, std::uint8_t bit)
    {
        if (v.size() == dst.size())
        {
            std::memcpy(dst.data(), v.data(), dst.size()), f |= bit;
        }
    };
    if (id == 2U && v.size() == 16U)
    {
        m.isChaCha20 = std::memcmp(v.data(), kChaChaUuid.data(), 16U) == 0;
        m.isAes256Cbc = std::memcmp(v.data(), kAesCbcUuid.data(), 16U) == 0;
    }
    else if (id == 3U && v.size() == 4U)
    {
        m.compressionFlags = foundation::read_little_endian_u32(v.data());
    }
    else if (id == 6U && v.size() == 8U)
    {
        m.transformRounds = foundation::read_little_endian_u64(v.data()), f |= 4U;
    }
    else if (id == 4U || id == 5U)
    {
        put(id == 4U ? m.masterSeed : m.transformSeed, id == 4U ? 1U : 2U);
    }
    else if (id == 7U)
    {
        put(m.chachaNonce, 8U), put(m.aesIv, 16U);
    }
    else if (id == 9U)
    {
        put(m.streamStartBytes, 32U), m.hasStreamStart = (f & 32U) != 0U;
    }
}

[[nodiscard]] Expected<KdbxImportReport> ImportKdbx3AesCbc(const KdbxMetadata& m,
                                                           std::span<const std::uint8_t> bytes,
                                                           std::span<const std::uint8_t> pass,
                                                           TotpVaultModel& dst,
                                                           std::uint64_t nowMs) noexcept
{
    const auto ct = (m.hasStreamStart && m.headerLengthBytes < bytes.size())
                        ? bytes.subspan(m.headerLengthBytes)
                        : std::span<const std::uint8_t>{};
    if (ct.empty() || ct.size() > (KdbxCodec::kMaxXmlBytes + 256U))
    {
        return Fail<KdbxImportReport>(ct.empty() ? StatusCode::MalformedPayload
                                                 : StatusCode::BufferTooSmall);
    }
    std::array<std::uint8_t, 32U> mk{};
    std::array<std::uint8_t, KdbxCodec::kMaxXmlBytes + 256U> dec{};
    std::array<std::uint8_t, KdbxCodec::kMaxXmlBytes> str{}, xml{};
    ScopedMemoryZeroizer g1{mk}, g2{dec}, g3{str}, g4{xml};
    auto st = kdbx_detail::DeriveAesMasterKey(m, pass, mk);
    st = st.is_ok() ? kdbx_detail::Aes256CbcDecrypt(mk, m.aesIv, ct, dec) : st;
    const auto pLen = st.is_ok() ? kdbx_detail::Pkcs7Unpad({dec.data(), ct.size()})
                                 : Fail<std::size_t>(st.code());
    if (!pLen.has_value() || pLen.value() < 32U ||
        !constant_time_equals({dec.data(), 32U}, m.streamStartBytes))
    {
        return !pLen.has_value() ? unexpected(pLen.error())
                                 : Fail<KdbxImportReport>(StatusCode::AuthenticationFailed);
    }
    const auto sLen = kdbx_detail::ReadHashedBlocks({dec.data() + 32U, pLen.value() - 32U}, str);
    const auto xLen =
        sLen.has_value() ? Decompress(m.compressionFlags, {str.data(), sLen.value()}, xml) : sLen;
    if (!xLen.has_value())
    {
        return unexpected(xLen.error());
    }
    KdbxImportReport rep{.sourceVersionMajor = m.versionMajor};
    kdbx_detail::ImportVaultXmlEntries({reinterpret_cast<const char*>(xml.data()), xLen.value()},
                                       dst, nowMs, rep);
    return rep;
}
} // namespace

Expected<KdbxMetadata> KdbxCodec::InspectHeader(std::span<const std::uint8_t> bytes) noexcept
{
    if (bytes.size() < kPreambleBytes)
    {
        return Fail<KdbxMetadata>(StatusCode::BufferTooSmall);
    }
    BinaryReader r{bytes};
    const auto s1 = r.ReadU32(), s2 = r.ReadU32();
    const auto minor = r.ReadU16(), major = r.ReadU16();
    const bool sigOk =
        s1.has_value() && s2.has_value() && s1.value() == kSignature1 && s2.value() == kSignature2;
    if (!sigOk || (major.value() != 3U && major.value() != 4U))
    {
        return Fail<KdbxMetadata>(sigOk ? StatusCode::SchemaVersionMismatch
                                        : StatusCode::MalformedPayload);
    }
    KdbxMetadata m{.versionMajor = major.value(), .versionMinor = minor.value()};
    std::uint8_t f = 0U, id = 1U;
    std::span<const std::uint8_t> val{};
    while (ReadTlvEntry(r, m.versionMajor >= 4U, id, val) && id != 0U)
    {
        CopyField(id, val, m, f);
    }
    m.headerLengthBytes = r.BytesRead();
    m.hasAesKdf = (f & 6U) == 6U;
    const bool okCc = m.isChaCha20 && (f & 9U) == 9U;
    const bool okAes = m.isAes256Cbc && (f & 17U) == 17U &&
                       (m.versionMajor >= 4U || (m.hasAesKdf && m.hasStreamStart));
    return (id == 0U && (okCc || okAes)) ? Expected<KdbxMetadata>{m}
                                         : Fail<KdbxMetadata>(StatusCode::MalformedPayload);
}

Expected<KdbxInnerHeader> KdbxCodec::ParseInnerHeader(std::span<const std::uint8_t> src) noexcept
{
    BinaryReader r{src};
    KdbxInnerHeader ih{};
    std::uint8_t id = 0U;
    std::span<const std::uint8_t> v{};
    while (ReadTlvEntry(r, true, id, v))
    {
        if (id == 0U)
        {
            return (ih.xmlOffset = r.BytesRead(), Expected<KdbxInnerHeader>{ih});
        }
        if (id == 1U && v.size() == 4U)
        {
            ih.innerStreamId = foundation::read_little_endian_u32(v.data());
        }
        else if (id == 2U && v.size() <= ih.innerStreamKey.size())
        {
            std::memcpy(ih.innerStreamKey.data(), v.data(), v.size()),
                ih.innerStreamKeyLen = v.size();
        }
        ih.binaryCount += (id == 3U) ? 1U : 0U;
    }
    return Fail<KdbxInnerHeader>(StatusCode::MalformedPayload);
}

Expected<std::size_t> KdbxCodec::ExportVault(const TotpVaultModel& vault,
                                             std::span<const std::uint8_t> pass,
                                             std::span<const std::uint8_t, kMasterSeedBytes> seed,
                                             std::span<const std::uint8_t, kChaChaNonceBytes> nonce,
                                             std::span<std::uint8_t> out, std::uint64_t nowMs,
                                             std::uint16_t ver,
                                             std::span<std::uint8_t> workspace) noexcept
{
    std::array<std::uint8_t, kMaxXmlBytes> local{};
    auto xml = workspace.empty() ? std::span<std::uint8_t>{local}
                                 : workspace.first(std::min(workspace.size(), kLiveXmlBytes));
    std::array<std::uint8_t, 32U> ck{}, hk{};
    ScopedMemoryZeroizer gXml{xml}, gCk{ck}, gHk{hk};
    std::size_t xmlLen = 0U;
    if (vault.State() != VaultState::Unlocked || pass.empty() || (ver != 3U && ver != 4U))
    {
        return Fail<std::size_t>(StatusCode::InvalidArgument);
    }
    if (const Status st = kdbx_detail::SerializeVaultXml(vault, nowMs, xml, xmlLen); !st.is_ok())
    {
        return unexpected(st);
    }
    BinaryWriter w{out};
    const std::array<std::uint8_t, 4U> cz{}, endM{0x0DU, 0x0AU, 0x0DU, 0x0AU};
    if (!(w.WriteU32(kSignature1).is_ok() && w.WriteU32(kSignature2).is_ok() &&
          w.WriteU16(0U).is_ok() && w.WriteU16(ver).is_ok() && WriteTlv(w, 2U, ver, kChaChaUuid) &&
          WriteTlv(w, 3U, ver, cz) && WriteTlv(w, 4U, ver, seed) && WriteTlv(w, 7U, ver, nonce) &&
          WriteTlv(w, 0U, ver, endM)))
    {
        return Fail<std::size_t>(StatusCode::BufferTooSmall);
    }
    const std::size_t hLen = w.BytesWritten();
    DeriveKeys(pass, seed, ck, hk);
    const auto hMac = HmacEngine::Compute(hk, {out.data(), hLen});
    if (!hMac.has_value() || !w.WriteBytes(Sha256Engine::Compute({out.data(), hLen})).is_ok() ||
        (ver >= 4U && !w.WriteBytes(hMac.value()).is_ok()) ||
        (w.BytesWritten() + xmlLen + 32U) > out.size())
    {
        return Fail<std::size_t>(StatusCode::BufferTooSmall);
    }
    const std::size_t bOff = w.BytesWritten();
    kdbx_detail::ApplyChaCha20(ck, nonce, {xml.data(), xmlLen}, out.subspan(bOff, xmlLen));
    const auto bMac = HmacEngine::Compute(hk, out.subspan(bOff, xmlLen));
    return bMac.has_value() ? (std::memcpy(out.data() + bOff + xmlLen, bMac.value().data(), 32U),
                               Expected<std::size_t>{bOff + xmlLen + 32U})
                            : unexpected(bMac.error());
}

Expected<KdbxImportReport> KdbxCodec::ImportVault(std::span<const std::uint8_t> bytes,
                                                  std::span<const std::uint8_t> pass,
                                                  TotpVaultModel& dst, std::uint64_t nowMs,
                                                  std::span<std::uint8_t> workspace) noexcept
{
    const auto mr = (dst.State() == VaultState::Unlocked && !pass.empty())
                        ? InspectHeader(bytes)
                        : Fail<KdbxMetadata>(StatusCode::InvalidArgument);
    if (!mr.has_value())
    {
        return unexpected(mr.error());
    }
    const KdbxMetadata& m = mr.value();
    if (m.isAes256Cbc && m.versionMajor == kVersionKdbx3)
    {
        return ImportKdbx3AesCbc(m, bytes, pass, dst, nowMs);
    }
    if (!m.isChaCha20)
    {
        return Fail<KdbxImportReport>(StatusCode::NotSupported);
    }
    std::array<std::uint8_t, 32U> ck{}, hk{};
    ScopedMemoryZeroizer gCk{ck}, gHk{hk};
    DeriveKeys(pass, m.masterSeed, ck, hk);
    std::size_t off = m.headerLengthBytes;
    const auto hdr = bytes.subspan(0U, off);
    const std::size_t macOff = off + ((m.versionMajor >= 4U) ? 64U : 32U);
    if (macOff + 32U > bytes.size() ||
        !constant_time_equals(Sha256Engine::Compute(hdr), bytes.subspan(off, 32U)) ||
        (m.versionMajor >= 4U &&
         !HmacEngine::VerifyConstantTime(hk, hdr, bytes.subspan(off + 32U, 32U))))
    {
        return Fail<KdbxImportReport>(macOff + 32U > bytes.size()
                                          ? StatusCode::MalformedPayload
                                          : StatusCode::AuthenticationFailed);
    }
    const std::size_t ctLen = bytes.size() - macOff - 32U;
    std::array<std::uint8_t, 2U * kMaxXmlBytes> local{};
    if (workspace.empty())
        workspace = local;
    const auto cap = std::min(kLiveXmlBytes, workspace.size() / 2U);
    if (ctLen > cap || !HmacEngine::VerifyConstantTime(hk, bytes.subspan(macOff, ctLen),
                                                       bytes.subspan(macOff + ctLen, 32U)))
    {
        return Fail<KdbxImportReport>(StatusCode::AuthenticationFailed);
    }
    auto dec = workspace.first(cap), xml = workspace.subspan(cap, cap);
    ScopedMemoryZeroizer gDec{dec}, gXml{xml};
    kdbx_detail::ApplyChaCha20(ck, m.chachaNonce, bytes.subspan(macOff, ctLen),
                               {dec.data(), ctLen});
    const auto xLen = Decompress(m.compressionFlags, {dec.data(), ctLen}, xml);
    const auto ih = (!xLen.has_value())
                        ? Fail<KdbxInnerHeader>(xLen.error().code())
                        : ((m.versionMajor >= 4U && xLen.value() > 0U && xml[0] != '<')
                               ? ParseInnerHeader({xml.data(), xLen.value()})
                               : Expected<KdbxInnerHeader>{KdbxInnerHeader{}});
    if (!ih.has_value())
    {
        return unexpected(ih.error());
    }
    KdbxImportReport rep{.sourceVersionMajor = m.versionMajor};
    const std::size_t xOff = ih.value().xmlOffset;
    kdbx_detail::ImportVaultXmlEntries(
        {reinterpret_cast<const char*>(xml.data() + xOff), xLen.value() - xOff}, dst, nowMs, rep);
    return rep;
}
} // namespace gbx::apps::security_vault
