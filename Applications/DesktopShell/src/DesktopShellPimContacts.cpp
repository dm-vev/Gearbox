// Gearbox6 OS — contacts and deterministic offline fixtures.
#include "DesktopShellPimState.hpp"
#include "gbx/Foundation/AsciiText.hpp"

namespace gbx::apps::desktop_shell::views::pim
{
void SeedPimDefaults(Model& m) noexcept
{
    constexpr std::string_view kN[5]{"Ada Brooks", "Adrian Chen", "Alan Bell", "Alexey Morozov",
                                     "Alina Petrova"};
    constexpr std::string_view kH[5]{"@ada_b", "@adrian_c", "@alan_b", "@alexey_m", "@alina_p"};
    constexpr std::string_view kP[5]{"+7 999 014-81-02", "+7 999 014-81-15", "+7 999 014-81-44",
                                     "+7 999 014-82-10", "+7 999 014-82-77"};
    for (std::size_t i = 0U; i < 5U; ++i)
    {
        (void)m.AddContact(kN[i], kH[i], kP[i], "alexey@gearbox.local", "Gearbox · Radio engineer",
                           "!k3pl94b2", "Field Ops");
    }
    (void)m.AddNote("Field Plan", "Check LoRa antenna SWR on roof mast.", 1U),
        (void)m.AddNote("Antenna SWR", "433MHz 1.2:1; 868MHz whip 1.4:1.", 1U),
        (void)m.AddNote("Frequencies", "EU868 Ch0 868.100 SF7 BW125.", 2U),
        (void)m.AddNote("Relay Map", "Ridge Gate repeater at 84% battery.", 3U),
        (void)m.AddTask("Print review notes", 1U, 1U), (void)m.AddTask("Send field log", 2U, 2U),
        (void)m.SetTaskCompleted(m.AddTask("Book Studio 2", 1U, 1U).value_or(0U), true),
        (void)m.AddTask("Test spare battery", 2U, 3U), (void)m.AddTask("Update relay map", 3U, 4U),
        (void)m.AddEvent(5U, 570U, 30U, "Relay Check"),
        (void)m.AddEvent(5U, 780U, 90U, "Design Review"),
        (void)m.AddEvent(5U, 1050U, 60U, "Field Sync"),
        (void)m.AddEvent(5U, 1140U, 60U, "Battery Charge");
}

std::size_t FilterContacts(const State& st, Hits& hits) noexcept
{
    using foundation::AsciiText;
    const Text query{st.query.data(), st.queryLength};
    std::size_t count = 0;
    for (std::size_t i = 0; i < st.model.GetContactCount(); ++i)
    {
        const auto c = st.model.GetContactAt(i);
        if (query.empty() || AsciiText::ContainsIgnoreCase(c->name.view(), query) ||
            AsciiText::ContainsIgnoreCase(c->phone.view(), query) ||
            AsciiText::ContainsIgnoreCase(c->handle.view(), query) ||
            AsciiText::ContainsIgnoreCase(c->email.view(), query))
        {
            hits[count++] = i;
        }
    }
    return count;
}

void ContactForm(State& st, std::size_t index) noexcept
{
    const auto c = st.model.GetContactAt(index).value_or(pocket_pim::Contact{});
    st.editingId = c.id;
    st.count = 7;
    st.fields[0].Set("Name", c.name.view(), c.name.capacity());
    st.fields[1].Set("Mobile", c.phone.view(), c.phone.capacity());
    st.fields[2].Set("Email", c.email.view(), c.email.capacity());
    st.fields[3].Set("Notes", c.notes.view(), c.notes.capacity(), true);
    st.fields[4].Set("Telegram", c.handle.view(), c.handle.capacity());
    st.fields[5].Set("LoRa Mesh", c.mesh.view(), c.mesh.capacity());
    st.fields[6].Set("Group", c.group.view(), c.group.capacity());
}

void SaveContact(DesktopShell& sh, State& st) noexcept
{
    const auto& f = st.fields;
    pocket_pim::Contact c{};
    c.id = st.editingId;
    if (!c.name.assign(f[0].Value()) || !c.phone.assign(f[1].Value()) ||
        !c.email.assign(f[2].Value()) || !c.notes.assign(f[3].Value()) ||
        !c.handle.assign(f[4].Value()) || !c.mesh.assign(f[5].Value()) ||
        !c.group.assign(f[6].Value()))
    {
        st.notice = "Contact field too long";
        return;
    }
    st.pending = st.model;
    const auto status = c.id ? st.pending.UpdateContact(c)
                             : Created(st.pending.AddContact(
                                   c.name.view(), c.handle.view(), c.phone.view(), c.email.view(),
                                   c.notes.view(), c.mesh.view(), c.group.view()));
    if (st.Publish(sh, status))
    {
        st.searching = false;
        st.queryLength = 0;
        st.Cursor() = st.model.GetContactCount() - 1;
        for (std::size_t i = 0; c.id && i < st.model.GetContactCount(); ++i)
        {
            if (st.model.GetContactAt(i)->id == c.id)
            {
                st.Cursor() = i;
            }
        }
    }
}

void Export(DesktopShell& sh, State& st) noexcept
{
    auto* ctx = sh.LiveContext();
    if (!ctx || !ctx->pimPort || st.demo || st.unavailable)
    {
        st.notice = "Storage unavailable";
        return;
    }
    const auto status = Sync::ExportVCard(st.model, *ctx->pimPort, st.io);
    st.notice = status.is_ok() ? "Exported /sd/pim/contacts.vcf" : "vCard export failed";
}

void ShowContacts(const State& st, UiBuilder& b, NodeId body) noexcept
{
    Hits hits{};
    const auto count = FilterContacts(st, hits);
    pim_layout::Contacts(b, body, st.model, {hits.data(), count},
                         Step(st.selection[0], Key::None, count),
                         {st.query.data(), st.queryLength});
    if (!count)
    {
        Message(b, body, st.queryLength ? "No matching contacts" : "No contacts · N to create");
    }
}
} // namespace gbx::apps::desktop_shell::views::pim
