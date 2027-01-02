// Layer: Applications | DesktopShell persisted security settings
#pragma once
#include <array>
#include <cstdint>
#include <string_view>

namespace gbx::apps::desktop_shell
{
struct SecurityPolicy
{
    std::uint8_t lockMinutes{1};
    std::uint8_t clipboardSeconds{30};
    std::uint8_t wipeFailures{0};

    [[nodiscard]] bool Valid() const noexcept
    {
        return (lockMinutes == 1 || lockMinutes == 2 || lockMinutes == 5) &&
               (clipboardSeconds == 15 || clipboardSeconds == 30 || clipboardSeconds == 60) &&
               (wipeFailures == 0 || wipeFailures == 5 || wipeFailures == 10);
    }
    [[nodiscard]] std::uint64_t LockMs() const noexcept { return lockMinutes * 60000ULL; }
};

struct DevicePins
{
    std::array<std::uint8_t, 16> salt{};
    std::array<std::uint8_t, 32> unlock{}, panic{};
    bool configured{}, panicEnabled{};
    [[nodiscard]] bool Enroll(std::string_view pin, std::string_view panicPin) noexcept;
    [[nodiscard]] bool Verify(std::string_view pin, bool& panicMatch) const noexcept;
};

struct VaultAttempts
{
    std::uint64_t untilMs{};
    std::uint8_t failures{};
};
} // namespace gbx::apps::desktop_shell
