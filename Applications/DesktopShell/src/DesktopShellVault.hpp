// Layer: Applications | Private Security Vault view state in the active PSRAM slot
#pragma once
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/SecurityVault/KdbxCodec.hpp"
#include "gbx/Applications/SecurityVault/VaultEntropy.hpp"
#include "gbx/Applications/SecurityVault/VaultStore.hpp"
#include <algorithm>

namespace gbx::apps::desktop_shell::views::vault_ui
{
using namespace security_vault;
using Text = std::string_view;
using Key = ShellKey;
enum class Mode : std::uint8_t
{
    Setup,
    Confirm,
    Unlock,
    Current,
    NewPin,
    Repeat,
    Blocked,
    List,
    Editor,
    Delete,
    Import,
    Export,
    Replace,
    EnableWipe
};

inline std::span<const std::uint8_t> Bytes(Text text) noexcept
{
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

struct Field
{
    std::array<char, 65> data{};
    std::size_t length{};
    Text View() const noexcept { return {data.data(), length}; }
    void Set(Text value) noexcept
    {
        length = value.size();
        std::copy_n(value.data(), length, data.data());
        data[length] = 0;
    }
    void Reset() noexcept { api::security::secure_zero_memory(this, sizeof(*this)); }
};

struct Draft
{
    Field input{}, first{};
    std::array<Field, 6> fields{};
    std::size_t field{};
    bool editing{};
    void Reset() noexcept { api::security::secure_zero_memory(this, sizeof(*this)); }
};

struct Bundle
{
    TotpVaultModel vault{}, next{};
    VaultStore store{};
    Draft draft{};
    Mode mode{Mode::Blocked};
    Text message{};
    std::array<std::size_t, TotpVaultModel::kMaxEntries> slots{};
    std::size_t count{};
    std::array<std::uint8_t, KdbxCodec::kLiveXmlBytes + 512U> file{};
    std::array<std::uint8_t, 2U * KdbxCodec::kLiveXmlBytes> scratch{};
    std::size_t oldSize{};
    std::array<std::uint8_t, 32> oldDigest{};
    ~Bundle() noexcept { draft.Reset(); }
    // Zero identifies ordinary rows. Ignore taps left over from another form.
    std::int32_t FormActionId() const noexcept { return static_cast<std::int32_t>(mode) + 1; }
    void Show(Mode target, Text status = {}) noexcept
    {
        draft.Reset();
        mode = target;
        message = status;
    }
    std::size_t Slot(const DesktopShell& sh) const noexcept
    {
        return count ? slots[std::min(sh.ActiveCursor(), count - 1U)] : TotpVaultModel::kMaxEntries;
    }
    void Block(Text reason) noexcept
    {
        vault.PanicScrub();
        next.PanicScrub();
        Show(Mode::Blocked, reason);
    }
};
static_assert(sizeof(Bundle) <= DesktopShell::kActiveAppStorageBytes);
inline constexpr std::array<Text, 6> kFields{
    "Title", "Username", "Password", "Base32 TOTP seed", "Period (seconds)", "Digits (6 or 8)"};

void Refresh(DesktopShell& sh, Bundle& vb, Text status = {}) noexcept;
void Commit(DesktopShell& sh, Bundle& vb) noexcept;
void HandleEditor(DesktopShell& sh, Bundle& vb, const ShellInputEvent& ev,
                  std::uint64_t now) noexcept;
void StartEditor(DesktopShell& sh, Bundle& vb, bool editing) noexcept;
void HandleAuth(DesktopShell& sh, Bundle& vb, const ShellInputEvent& ev,
                std::uint64_t now) noexcept;
void HandleExchange(DesktopShell& sh, Bundle& vb, const ShellInputEvent& ev,
                    std::uint64_t now) noexcept;
void Lock(DesktopShell& sh, Bundle& vb) noexcept;
void Copy(DesktopShell& sh, Bundle& vb, bool totp, std::uint64_t now) noexcept;
Text Code(const DesktopShell& sh, const CredentialRecord& rec, std::span<char, 9> out) noexcept;
} // namespace gbx::apps::desktop_shell::views::vault_ui
