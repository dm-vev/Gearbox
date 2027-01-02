// Gearbox6 OS — one active PIM view, placed in the shell's PSRAM arena.
#pragma once
#include "DesktopShellPimLayout.hpp"
#include "gbx/Applications/PocketPim/PimStorageSync.hpp"

namespace gbx::apps::desktop_shell::views::pim
{
using Model = pocket_pim::PimNotebookModel;
using Sync = pocket_pim::PimStorageSync;
using Kind = pocket_pim::SearchItemKind;
using Key = ShellKey;
using Text = std::string_view;
using Date = api::system::CivilDateTime;
using foundation::Status;
using foundation::StatusCode;
using Hits = pim_layout::Hits;
static_assert(Model::kMaxContacts <= Hits{}.size());

enum class Page : std::uint8_t
{
    List,
    Detail,
    Edit
};
enum class Menu : std::uint8_t
{
    None,
    Options,
    Delete,
    Editor
};

struct Field
{
    Text label{};
    std::array<char, 192> bytes{};
    std::size_t length{}, limit{}, cursor{};
    bool multiline{}, replace{};

    Text Value() const noexcept { return {bytes.data(), length}; }
    void Set(Text name, Text value, std::size_t capacity, bool lines = false) noexcept
    {
        label = name;
        length = cursor = value.copy(bytes.data(), std::min(capacity, bytes.size() - 1));
        limit = std::min(capacity, bytes.size() - 1);
        multiline = lines;
        replace = false;
    }
    void Number(Text name, std::uint32_t value, std::size_t capacity) noexcept
    {
        std::array<char, 16> buf{};
        Set(name, foundation::BufferWriter{buf}.write_u64(value).view(), capacity);
        replace = true;
    }
};

struct State
{
    Model model{}, pending{};
    std::array<char, Sync::kFileBufferBytes> io{};
    std::array<Field, 7> fields{};
    std::array<std::size_t, 4> selection{};
    std::array<char, 32> query{};
    std::size_t queryLength{}, focus{}, count{}, option{};
    std::uint32_t editingId{};
    std::int64_t selectedDay{};
    Text notice{};
    Kind kind{Kind::Contact};
    Page page{Page::List};
    Menu menu{Menu::None};
    std::uint8_t mode{};
    bool demo{}, unavailable{}, searching{};

    std::size_t& Cursor() noexcept { return selection[static_cast<std::size_t>(kind)]; }
    std::size_t Cursor() const noexcept { return selection[static_cast<std::size_t>(kind)]; }
    bool Publish(DesktopShell& sh, Status result) noexcept;
    void Report(Status status) noexcept;
};
static_assert(sizeof(Model) <= 26 * 1024);
static_assert(sizeof(State) <= DesktopShell::kActiveAppStorageBytes);

inline std::uint32_t DayKey(const auto& date) noexcept
{
    return static_cast<std::uint32_t>(date.year) * 10000U + date.month * 100U + date.day;
}
inline std::size_t Step(std::size_t index, Key key, std::size_t count) noexcept
{
    if (!count)
    {
        return 0;
    }
    index = std::min(index, count - 1);
    if (key == Key::Up)
    {
        return index ? index - 1 : count - 1;
    }
    return key == Key::Down ? (index + 1) % count : index;
}
inline void Message(UiBuilder& b, NodeId body, Text message, std::int16_t y = 92) noexcept
{
    b.AddAbsolute(body, UiNodeKind::Paper, 0, y, 320, 24);
    const auto label = b.AddAbsolute(body, UiNodeKind::Label, 4, y, 312, 24);
    auto& node = b.Tree().Node(label);
    node.flags |= api::user_interface::tree::kFlagDarkBg;
    node.align = api::graphics::e72::E72TextAlign::Center;
    node.font = api::graphics::e72::E72FontFace::Title16;
    b.SetTexts(label, message);
}
[[nodiscard]] inline Status Created(const foundation::Expected<std::uint32_t>& id) noexcept
{
    return id ? Status::ok() : id.error();
}
void SeedPimDefaults(Model& model) noexcept;
std::size_t FilterContacts(const State& st, Hits& hits) noexcept;
void ContactForm(State& st, std::size_t index) noexcept;
void SaveContact(DesktopShell& sh, State& st) noexcept;
void Export(DesktopShell& sh, State& st) noexcept;
void ShowContacts(const State& st, UiBuilder& b, NodeId body) noexcept;
void TextForm(State& st, std::size_t index) noexcept;
void SaveText(DesktopShell& sh, State& st) noexcept;
void ShowText(const State& st, Kind kind, UiBuilder& b, NodeId body) noexcept;
void ToggleTask(DesktopShell& sh, State& st, std::size_t index) noexcept;
void EventForm(State& st, std::size_t index) noexcept;
void SaveEvent(DesktopShell& sh, State& st) noexcept;
void TapCalendar(DesktopShell& sh, State& st, const api::user_interface::tree::UiNode& grid, int x,
                 int y, std::uint64_t nowMs) noexcept;
void ShowCalendar(const DesktopShell& sh, const State& st, UiBuilder& b, NodeId body) noexcept;
std::size_t Events(const State& st, Hits& hits) noexcept;
bool Navigate(State& st, Key key, char ch) noexcept;
void ShowForm(const State& st, UiBuilder& b, NodeId body) noexcept;
void Edit(DesktopShell& sh, State& st, const ShellInputEvent& ev) noexcept;
void HandleActions(DesktopShell& sh, State& st, const ShellInputEvent& ev,
                   std::uint64_t nowMs) noexcept;
void ShowMenu(const State& st, UiBuilder& b, NodeId body) noexcept;
} // namespace gbx::apps::desktop_shell::views::pim
