// Gearbox6 OS — Markdown notes and task lists.
#include "DesktopShellPimState.hpp"

namespace gbx::apps::desktop_shell::views::pim
{
void TextForm(State& st, std::size_t index) noexcept
{
    auto& f = st.fields;
    if (st.kind == Kind::Note)
    {
        const auto item = st.model.GetNoteAt(index).value_or(pocket_pim::Note{});
        st.editingId = item.id;
        st.count = 2;
        f[0].Set("Title", item.title.view(), item.title.capacity());
        f[1].Set("Body", item.body.view(), item.body.capacity(), true);
        return;
    }
    const auto item = st.model.GetTaskAt(index).value_or(pocket_pim::TaskItem{});
    st.editingId = item.id;
    st.count = 4;
    f[0].Set("Title", item.title.view(), item.title.capacity());
    f[1].Set("Body", item.body.view(), item.body.capacity(), true);
    f[2].Number("Priority 1-3", item.priority, 1);
    if (item.dueDayKey)
    {
        f[3].Number("Due YMD", item.dueDayKey, 8);
    }
    else
    {
        f[3].Set("Due YMD", "", 8);
    }
}

void SaveText(DesktopShell& sh, State& st) noexcept
{
    auto& model = st.pending;
    model = st.model;
    const auto& f = st.fields;
    const auto title = f[0].Value(), body = f[1].Value();
    const auto id = st.editingId;
    if (st.kind == Kind::Note)
    {
        const auto day = sh.LiveClock().synced ? DayKey(sh.LiveClock()) : 0U;
        const auto status =
            id ? model.UpdateNote(id, title, body, day) : Created(model.AddNote(title, body, day));
        if (st.Publish(sh, status) && !id)
        {
            st.Cursor() = st.model.GetNoteCount() - 1;
        }
        return;
    }
    using pocket_pim::codec::Number;
    auto item = id ? *model.GetTaskAt(st.Cursor()) : pocket_pim::TaskItem{};
    const auto previous = item.dueDayKey;
    item.dueDayKey = 0;
    if (!Number(f[2].Value(), item.priority, 3) || !item.priority ||
        (f[3].length && (!Number(f[3].Value(), item.dueDayKey) ||
                         (item.dueDayKey != previous && !Model::ValidDay(item.dueDayKey)))))
    {
        st.notice = "Priority 1-3 · Due YYYYMMDD";
        return;
    }
    if (!item.title.assign(title) || !item.body.assign(body))
    {
        st.notice = "Task field too long";
        return;
    }
    const auto status = id ? model.UpdateTask(item)
                           : Created(model.AddTask(title, item.priority, item.dueDayKey, body));
    if (st.Publish(sh, status) && !id)
    {
        st.Cursor() = st.model.GetTaskCount() - 1;
    }
}

void ToggleTask(DesktopShell& sh, State& st, std::size_t index) noexcept
{
    if (const auto item = st.model.GetTaskAt(index); item)
    {
        st.pending = st.model;
        st.Publish(sh, st.pending.SetTaskCompleted(item->id, !item->completed));
    }
}

void ShowText(const State& st, Kind kind, UiBuilder& b, NodeId body) noexcept
{
    using namespace api::user_interface::tree;
    const bool task = kind == Kind::Task;
    const auto count = task ? st.model.GetTaskCount() : st.model.GetNoteCount();
    const auto cur = Step(st.selection[static_cast<std::size_t>(kind)], Key::None, count);
    const auto first = cur >= 5 ? cur - 4 : 0;
    const auto paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    if (!count)
    {
        Message(b, body, task ? "No tasks · N to create" : "No notes · N to create");
    }
    for (auto i = first; i < count && i < first + 5; ++i)
    {
        const auto row = b.AddNode(paper, UiNodeKind::ListRow, 34, UiSizeMode::Fixed);
        auto& rn = b.Tree().Node(row);
        rn.font = E72FontFace::Row17;
        rn.i0 = rn.i1 = 1;
        rn.icon = task ? api::graphics::e72::E72IconId::Log : api::graphics::e72::E72IconId::Notes;
        rn.iconSize = api::graphics::e72::E72IconSize::S24;
        rn.flags |= i == cur ? kFlagSelected : kFlagDarkBg;
        const auto t = st.model.GetTaskAt(i);
        const auto n = st.model.GetNoteAt(i);
        std::array<char, 36> buffer{};
        foundation::BufferWriter meta{buffer};
        if (task)
        {
            meta.write(t->completed ? "Done · P" : "Open · P").write_u64(t->priority).write(" ");
            if (t->completed)
            {
                rn.flags |= kFlagExpanded;
            }
        }
        const auto day = task ? t->dueDayKey : n->updatedDayKey;
        if (Model::ValidDay(day))
        {
            meta.write_u64(day);
        }
        else if (st.demo && day && day <= 4)
        {
            constexpr Text relative[]{"Today", "Tomorrow", "+2d", "+3d"};
            meta.write(relative[day - 1]);
        }
        b.SetTexts(row, task ? t->title.view() : n->title.view(), meta.view());
    }
}
} // namespace gbx::apps::desktop_shell::views::pim
