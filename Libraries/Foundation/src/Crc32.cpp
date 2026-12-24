#include "gbx/Foundation/Crc32.hpp"

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::foundation
{

std::uint32_t Crc32::Update(std::uint32_t state, std::span<const std::uint8_t> data) noexcept
{
    if (data.empty())
    {
        return state;
    }
    return ~crc32_ieee(data.data(), data.size(), state);
}

std::uint32_t Crc32::Compute(std::span<const std::uint8_t> data) noexcept
{
    return Finalize(Update(kInitialSeed, data));
}

} // namespace gbx::foundation
