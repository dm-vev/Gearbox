// Layer: Applications | Bounded vault entry editor and KDBX interchange
#include "DesktopShellVault.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views::vault_ui
{
namespace
{
Text Decimal(std::uint32_t value, std::span<char> out) noexcept
{
    return foundation::BufferWriter{out}.write_u64(value).view();
}

bool ReadInput(Bundle& vb, CredentialRecord& r) noexcept
{
    const auto& fields = vb.draft.fields;
    const auto seed = fields[3].View();
    if (!seed.empty())
    {
        api::security::secure_zero_bytes(r.totpSecret);
        const auto n = TotpVaultModel::DecodeBase32(seed, r.totpSecret);
        if (seed != "-" && (!n || *n == 0U))
            return false;
        r.totpSecretLen = seed == "-" ? 0U : *n;
    }
    const auto period = fields[4].View();
    std::uint32_t seconds = 0;
    for (const auto c : period)
    {
        if (c < '0' || c > '9')
            return false;
        const auto digit = static_cast<std::uint32_t>(c - '0');
        if (seconds > (UINT32_MAX - digit) / 10U)
            return false;
        seconds = seconds * 10U + digit;
    }
    r.totpPeriodSeconds = seconds;
    r.totpDigits = fields[5].View() == "8" ? 8U : 6U;
    return seconds && (fields[5].View() == "6" || fields[5].View() == "8") &&
           !fields[0].View().empty() && (fields[2].length || r.totpSecretLen);
}

void SaveEntry(DesktopShell& sh, Bundle& vb, std::uint64_t now) noexcept
{
    CredentialRecord rec{};
    const bool edit = vb.draft.editing;
    const auto slot = vb.Slot(sh);
    if (edit && !vb.vault.PeekEntry(slot, rec).is_ok())
        return vb.Block("Read failed");
    const auto& f = vb.draft.fields;
    if (!ReadInput(vb, rec))
    {
        vb.message = "Check title, secret and TOTP";
        vb.draft.field = 0;
        return;
    }
    const CredentialInput input{f[0].View(),           f[1].View(),
                                f[2].View(),           {rec.totpSecret.data(), rec.totpSecretLen},
                                rec.totpPeriodSeconds, rec.totpDigits};
    const bool ok = edit ? vb.vault.UpdateEntry(slot, input, now).is_ok()
                         : vb.vault.AddEntry(input, now).has_value();
    if (!ok)
    {
        vb.message = "Entry rejected or vault full";
        return;
    }
    Commit(sh, vb);
}

void Export(Bundle& vb, const VaultFileHooks& hooks, std::uint64_t now) noexcept
{
    auto current = hooks.readFile(hooks.userContext, VaultStore::kExchange, vb.file);
    if (current)
    {
        if (*current > vb.file.size())
            return vb.Show(Mode::List, "File too large");
        const auto digest = api::security::Sha256Engine::Compute({vb.file.data(), *current});
        if (vb.mode != Mode::Replace)
        {
            vb.mode = Mode::Replace;
            vb.oldSize = *current;
            vb.oldDigest = digest;
            return;
        }
        if (vb.oldSize != *current || digest != vb.oldDigest)
            return vb.Show(Mode::List, "File changed. Export canceled");
    }
    else if (current.error().code() != foundation::StatusCode::NotFound || vb.mode == Mode::Replace)
        return vb.Show(Mode::List, "Cannot verify KDBX path");
    std::array<std::uint8_t, 32> seed{};
    std::array<std::uint8_t, 12> nonce{};
    if (!FillRandom(seed) || !FillRandom(nonce))
        return vb.Show(Mode::List, "Randomness unavailable");
    const auto n = KdbxCodec::ExportVault(vb.vault, Bytes(vb.draft.input.View()), seed, nonce,
                                          vb.file, now, KdbxCodec::kVersionKdbx4, vb.scratch);
    const bool saved =
        n &&
        hooks.writeFile(hooks.userContext, VaultStore::kExchange, {vb.file.data(), *n}).is_ok();
    vb.Show(Mode::List, saved ? "KDBX exported" : "Export failed");
}
} // namespace

void HandleExchange(DesktopShell& sh, Bundle& vb, const ShellInputEvent& ev,
                    std::uint64_t now) noexcept
{
    auto& input = vb.draft.input;
    if (vb.mode != Mode::Replace &&
        EditLineInput(input.data.data(), input.data.size(), input.length, ev))
        return;
    if ((ev.key != Key::Enter && ev.key != Key::Menu) || !input.length)
        return;
    const auto* ctx = sh.LiveContext();
    if (!ctx || !ctx->vaultHooks)
        return vb.Show(Mode::List, "Storage unavailable");
    const auto& hooks = *ctx->vaultHooks;
    if (vb.mode != Mode::Import)
        return Export(vb, hooks, now);
    const auto n = hooks.readFile(hooks.userContext, VaultStore::kExchange, vb.file);
    if (!n || *n > vb.file.size())
        return vb.Show(Mode::List, "Cannot read KDBX");
    const auto report = KdbxCodec::ImportVault({vb.file.data(), *n}, Bytes(input.View()), vb.vault,
                                               now, vb.scratch);
    if (!report || report->entriesImported == 0 || report->entriesSkipped)
    {
        if (!vb.store.Restore(vb.vault))
            return vb.Block("Import failed. Reopen");
        Lock(sh, vb);
        vb.message = "Import rejected. No changes";
        return;
    }
    Commit(sh, vb);
}

void StartEditor(DesktopShell& sh, Bundle& vb, bool editing) noexcept
{
    CredentialRecord rec{};
    if (editing && !vb.vault.PeekEntry(vb.Slot(sh), rec).is_ok())
        return;
    vb.Show(Mode::Editor);
    vb.draft.editing = editing;
    auto& f = vb.draft.fields;
    f[0].Set(rec.label.view());
    f[1].Set(rec.username.view());
    f[2].Set(rec.secret.view());
    std::array<char, 16> number{};
    f[4].Set(Decimal(rec.totpPeriodSeconds, number));
    f[5].Set(Decimal(rec.totpDigits, number));
}

void HandleEditor(DesktopShell& sh, Bundle& vb, const ShellInputEvent& ev,
                  std::uint64_t now) noexcept
{
    auto& i = vb.draft.field;
    auto& f = vb.draft.fields[i];
    constexpr std::array<std::size_t, 6> limits{24, 24, 32, 64, 10, 1};
    if (EditLineInput(f.data.data(), limits[i] + 1, f.length, ev))
    {
        vb.message = {};
        return;
    }
    if (ev.key == Key::Char)
    {
        vb.message = "Field full";
        return;
    }
    if (ev.key == Key::Up && i)
        --i;
    if (ev.key == Key::Tab || ev.key == Key::Down)
        i = (i + 1) % limits.size();
    if (ev.key != Key::Enter && ev.key != Key::Menu)
        return;
    if (i + 1U < limits.size())
    {
        ++i;
        return;
    }
    SaveEntry(sh, vb, now);
}

Text Code(const DesktopShell& sh, const CredentialRecord& rec, std::span<char, 9> out) noexcept
{
    const auto epoch = sh.LiveContext() ? sh.LiveClock().utcEpochSeconds
                                        : 1700000000ULL + sh.LastNowMs() / 1000ULL;
    if (!rec.hasTotp ||
        (sh.LiveContext() &&
         (!sh.LiveClock().synced ||
          epoch < static_cast<std::uint64_t>(TotpVaultPersistence::kMinPlausibleUnixSeconds))))
        return {};
    const auto code = TotpVaultPersistence::GenerateTotp(
        {rec.totpSecret.data(), rec.totpSecretLen}, epoch,
        sh.LiveContext() ? TotpHashAlgorithm::Sha1 : TotpHashAlgorithm::Sha256,
        rec.totpPeriodSeconds, rec.totpDigits);
    if (!code)
        return {};
    auto value = *code;
    for (std::size_t i = rec.totpDigits; i > 0; --i)
    {
        out[i - 1U] = static_cast<char>('0' + value % 10U);
        value /= 10U;
    }
    return {out.data(), rec.totpDigits};
}

void Copy(DesktopShell& sh, Bundle& vb, bool totp, std::uint64_t now) noexcept
{
    CredentialRecord rec{};
    if (!vb.vault.PeekEntry(vb.Slot(sh), rec).is_ok())
        return;
    std::array<char, 9> buf{};
    const auto value = totp ? Code(sh, rec, buf) : rec.secret.view();
    vb.message = sh.CopySensitive(value, now) ? "Copied with auto-clear" : "Nothing to copy";
    api::security::secure_zero_memory(buf.data(), buf.size());
}
} // namespace gbx::apps::desktop_shell::views::vault_ui
