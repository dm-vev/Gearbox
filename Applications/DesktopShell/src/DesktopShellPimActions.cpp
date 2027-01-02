// Gearbox6 OS — PIM list, options and confirmation actions.
#include "DesktopShellAppSeeds.hpp"
#include "DesktopShellPimState.hpp"

namespace gbx::apps::desktop_shell::views::pim
{
namespace
{
struct Selection
{
    std::size_t count{}, index{};
    explicit Selection(const State& st) noexcept
    {
        Hits hits{};
        switch (st.kind)
        {
        case Kind::Contact:
            count = FilterContacts(st, hits);
            break;
        case Kind::Event:
            count = Events(st, hits);
            break;
        case Kind::Note:
            count = st.model.GetNoteCount();
            break;
        case Kind::Task:
            count = st.model.GetTaskCount();
            break;
        }
        const auto cursor = Step(st.Cursor(), Key::None, count);
        index = st.kind == Kind::Contact || st.kind == Kind::Event ? hits[cursor] : cursor;
    }
};

void Form(State& st, std::size_t index, Page page) noexcept
{
    st.focus = 0;
    st.page = page;
    if (st.kind == Kind::Contact)
    {
        ContactForm(st, index);
    }
    else if (st.kind == Kind::Event)
    {
        EventForm(st, index);
    }
    else
    {
        TextForm(st, index);
    }
    if (page == Page::Detail)
    {
        for (auto& field : st.fields)
        {
            field.cursor = 0;
        }
    }
}

void Delete(DesktopShell& sh, State& st, std::size_t index) noexcept
{
    auto& model = st.pending;
    model = st.model;
    Status result{};
    switch (st.kind)
    {
    case Kind::Contact:
        result = model.DeleteContact(model.GetContactAt(index)->id);
        break;
    case Kind::Note:
        result = model.DeleteNote(model.GetNoteAt(index)->id);
        break;
    case Kind::Task:
        result = model.DeleteTask(model.GetTaskAt(index)->id);
        break;
    case Kind::Event:
        result = model.DeleteEvent(model.GetEventAt(index)->id);
        break;
    }
    if (st.Publish(sh, result))
    {
        st.Cursor() = Step(st.Cursor(), Key::None, Selection{st}.count);
        sh.SetActiveCursor(st.Cursor());
    }
}

std::size_t Options(const State& st) noexcept
{
    if (st.menu == Menu::Delete)
    {
        return 2;
    }
    if (st.kind == Kind::Contact)
    {
        return 7;
    }
    if (st.kind == Kind::Event)
    {
        return 8;
    }
    return st.kind == Kind::Task ? 6 : 4;
}

void Choose(DesktopShell& sh, State& st, const Selection& selection, std::uint64_t nowMs) noexcept
{
    const auto choice = st.option;
    const bool contact = st.kind == Kind::Contact;
    st.menu = Menu::None;
    if (choice == (contact ? 3U : 0U))
    {
        return Form(st, SIZE_MAX, Page::Edit);
    }
    if (contact && choice == 5)
    {
        return Export(sh, st);
    }
    if (st.kind == Kind::Event && choice >= 4)
    {
        st.page = Page::List;
        st.mode = static_cast<std::uint8_t>(choice - 4);
        return;
    }
    if (!selection.count)
    {
        st.notice = "No selected item";
        return;
    }
    if (contact && choice < 3)
    {
        constexpr ActiveAppId targets[]{ActiveAppId::TelegramCommunicator,
                                        ActiveAppId::MeshCommunicator, ActiveAppId::MailClient};
        return sh.OpenApp(targets[choice], nowMs);
    }
    if (choice == (contact ? 4U : 1U))
    {
        return Form(st, selection.index, Page::Edit);
    }
    if (choice == (contact ? 6U : 2U))
    {
        st.menu = Menu::Delete;
        st.option = 0;
    }
    else if (choice == 3)
    {
        Form(st, selection.index, Page::Detail);
    }
    else if (choice == 4)
    {
        ToggleTask(sh, st, selection.index);
    }
    else
    {
        st.model.SortTasksByPriority();
        st.page = Page::List;
        st.Cursor() = 0;
        sh.SetActiveCursor(0);
    }
}

void Popup(DesktopShell& sh, State& st, Key key, const Selection& selection,
           std::uint64_t nowMs) noexcept
{
    if (key == Key::Menu)
    {
        st.menu = Menu::None;
    }
    else if (key != Key::Enter)
    {
        st.option = Step(st.option, key, Options(st));
    }
    else if (st.menu == Menu::Delete)
    {
        st.menu = Menu::None;
        if (st.option == 0 && selection.count)
        {
            Delete(sh, st, selection.index);
        }
    }
    else
    {
        Choose(sh, st, selection, nowMs);
    }
}

bool Search(State& st, const ShellInputEvent& ev, char ch) noexcept
{
    if (st.kind != Kind::Contact || st.page != Page::List)
    {
        return false;
    }
    if (!st.queryLength && !st.searching)
    {
        if (ch == '/')
        {
            st.searching = true;
            return true;
        }
        if (ch == 'n')
        {
            return false;
        }
    }
    if (!EditLineInput(st.query.data(), st.query.size(), st.queryLength, ev))
    {
        // Never reinterpret text typed into a full search bar as a command.
        return ev.key == Key::Char;
    }
    st.Cursor() = 0;
    return true;
}
} // namespace

void HandleActions(DesktopShell& sh, State& st, const ShellInputEvent& ev,
                   std::uint64_t nowMs) noexcept
{
    const Key key = ev.key;
    char ch = key == Key::Char ? ev.ascii : 0;
    if (ch >= 'A' && ch <= 'Z')
    {
        ch = static_cast<char>(ch + 'a' - 'A');
    }
    const Selection selection{st};
    if (st.menu != Menu::None)
    {
        return Popup(sh, st, key, selection, nowMs);
    }
    if (Search(st, ev, ch))
    {
        return sh.SetActiveCursor(0);
    }
    if (key == Key::Menu || ch == 'o' || (key == Key::Enter && st.page == Page::Detail))
    {
        st.menu = Menu::Options;
        st.option = st.kind == Kind::Contact && !selection.count ? 3 : 0;
        return;
    }
    if (ch == 'n')
    {
        return Form(st, SIZE_MAX, Page::Edit);
    }
    if (st.kind == Kind::Contact && ch == 'v')
    {
        return Export(sh, st);
    }
    if (selection.count && ch == 'e')
    {
        return Form(st, selection.index, Page::Edit);
    }
    if (selection.count && ch == 'x')
    {
        st.menu = Menu::Delete;
        st.option = 0;
        return;
    }
    if (st.page == Page::Detail)
    {
        if (key == Key::Up || key == Key::Down)
        {
            st.focus = Step(st.focus, key, st.count);
        }
        else if (key == Key::Left || key == Key::Right)
        {
            Edit(sh, st, ev);
        }
        return;
    }
    if (st.kind == Kind::Event && Navigate(st, key, ch))
    {
        return sh.SetActiveCursor(st.Cursor());
    }
    if (st.kind == Kind::Task && ch == 's')
    {
        st.model.SortTasksByPriority();
        st.Cursor() = 0;
    }
    else if (key == Key::Enter && selection.count)
    {
        if (st.kind == Kind::Task)
        {
            ToggleTask(sh, st, selection.index);
        }
        else
        {
            Form(st, selection.index, Page::Detail);
        }
        return;
    }
    else
    {
        st.Cursor() = Step(st.Cursor(), key, selection.count);
    }
    sh.SetActiveCursor(st.Cursor());
}

void ShowMenu(const State& st, UiBuilder& b, NodeId body) noexcept
{
    if (st.menu == Menu::Delete)
    {
        const Text confirm[]{"Confirm delete", "Cancel"};
        return AddPopupOverlay(b, body, confirm, st.option);
    }
    if (st.menu == Menu::Editor)
    {
        const Text actions[]{"Save", "Clear field", "Insert line break"};
        return AddPopupOverlay(b, body, {actions, st.fields[st.focus].multiline ? 3U : 2U},
                               st.option);
    }
    if (st.kind == Kind::Contact)
    {
        return AddPopupOverlay(b, body, app_seeds::kContactOpts, st.option, 3, 164);
    }
    const Text items[]{"New", "Edit", "Delete", "View", "Toggle complete", "Sort by priority"};
    const Text calendar[]{"New event", "Edit", "Delete", "View", "Day", "Week", "Agenda", "Month"};
    AddPopupOverlay(b, body, {st.kind == Kind::Event ? calendar : items, Options(st)}, st.option);
}
} // namespace gbx::apps::desktop_shell::views::pim
