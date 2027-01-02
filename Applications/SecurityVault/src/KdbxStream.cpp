// Layer: Applications | KDBX stream transform
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include <array>

namespace gbx::apps::security_vault::kdbx_detail
{
namespace
{
[[nodiscard]] constexpr std::uint32_t RotL32(std::uint32_t v, std::uint32_t n) noexcept
{
    return (v << n) | (v >> (32U - n));
}

void QuarterRound(std::uint32_t& a, std::uint32_t& b, std::uint32_t& c, std::uint32_t& d) noexcept
{
    a += b;
    d = RotL32(d ^ a, 16U);
    c += d;
    b = RotL32(b ^ c, 12U);
    a += b;
    d = RotL32(d ^ a, 8U);
    c += d;
    b = RotL32(b ^ c, 7U);
}

} // namespace
void ApplyChaCha20(std::span<const std::uint8_t, 32U> key, std::span<const std::uint8_t, 12U> nonce,
                   std::span<const std::uint8_t> in, std::span<std::uint8_t> out) noexcept
{
    std::array<std::uint32_t, 16U> state{};
    std::array<std::uint32_t, 16U> work{};
    std::array<std::uint8_t, 64U> stream{};
    api::security::ScopedMemoryZeroizer stateGuard{
        std::span<std::uint8_t>{reinterpret_cast<std::uint8_t*>(state.data()), sizeof(state)}};
    api::security::ScopedMemoryZeroizer workGuard{
        std::span<std::uint8_t>{reinterpret_cast<std::uint8_t*>(work.data()), sizeof(work)}};
    api::security::ScopedMemoryZeroizer guard{std::span<std::uint8_t>{stream}};
    state[0] = 0x61707865U;
    state[1] = 0x3320646EU;
    state[2] = 0x79622D32U;
    state[3] = 0x6B206574U;
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        state[4U + i] = foundation::read_little_endian_u32(key.data() + (i * 4U));
    }
    for (std::size_t i = 0U; i < 3U; ++i)
    {
        state[13U + i] = foundation::read_little_endian_u32(nonce.data() + (i * 4U));
    }
    for (std::size_t off = 0U; off < in.size(); off += 64U)
    {
        work = state;
        for (int r = 0; r < 10; ++r)
        {
            QuarterRound(work[0], work[4], work[8], work[12]);
            QuarterRound(work[1], work[5], work[9], work[13]);
            QuarterRound(work[2], work[6], work[10], work[14]);
            QuarterRound(work[3], work[7], work[11], work[15]);
            QuarterRound(work[0], work[5], work[10], work[15]);
            QuarterRound(work[1], work[6], work[11], work[12]);
            QuarterRound(work[2], work[7], work[8], work[13]);
            QuarterRound(work[3], work[4], work[9], work[14]);
        }
        for (std::size_t i = 0U; i < 16U; ++i)
        {
            foundation::write_little_endian_u32(stream.data() + (i * 4U), work[i] + state[i]);
        }
        const std::size_t chunk = (in.size() - off < 64U) ? (in.size() - off) : 64U;
        for (std::size_t i = 0U; i < chunk; ++i)
        {
            out[off + i] = static_cast<std::uint8_t>(in[off + i] ^ stream[i]);
        }
        ++state[12];
    }
}

} // namespace gbx::apps::security_vault::kdbx_detail
