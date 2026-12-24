#pragma once

#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

class FlashStorage final : public IBootFlashStorage
{
public:
    explicit FlashStorage(bool useCacheSuspend = false) noexcept
        : m_useCacheSuspend(useCacheSuspend)
    {
    }

    void Init() noexcept;

    [[nodiscard]] u32 TotalBytes() const noexcept override;
    [[nodiscard]] u32 SectorBytes() const noexcept override;
    [[nodiscard]] foundation::Status Read(u32 offset, u8* dst, usize len) noexcept override;
    [[nodiscard]] foundation::Status EraseSector(u32 offset) noexcept override;
    [[nodiscard]] foundation::Status Write(u32 offset, const u8* src, usize len) noexcept override;

private:
    bool m_useCacheSuspend{false};
    bool m_initialized{false};
};

} // namespace gbx::bootloader::esp32s3
