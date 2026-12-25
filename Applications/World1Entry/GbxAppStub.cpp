#include <cstdint>

extern "C" std::int32_t gbx_app_main(std::uint32_t abiVersion) noexcept
{
    if (abiVersion >= 1U)
    {
        return 0;
    }

    return -1;
}
