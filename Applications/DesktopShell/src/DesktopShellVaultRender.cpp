// Layer: Applications | Security Vault presentation
#include "DesktopShellSettings.hpp"
#include "DesktopShellVault.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
using namespace vault_ui;
namespace
{
using namespace api::user_interface::tree;

Text Prompt(Mode mode) noexcept
{
    switch (mode)
    {
    case Mode::Setup:
        return "Create master PIN";
    case Mode::Confirm:
    case Mode::Repeat:
        return "Confirm master PIN";
    case Mode::NewPin:
        return "New master PIN";
    case Mode::Current:
        return "Current master PIN";
    case Mode::Import:
        return "Import KDBX";
    case Mode::Export:
        return "Export KDBX";
    default:
        return "Unlock vault";
    }
}

void FormActions(const Bundle& vb, UiBuilder& b, NodeId body, Text confirm) noexcept
{
    const auto row = b.AddNode(body, UiNodeKind::InfoRow, 24, UiSizeMode::Fixed);
    if (row == kInvalidNode)
        return;
    b.Tree().Node(row).i0 = vb.FormActionId();
    b.SetTexts(row, confirm, "Back cancels");
}

void Form(const DesktopShell& sh, const Bundle& vb, UiBuilder& b, NodeId body) noexcept
{
    const auto mode = vb.mode;
    if (mode == Mode::Blocked)
    {
        AddInfoRow(b, body, "Vault locked", "Back to exit");
        return AddInfoRow(b, body, "", vb.message);
    }
    if (mode == Mode::Delete || mode == Mode::Replace || mode == Mode::EnableWipe)
    {
        const auto title = mode == Mode::Delete ? "Delete entry?"
                                                : (mode == Mode::Replace ? "Overwrite vault.kdbx?"
                                                                         : "Enable vault wipe?");
        AddInfoRow(b, body, title, "");
        if (mode == Mode::EnableWipe)
            AddInfoRow(b, body, "5 wrong master PINs", "Erase SD vault");
        if (mode == Mode::Delete)
        {
            CredentialRecord rec{};
            if (vb.vault.PeekEntry(vb.Slot(sh), rec).is_ok())
                AddInfoRow(b, body, rec.label.view(), rec.username.view());
        }
        return FormActions(vb, b, body, "Enter confirms");
    }
    const auto& d = vb.draft;
    const bool edit = mode == Mode::Editor;
    const bool exchange = mode == Mode::Import || mode == Mode::Export;
    const auto& f = edit ? d.fields[d.field] : d.input;
    const bool mask = !edit || d.field == 2U || d.field == 3U;
    const Text prompt = edit ? kFields[d.field] : Prompt(mode);
    AddInfoRow(b, body, prompt, edit ? (d.editing ? "Edit" : "Add") : "");
    const auto& a = sh.Security().vaultAttempts;
    if (a.untilMs > sh.LastNowMs())
    {
        std::array<char, 24> buf{};
        return AddInfoRow(b, body, "Locked out",
                          foundation::BufferWriter{buf}
                              .write_u64((a.untilMs - sh.LastNowMs() + 999) / 1000)
                              .write(" s")
                              .view());
    }
    if (exchange)
        AddInfoRow(b, body, "", VaultStore::kExchange);
    std::array<char, 64> stars{};
    stars.fill('*');
    AddSymbianInput(b, body, mask ? Text{stars.data(), f.length} : f.View(),
                    exchange ? "File password" : (edit ? "Enter value" : "Master PIN"), true);
    if (edit && d.field == 3)
        AddInfoRow(b, body, "Optional seed", d.editing ? "Blank keeps, - clears" : "Base32");
    if (mode == Mode::Setup || mode == Mode::NewPin)
        AddInfoRow(b, body, "Choose 4-8 digits", "");
    if (!edit && !exchange && a.failures)
    {
        std::array<char, 16> n{};
        AddInfoRow(b, body, "Failed attempts",
                   foundation::BufferWriter{n}.write_u64(a.failures).view());
    }
    FormActions(vb, b, body,
                edit ? (d.field == 5 ? "Enter saves" : "Enter next, Up prior") : "Enter confirms");
    if (!vb.message.empty())
        AddInfoRow(b, body, "", vb.message);
}

void Policy(const DesktopShell& sh, UiBuilder& b, NodeId body, Text message) noexcept
{
    const auto& p = sh.Security().policy;
    const auto lock = p.lockMinutes == 1   ? sh.Tr("1 minute", "1 минута")
                      : p.lockMinutes == 2 ? sh.Tr("2 minutes", "2 минуты")
                                           : sh.Tr("5 minutes", "5 минут");
    const auto clipboard = p.clipboardSeconds == 15   ? sh.Tr("15 seconds", "15 секунд")
                           : p.clipboardSeconds == 30 ? sh.Tr("30 seconds", "30 секунд")
                                                      : sh.Tr("60 seconds", "60 секунд");
    const auto wipe = p.wipeFailures == 5    ? sh.Tr("5 tries", "5 попыток")
                      : p.wipeFailures == 10 ? sh.Tr("10 tries", "10 попыток")
                                             : sh.Tr("Off", "Выкл.");
    const SettingsRows<5> rows{{
        {sh.Tr("Auto-lock", "Автоблокировка"), lock},
        {sh.Tr("Clipboard clear", "Очистка буфера"), clipboard},
        {sh.Tr("Wipe on fail", "Стирание при ошибке"), wipe},
        {sh.Tr("Change master PIN", "Сменить мастер-PIN"),
         sh.LiveContext() ? sh.Tr("Enter", "Ввод") : sh.Tr("Demo", "Демо")},
        {sh.Tr("Lock vault", "Заблокировать"), sh.Tr("Lock now", "Сейчас")},
    }};
    DrawSettingsRows(b, body, rows, sh.ActiveCursor(), message);
}

void Entries(const DesktopShell& sh, const Bundle& vb, UiBuilder& b, NodeId body) noexcept
{
    const auto sel = std::min(sh.ActiveCursor(), vb.count - 1U);
    const bool login = sh.ActiveSubTab() == 1;
    const auto first = login ? sel : (sel > 2 ? sel - 2 : 0);
    for (std::size_t i = first; i < vb.count && i < first + 3; ++i)
    {
        CredentialRecord rec{};
        if (!vb.vault.PeekEntry(vb.slots[i], rec).is_ok())
            continue;
        std::array<char, 9> buf{};
        const auto code = Code(sh, rec, buf);
        if (login)
        {
            AddInfoRow(b, body, "Service", rec.label.view(), true);
            AddInfoRow(b, body, "Username", rec.username.view());
            AddInfoRow(b, body, "Password", rec.secret.empty() ? "None" : "********");
            AddInfoRow(b, body, "TOTP", code.empty() ? "Unavailable" : code);
            break;
        }
        const auto row = b.AddNode(body, UiNodeKind::ListRow, 30, UiSizeMode::Fixed);
        if (row == kInvalidNode)
            return;
        if (i == sel)
            b.Tree().Node(row).flags |= kFlagSelected;
        b.SetTexts(row, rec.label.view(),
                   !rec.hasTotp ? "No TOTP" : (code.empty() ? "Sync clock" : code));
        if (i == sel && !code.empty())
        {
            const auto epoch = sh.LiveContext() ? sh.LiveClock().utcEpochSeconds
                                                : 1700000000ULL + sh.LastNowMs() / 1000ULL;
            const auto rem = rec.totpPeriodSeconds - epoch % rec.totpPeriodSeconds;
            const auto bar = b.AddNode(body, UiNodeKind::ProgressBar, 10, UiSizeMode::Fixed);
            if (bar != kInvalidNode)
            {
                b.Tree().Node(bar).i0 =
                    static_cast<std::int32_t>(100ULL * rem / rec.totpPeriodSeconds);
                b.Tree().Node(bar).i1 = 100;
            }
        }
    }
}
} // namespace
void BuildVaultNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const auto* vb = sh.ActiveStateAs<Bundle>();
    if (!vb)
        return;
    if (vb->mode != Mode::List)
        return Form(sh, *vb, b, body);
    const auto tab = sh.ActiveSubTab();
    AddTabStrip(b, body, {"2FA", sh.Tr("Logins", "Логины"), sh.Tr("Policy", "Политика")}, tab);
    if (tab == 2)
        return Policy(sh, b, body, vb->message);
    if (vb->count)
        Entries(sh, *vb, b, body);
    else
        AddInfoRow(b, body, "No entries", "A to add");
    AddInfoRow(b, body, "A add   E edit   D delete", tab ? "C copy password" : "C copy TOTP");
    if (!vb->message.empty())
        AddInfoRow(b, body, "", vb->message);
    else if (sh.LiveContext())
        AddInfoRow(b, body, "I import   X export", "L lock");
}
} // namespace gbx::apps::desktop_shell::views
