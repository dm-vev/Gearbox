#include "gbx/Bootloader/BootCrypto.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::bootloader
{

namespace
{

inline constexpr std::array<u32, 64> kRoundConstants{{
    0x428A2F98, 0x71374491, 0xB5C0FBCF, 0xE9B5DBA5, 0x3956C25B, 0x59F111F1, 0x923F82A4, 0xAB1C5ED5,
    0xD807AA98, 0x12835B01, 0x243185BE, 0x550C7DC3, 0x72BE5D74, 0x80DEB1FE, 0x9BDC06A7, 0xC19BF174,
    0xE49B69C1, 0xEFBE4786, 0x0FC19DC6, 0x240CA1CC, 0x2DE92C6F, 0x4A7484AA, 0x5CB0A9DC, 0x76F988DA,
    0x983E5152, 0xA831C66D, 0xB00327C8, 0xBF597FC7, 0xC6E00BF3, 0xD5A79147, 0x06CA6351, 0x14292967,
    0x27B70A85, 0x2E1B2138, 0x4D2C6DFC, 0x53380D13, 0x650A7354, 0x766A0ABB, 0x81C2C92E, 0x92722C85,
    0xA2BFE8A1, 0xA81A664B, 0xC24B8B70, 0xC76C51A3, 0xD192E819, 0xD6990624, 0xF40E3585, 0x106AA070,
    0x19A4C116, 0x1E376C08, 0x2748774C, 0x34B0BCB5, 0x391C0CB3, 0x4ED8AA4A, 0x5B9CCA4F, 0x682E6FF3,
    0x748F82EE, 0x78A5636F, 0x84C87814, 0x8CC70208, 0x90BEFFFA, 0xA4506CEB, 0xBEF9A3F7, 0xC67178F2,
}};

constexpr u32 RotateRight(u32 value, u32 bits) noexcept
{
    return (value >> bits) | (value << (32 - bits));
}

constexpr char HexDigit(u8 nibble, bool upper) noexcept
{
    if (nibble < 10)
    {
        return static_cast<char>('0' + nibble);
    }

    return static_cast<char>((upper ? 'A' : 'a') + (nibble - 10));
}

bool IsZeroKey(const std::array<u8, kEd25519PublicKeyBytes>& key) noexcept
{
    u8 combined = 0;
    for (u8 byte : key)
    {
        combined |= byte;
    }

    return combined == 0;
}

} // namespace

Sha256::Sha256() noexcept
{
    Reset();
}

void Sha256::Reset() noexcept
{
    m_state[0] = 0x6A09E667;
    m_state[1] = 0xBB67AE85;
    m_state[2] = 0x3C6EF372;
    m_state[3] = 0xA54FF53A;
    m_state[4] = 0x510E527F;
    m_state[5] = 0x9B05688C;
    m_state[6] = 0x1F83D9AB;
    m_state[7] = 0x5BE0CD19;

    m_bitCount = 0;
    m_bufferLen = 0;
    m_buffer.fill(0);
}

void Sha256::TransformBlock(const u8 block[kSha256BlockBytes]) noexcept
{
    std::array<u32, 64> schedule{};

    for (usize i = 0; i < 16; ++i)
    {
        schedule[i] = foundation::read_big_endian_u32(block + (i * 4));
    }

    for (usize i = 16; i < 64; ++i)
    {
        const u32 s0 = RotateRight(schedule[i - 15], 7) ^ RotateRight(schedule[i - 15], 18) ^
                       (schedule[i - 15] >> 3);
        const u32 s1 = RotateRight(schedule[i - 2], 17) ^ RotateRight(schedule[i - 2], 19) ^
                       (schedule[i - 2] >> 10);
        schedule[i] = schedule[i - 16] + s0 + schedule[i - 7] + s1;
    }

    u32 a = m_state[0];
    u32 b = m_state[1];
    u32 c = m_state[2];
    u32 d = m_state[3];
    u32 e = m_state[4];
    u32 f = m_state[5];
    u32 g = m_state[6];
    u32 h = m_state[7];

    for (usize i = 0; i < 64; ++i)
    {
        const u32 bigS1 = RotateRight(e, 6) ^ RotateRight(e, 11) ^ RotateRight(e, 25);
        const u32 ch = (e & f) ^ ((~e) & g);
        const u32 temp1 = h + bigS1 + ch + kRoundConstants[i] + schedule[i];
        const u32 bigS0 = RotateRight(a, 2) ^ RotateRight(a, 13) ^ RotateRight(a, 22);
        const u32 maj = (a & b) ^ (a & c) ^ (b & c);
        const u32 temp2 = bigS0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    m_state[0] += a;
    m_state[1] += b;
    m_state[2] += c;
    m_state[3] += d;
    m_state[4] += e;
    m_state[5] += f;
    m_state[6] += g;
    m_state[7] += h;
}

void Sha256::Update(const u8* data, usize len) noexcept
{
    if (!data || len == 0)
    {
        return;
    }

    m_bitCount += static_cast<u64>(len) * 8;

    usize offset = 0;
    if (m_bufferLen > 0)
    {
        const usize needed = kSha256BlockBytes - m_bufferLen;
        const usize take = (len < needed) ? len : needed;

        std::memcpy(m_buffer.data() + m_bufferLen, data, take);
        m_bufferLen += take;
        offset += take;

        if (m_bufferLen == kSha256BlockBytes)
        {
            TransformBlock(m_buffer.data());
            m_bufferLen = 0;
        }
    }

    while (offset + kSha256BlockBytes <= len)
    {
        TransformBlock(data + offset);
        offset += kSha256BlockBytes;
    }

    const usize remaining = len - offset;
    if (remaining > 0)
    {
        std::memcpy(m_buffer.data(), data + offset, remaining);
        m_bufferLen = remaining;
    }
}

void Sha256::Finalize(u8 outDigest[kSha256DigestBytes]) noexcept
{
    m_buffer[m_bufferLen++] = 0x80;

    if (m_bufferLen > 56)
    {
        std::memset(m_buffer.data() + m_bufferLen, 0, kSha256BlockBytes - m_bufferLen);
        TransformBlock(m_buffer.data());
        m_bufferLen = 0;
    }

    std::memset(m_buffer.data() + m_bufferLen, 0, 56 - m_bufferLen);
    foundation::write_big_endian_u64(m_buffer.data() + 56, m_bitCount);
    TransformBlock(m_buffer.data());

    for (usize i = 0; i < 8; ++i)
    {
        foundation::write_big_endian_u32(outDigest + (i * 4), m_state[i]);
    }
}

void Sha256::Finalize(Sha256Digest& outDigest) noexcept
{
    Finalize(outDigest.data());
}

void Sha256::Compute(const u8* data, usize len, Sha256Digest& outDigest) noexcept
{
    Sha256 hasher;
    hasher.Update(data, len);
    hasher.Finalize(outDigest);
}

u32 BootImageSignatureEnvelope::ComputeCrc32() const noexcept
{
    std::array<u8, kBootSignatureEnvelopeBytes - 4> raw{};

    foundation::write_little_endian_u32(raw.data() + 0, magic);
    foundation::write_little_endian_u16(raw.data() + 4, version);
    foundation::write_little_endian_u16(raw.data() + 6, key_id);
    foundation::write_little_endian_u32(raw.data() + 8, payload_size_bytes);
    foundation::write_little_endian_u32(raw.data() + 12, reserved0);
    std::memcpy(raw.data() + 16, payload_sha256.data(), kSha256DigestBytes);
    std::memcpy(raw.data() + 48, ed25519_signature.data(), kEd25519SignatureBytes);

    return foundation::crc32_ieee(raw.data(), raw.size());
}

void BootImageSignatureEnvelope::UpdateCrc32() noexcept
{
    envelope_crc32 = ComputeCrc32();
}

bool BootImageSignatureEnvelope::VerifyCrc32() const noexcept
{
    return magic == kBootSignatureMagic && version == kBootSignatureVersion &&
           envelope_crc32 == ComputeCrc32();
}

bool SerializeSignatureEnvelope(const BootImageSignatureEnvelope& env,
                                std::array<u8, kBootSignatureEnvelopeBytes>& out) noexcept
{
    foundation::write_little_endian_u32(out.data() + 0, env.magic);
    foundation::write_little_endian_u16(out.data() + 4, env.version);
    foundation::write_little_endian_u16(out.data() + 6, env.key_id);
    foundation::write_little_endian_u32(out.data() + 8, env.payload_size_bytes);
    foundation::write_little_endian_u32(out.data() + 12, env.reserved0);
    std::memcpy(out.data() + 16, env.payload_sha256.data(), kSha256DigestBytes);
    std::memcpy(out.data() + 48, env.ed25519_signature.data(), kEd25519SignatureBytes);
    foundation::write_little_endian_u32(out.data() + 112, env.envelope_crc32);
    return true;
}

bool ParseSignatureEnvelopeTrailer(const u8* image, usize totalLen,
                                   BootImageSignatureEnvelope& out) noexcept
{
    if (!image || totalLen < kBootSignatureEnvelopeBytes)
    {
        return false;
    }

    const u8* raw = image + (totalLen - kBootSignatureEnvelopeBytes);
    BootImageSignatureEnvelope env{};

    env.magic = foundation::read_little_endian_u32(raw + 0);
    if (env.magic != kBootSignatureMagic)
    {
        return false;
    }

    env.version = foundation::read_little_endian_u16(raw + 4);
    env.key_id = foundation::read_little_endian_u16(raw + 6);
    env.payload_size_bytes = foundation::read_little_endian_u32(raw + 8);
    env.reserved0 = foundation::read_little_endian_u32(raw + 12);
    std::memcpy(env.payload_sha256.data(), raw + 16, kSha256DigestBytes);
    std::memcpy(env.ed25519_signature.data(), raw + 48, kEd25519SignatureBytes);
    env.envelope_crc32 = foundation::read_little_endian_u32(raw + 112);

    out = env;
    return true;
}

bool DigestEquals(const Sha256Digest& a, const Sha256Digest& b) noexcept
{
    u8 diff = 0;
    for (usize i = 0; i < kSha256DigestBytes; ++i)
    {
        diff |= static_cast<u8>(a[i] ^ b[i]);
    }

    return diff == 0;
}

bool VerifyPayloadDigest(const u8* payload, usize payloadLen, const Sha256Digest& expected,
                         Sha256Digest* outActual) noexcept
{
    Sha256Digest actual{};
    Sha256::Compute(payload, payloadLen, actual);

    if (outActual)
    {
        *outActual = actual;
    }

    return DigestEquals(actual, expected);
}

SignatureCheckResult VerifySignaturePolicy(const u8* imageWithTrailer, usize totalLen,
                                           const BootControlBlock& bcb, Ed25519VerifyFn verifier,
                                           usize* outPayloadLen, Sha256Digest* outSha256) noexcept
{
    BootImageSignatureEnvelope env{};
    if (!ParseSignatureEnvelopeTrailer(imageWithTrailer, totalLen, env))
    {
        return SignatureCheckResult::EnvelopeMissing;
    }

    if (!env.VerifyCrc32())
    {
        return SignatureCheckResult::EnvelopeCorrupt;
    }

    const usize payloadLen = totalLen - kBootSignatureEnvelopeBytes;
    if (env.payload_size_bytes != payloadLen)
    {
        return SignatureCheckResult::EnvelopeCorrupt;
    }

    Sha256Digest actualSha{};
    if (!VerifyPayloadDigest(imageWithTrailer, payloadLen, env.payload_sha256, &actualSha))
    {
        return SignatureCheckResult::DigestMismatch;
    }

    if (outPayloadLen)
    {
        *outPayloadLen = payloadLen;
    }

    if (outSha256)
    {
        *outSha256 = actualSha;
    }

    if (bcb.owner_key_present == 0 || IsZeroKey(bcb.ed25519_owner_pubkey))
    {
        return SignatureCheckResult::OwnerKeyMissing;
    }

    if (!verifier)
    {
        return SignatureCheckResult::VerifierUnavailable;
    }

    const bool valid = verifier(bcb.ed25519_owner_pubkey.data(), actualSha.data(), actualSha.size(),
                                env.ed25519_signature.data());
    return valid ? SignatureCheckResult::Verified : SignatureCheckResult::SignatureInvalid;
}

usize FormatHexBytes(const u8* src, usize len, char* dst, usize dstCap, bool upper) noexcept
{
    if (!dst || dstCap == 0)
    {
        return 0;
    }
    if (!src && len > 0)
    {
        dst[0] = '\0';
        return 0;
    }

    usize pos = 0;
    for (usize i = 0; i < len && (pos + 2) < dstCap; ++i)
    {
        dst[pos++] = HexDigit(static_cast<u8>((src[i] >> 4) & 0x0F), upper);
        dst[pos++] = HexDigit(static_cast<u8>(src[i] & 0x0F), upper);
    }

    dst[pos] = '\0';
    return pos;
}

usize FormatHexU32(u32 value, char* dst, usize dstCap, bool upper) noexcept
{
    if (!dst || dstCap < 9)
    {
        if (dst && dstCap > 0)
        {
            dst[0] = '\0';
        }
        return 0;
    }

    for (usize i = 0; i < 8; ++i)
    {
        const u32 shift = static_cast<u32>((7 - i) * 4);
        dst[i] = HexDigit(static_cast<u8>((value >> shift) & 0x0F), upper);
    }

    dst[8] = '\0';
    return 8;
}

} // namespace gbx::bootloader
