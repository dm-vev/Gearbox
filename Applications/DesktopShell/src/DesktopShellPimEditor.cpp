// Gearbox6 OS — shared PIM field editor and keyboard navigation.
#include "DesktopShellPimState.hpp"

namespace gbx::apps::desktop_shell::views::pim
{
namespace
{
std::size_t Previous(Text text, std::size_t pos) noexcept
{
    if (!pos)
    {
        return 0;
    }
    --pos;
    while (pos && foundation::utf8::is_continuation_byte(static_cast<std::uint8_t>(text[pos])))
    {
        --pos;
    }
    return pos;
}

std::size_t Next(Text text, std::size_t pos) noexcept
{
    if (pos >= text.size())
    {
        return text.size();
    }
    return pos + foundation::utf8::decode_one(text.substr(pos)).byte_length;
}

void Input(State& st, Field& field, Key key, char ch) noexcept
{
    auto& pos = field.cursor;
    auto& len = field.length;
    auto* data = field.bytes.data();
    if (key == Key::Left || key == Key::Right)
    {
        field.replace = false;
        pos = key == Key::Left ? Previous(field.Value(), pos) : Next(field.Value(), pos);
        return;
    }
    if (key == Key::Backspace && pos)
    {
        field.replace = false;
        const auto start = Previous(field.Value(), pos);
        std::move(data + pos, data + len, data + start);
        len -= pos - start;
        pos = start;
        return;
    }
    if (key != Key::Char || ((ch < 32 || ch > 126) && !(ch == '\n' && field.multiline)))
    {
        return;
    }
    if (field.replace)
    {
        pos = len = 0;
        field.replace = false;
    }
    if (len >= field.limit)
    {
        st.notice = "Field full";
        return;
    }
    std::move_backward(data + pos, data + len, data + len + 1);
    data[pos++] = ch;
    ++len;
}

void Save(DesktopShell& sh, State& st) noexcept
{
    switch (st.kind)
    {
    case Kind::Contact:
        SaveContact(sh, st);
        break;
    case Kind::Event:
        SaveEvent(sh, st);
        break;
    case Kind::Task:
    case Kind::Note:
        SaveText(sh, st);
        break;
    }
    sh.SetActiveCursor(st.Cursor());
}

// Keep the insertion point visible even at the end of a full 191-byte note.
void Preview(UiBuilder& b, NodeId body, const Field& field, bool editing) noexcept
{
    using namespace api::user_interface::tree;
    auto value = field.Value();
    std::size_t start = field.cursor;
    for (int i = 0; start && i < 29; ++i)
    {
        start = Previous(value, start);
    }
    for (unsigned row = 0; row < 3; ++row)
    {
        std::array<char, 100> buf{};
        foundation::BufferWriter line{buf};
        for (unsigned column = 0; column < 24; ++column)
        {
            if (editing && start == field.cursor)
            {
                line.write("|");
            }
            if (start == value.size())
            {
                break;
            }
            const auto end = Next(value, start);
            const auto part = value.substr(start, end - start);
            line.write(part == "\n" ? " ↵ " : part);
            start = end;
        }
        const auto label = b.AddNode(body, UiNodeKind::Label, 20, UiSizeMode::Fixed);
        b.Tree().Node(label).font = E72FontFace::Title16;
        b.Tree().Node(label).flags |= kFlagDarkBg;
        b.SetTexts(label, line.view());
        if (start == value.size())
        {
            break;
        }
    }
}
} // namespace

void Edit(DesktopShell& sh, State& st, const ShellInputEvent& ev) noexcept
{
    auto& field = st.fields[st.focus];
    if (st.menu == Menu::Editor)
    {
        if (ev.key == Key::Enter)
        {
            st.menu = Menu::None;
            if (st.option == 0)
            {
                Save(sh, st);
            }
            else if (st.option == 1)
            {
                field.cursor = field.length = 0;
            }
            else
            {
                Input(st, field, Key::Char, '\n');
            }
        }
        else
        {
            st.option = Step(st.option, ev.key, field.multiline ? 3 : 2);
        }
        return;
    }
    switch (ev.key)
    {
    case Key::Menu:
        st.menu = Menu::Editor;
        st.option = 0;
        break;
    case Key::Enter:
        Save(sh, st);
        break;
    case Key::Tab:
    case Key::Up:
    case Key::Down:
        st.focus = Step(st.focus, ev.key == Key::Tab ? Key::Down : ev.key, st.count);
        break;
    default:
        if (ev.edit.apply)
        {
            const bool replace = field.replace && ev.key == Key::Char;
            std::size_t len = replace ? 0U : field.length;
            std::size_t caret = replace ? 0U : field.cursor;
            const auto cap = std::min<std::size_t>(field.limit + 1U, field.bytes.size());
            if (ev.edit.apply(ev.edit.context, field.bytes.data(), cap, len, field.bytes.data(),
                              &caret))
            {
                field.replace = false;
                field.length = static_cast<decltype(field.length)>(len);
                field.cursor = static_cast<decltype(field.cursor)>(caret);
            }
            break;
        }
        Input(st, field, ev.key, ev.ascii);
        break;
    }
}

void ShowForm(const State& st, UiBuilder& b, NodeId body) noexcept
{
    body = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    const bool edit = st.page == Page::Edit;
    const auto first = st.focus >= 4 ? st.focus - 3 : 0;
    for (auto i = first; i < st.count && i < first + 4; ++i)
    {
        const auto& f = st.fields[i];
        AddFormRow(b, body, f.label, f.Value(), edit ? "..." : "", i == st.focus, 96, true, 25);
    }
    Preview(b, body, st.fields[st.focus], edit);
    if (st.notice.empty() && st.menu == Menu::None)
    {
        Message(b, body,
                edit ? "Enter: Save   ↑↓: Field   Back: Cancel" : "E: Edit   X: Delete   ↑↓: Field",
                193);
    }
}
} // namespace gbx::apps::desktop_shell::views::pim
